// Command line tool that bakes SSBUMPs from height map images with si_ssbump.h.
//
// Linux:   cc -O2 ssbump.c -o ssbump -lm
// macOS:   cc -O2 ssbump.c -o ssbump
// Windows: cl /O2 ssbump.c
//
// On Linux with a glibc older than 2.34, add -ldl. Add -DSSBUMP_USE_GPU=0 to leave out --gpu.
//
// The baking is all in si_ssbump.h, and si_ssbump_gpu.h for --gpu (https://github.com/Sir-Irk/si_ssbump). Images are read and written with stb_image.h and stb_image_write.h (https://github.com/nothings/stb).

#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

// macOS stopped at OpenGL 4.1, which cannot run the GPU version
#ifndef SSBUMP_USE_GPU
#ifdef __APPLE__
#define SSBUMP_USE_GPU 0
#else
#define SSBUMP_USE_GPU 1
#endif
#endif

#define SI_SSBUMP_IMPLEMENTATION
#include "libs/si_ssbump.h"
#if SSBUMP_USE_GPU
#define SI_SSBUMP_GPU_IMPLEMENTATION
#include "libs/si_ssbump_gpu.h"
#else
typedef struct sisb_gpu sisb_gpu; // Always NULL
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG
#include "libs/stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "libs/stb_image_write.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#if SSBUMP_USE_GPU
#include <dlfcn.h>
#endif
#endif

#define SSBUMP_VERSION "1.2"

#ifdef _MSC_VER
#include <vcruntime_startup.h>
// Windows shells do not expand wildcards such as *.png. This makes the C runtime do it, like linking setargv.obj.
_crt_argv_mode __CRTDECL
_get_startup_argv_mode(void)
{
    return _crt_argv_expanded_arguments;
}
#endif

static const char *helpText =
    "Bakes self-shadowing bump maps (SSBUMP) from height maps.\n"
    "\n"
    "Usage: ssbump [options] <height map>...\n"
    "\n"
    "Reads PNG, TGA, JPG, BMP, PSD, HDR and more, with 8 or 16 bits. \"wall.png\" is baked to \"wall-ssbump.tga\".\n"
    "\n"
    "  -o, --output <file>   Where to write the SSBUMP, as .tga or .png. Only for a single height map\n"
    "  --gpu                 Bake on the graphics card. Needs OpenGL 4.3. Worth it for large maps, high quality or many files\n"
    "\n"
    "  --scale <number>      Depth. At 1, white is 8 pixels above black. Negative sinks bright areas. Default 1\n"
    "  --heights <source>    Where the image keeps its heights: luminance, red or alpha. Default luminance\n"
    "  --wrap                The texture tiles, so continue past the border from the opposite side\n"
    "  --blur <pixels>       Blur the heights first. Below 1 is off. Default 0\n"
    "  --ao                  Write ambient occlusion to the alpha channel. Without it there is no alpha channel\n"
    "  --flip-y              Swap green and blue, for textures with y pointing up\n"
    "  --shadow <0 to 1>     Strength of the shadows. 0 gives the same light as a normal map. Default 1\n"
    "  --brightness <number> Multiplies red, green and blue. At 1, a flat surface is 147. Default 1\n"
    "\n"
    "  --valve <bumpscale>   Bake like Valve's height2ssbump, with the bumpscale you would give to it. Uses its darker and\n"
    "                        wider shadows, wraps, and reads heights from alpha. Options after this one can change that\n"
    "\n"
    "  --directions <count>  Directions to search for shadows around each pixel. Default 16\n"
    "  --samples <count>     Heights to check along each direction. Default 16\n"
    "  --distance <pixels>   How far away something can cast a shadow. Default 128\n"
    "\n"
    "For games that ignore alpha, such as those on the Source engine:\n"
    "  --ao-colors           Darken red, green and blue by the ambient occlusion. Add --ao to write it to alpha too\n"
    "  --ao-map <file>       Like --ao-colors, but with an ambient occlusion map that you already have. Reads its red channel.\n"
    "                        Has to be the same size as the height map\n"
    "  The shadows already block some of the same light. If low areas get too dark, lower --shadow or --ao-strength\n"
    "\n"
    "These only change the ambient occlusion, and turn on --ao unless --ao-colors or --ao-map is used:\n"
    "  --ao-strength <number>    0 is none, and above 1 is darker. Open areas stay white. Default 1\n"
    "  --ao-radius <pixels>      Fades out with distance until it is gone this far away. Default is --distance, with no fade\n"
    "  --ao-directions <count>   Directions to search around each pixel. Default is --directions\n"
    "  --ao-samples <count>      Heights to check along each direction. Default is --samples\n"
    "  Only --ao-strength works with --ao-map\n"
    "\n"
    "  -h, --help            Show this text\n"
    "  --version             Show the version\n";

static int
parse_float(const char *text, float min, float max, float *result)
{
    char *end;
    double value = strtod(text, &end);
    // Written so that NaN fails
    if (end == text || *end || !(value >= min && value <= max)) {
        return 0;
    }
    *result = (float)value;
    return 1;
}

static int
parse_count(const char *text, int32_t *result)
{
    char *end;
    long value = strtol(text, &end, 10);
    if (end == text || *end || value < 1 || value > 1000000) {
        return 0;
    }
    *result = (int32_t)value;
    return 1;
}

static int
parse_source(const char *text, sisb_height_source *result)
{
    if (!strcmp(text, "luminance")) {
        *result = sisb_height_luminance;
    } else if (!strcmp(text, "red")) {
        *result = sisb_height_red;
    } else if (!strcmp(text, "alpha")) {
        *result = sisb_height_alpha;
    } else {
        return 0;
    }
    return 1;
}

// Returns the last "." of the file name, or its end if it has none
static const char *
find_extension(const char *path)
{
    const char *end = path + strlen(path);
    for (const char *c = end; c > path; --c) {
        if (c[-1] == '/' || c[-1] == '\\') {
            break;
        }
        if (c[-1] == '.') {
            return c - 1;
        }
    }
    return end;
}

static int
has_extension(const char *path, const char *lowercase)
{
    const char *extension = find_extension(path);
    for (; *extension && *lowercase; ++extension, ++lowercase) {
        char c = *extension;
        if ((c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c) != *lowercase) {
            return 0;
        }
    }
    return *extension == *lowercase;
}

// Compares the files themselves, because one file can have many paths
static int
is_same_file(const char *a, const char *b)
{
#ifdef _WIN32
    const char *paths[2] = {a, b};
    BY_HANDLE_FILE_INFORMATION info[2];
    for (int32_t i = 0; i < 2; ++i) {
        DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        HANDLE file = CreateFileA(paths[i], 0, share, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE) {
            return 0;
        }
        BOOL ok = GetFileInformationByHandle(file, &info[i]);
        CloseHandle(file);
        if (!ok) {
            return 0;
        }
    }
    return info[0].dwVolumeSerialNumber == info[1].dwVolumeSerialNumber && info[0].nFileIndexHigh == info[1].nFileIndexHigh &&
           info[0].nFileIndexLow == info[1].nFileIndexLow;
#else
    struct stat infoA, infoB;
    return !stat(a, &infoA) && !stat(b, &infoB) && infoA.st_dev == infoB.st_dev && infoA.st_ino == infoB.st_ino;
#endif
}

static float
pick_height(const float *rgba, sisb_height_source source)
{
    switch (source) {
        case sisb_height_red: return rgba[0];
        case sisb_height_alpha: return rgba[3];
        default: return 0.21f * rgba[0] + 0.72f * rgba[1] + 0.07f * rgba[2]; // The same weights as si_ssbump.h
    }
}

// Returns heights from 0 to 1 that you free with free(), or NULL after printing why. Also loads ambient occlusion maps.
static float *
load_channel(const char *path, sisb_height_source source, int32_t *width, int32_t *height)
{
    int w = 0, h = 0, channels = 0;
    float *hdr = NULL;
    stbi_us *deep = NULL;
    stbi_uc *pixels = NULL;
    if (stbi_is_hdr(path)) {
        hdr = stbi_loadf(path, &w, &h, &channels, 4);
    } else if (stbi_is_16_bit(path)) {
        deep = stbi_load_16(path, &w, &h, &channels, 4);
    } else {
        pixels = stbi_load(path, &w, &h, &channels, 4);
    }

    float *heights = NULL;
    if (!hdr && !deep && !pixels) {
        fprintf(stderr, "%s: cannot read the image (%s)\n", path, stbi_failure_reason());
    } else if (source == sisb_height_alpha && channels != 2 && channels != 4) {
        fprintf(stderr, "%s: has no alpha channel to read heights from\n", path);
    } else if (!(heights = (float *)malloc((size_t)w * h * sizeof(float)))) {
        fprintf(stderr, "%s: out of memory\n", path);
    } else {
        size_t count = (size_t)w * h;
        for (size_t i = 0; i < count; ++i) {
            float rgba[4];
            for (int32_t c = 0; c < 4; ++c) {
                size_t at = i * 4 + c;
                rgba[c] = hdr ? hdr[at] : deep ? (float)deep[at] * (1.0f / 65535.0f) : (float)pixels[at] * (1.0f / 255.0f);
            }
            heights[i] = pick_height(rgba, source);
        }
        *width = w;
        *height = h;
    }
    stbi_image_free(hdr);
    stbi_image_free(deep);
    stbi_image_free(pixels);
    return heights;
}

#if SSBUMP_USE_GPU
// Everything that OpenGL needs is loaded here instead of linked, so that the tool builds and runs without it.
// make_context makes an OpenGL context without a visible window, and returns why it failed or NULL.
// Nothing is closed again, because the context is needed until the program ends.
#ifdef _WIN32
#define GL_CALL WINAPI
typedef PROC(WINAPI *wgl_get_proc_address)(LPCSTR);
static HMODULE openglLibrary;
static wgl_get_proc_address wglGetProcAddressPtr;

static void *
load_gl(const char *name)
{
    // The library has the functions of OpenGL 1.1, and the driver has the rest
    void *address = (void *)GetProcAddress(openglLibrary, name);
    return address ? address : (void *)wglGetProcAddressPtr(name);
}

static const char *
make_context(void)
{
    openglLibrary = LoadLibraryA("opengl32.dll");
    HMODULE user = LoadLibraryA("user32.dll");
    HMODULE gdi = LoadLibraryA("gdi32.dll");
    if (!openglLibrary || !user || !gdi) {
        return "Windows could not load opengl32.dll";
    }
#define LOAD(library, result, name, parameters)                                                                                            \
    result(WINAPI *name##Ptr) parameters = (result(WINAPI *) parameters)(void *)GetProcAddress(library, #name)
    LOAD(user, HWND, CreateWindowExA, (DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID));
    LOAD(user, HDC, GetDC, (HWND));
    LOAD(gdi, int, ChoosePixelFormat, (HDC, const PIXELFORMATDESCRIPTOR *));
    LOAD(gdi, BOOL, SetPixelFormat, (HDC, int, const PIXELFORMATDESCRIPTOR *));
    LOAD(openglLibrary, HGLRC, wglCreateContext, (HDC));
    LOAD(openglLibrary, BOOL, wglMakeCurrent, (HDC, HGLRC));
#undef LOAD
    wglGetProcAddressPtr = (wgl_get_proc_address)(void *)GetProcAddress(openglLibrary, "wglGetProcAddress");
    if (!CreateWindowExAPtr || !GetDCPtr || !ChoosePixelFormatPtr || !SetPixelFormatPtr || !wglCreateContextPtr || !wglMakeCurrentPtr ||
        !wglGetProcAddressPtr) {
        return "Windows is missing a function that OpenGL needs";
    }

    // The window is never shown
    HWND window = CreateWindowExAPtr(0, "STATIC", "ssbump", WS_OVERLAPPEDWINDOW, 0, 0, 16, 16, NULL, NULL, NULL, NULL);
    HDC dc = window ? GetDCPtr(window) : NULL;
    PIXELFORMATDESCRIPTOR format;
    memset(&format, 0, sizeof(format));
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.cColorBits = 32;
    int pixelFormat = dc ? ChoosePixelFormatPtr(dc, &format) : 0;
    if (!pixelFormat || !SetPixelFormatPtr(dc, pixelFormat, &format)) {
        return "Windows could not make a window for OpenGL";
    }
    HGLRC context = wglCreateContextPtr(dc);
    return context && wglMakeCurrentPtr(dc, context) ? NULL : "Windows could not start OpenGL";
}
#else
#define GL_CALL
static void *(*eglGetProcAddressPtr)(const char *);

static void *
load_gl(const char *name)
{
    return eglGetProcAddressPtr(name);
}

static const char *
make_context(void)
{
    void *egl = dlopen("libEGL.so.1", RTLD_NOW);
    if (!egl) {
        return "libEGL.so.1 is not installed";
    }
#define LOAD(result, name, parameters) result(*name##Ptr) parameters = (result(*) parameters)dlsym(egl, #name)
    LOAD(void *, eglGetDisplay, (void *));
    LOAD(unsigned, eglInitialize, (void *, int32_t *, int32_t *));
    LOAD(unsigned, eglTerminate, (void *));
    LOAD(unsigned, eglBindAPI, (unsigned));
    LOAD(void *, eglCreateContext, (void *, void *, void *, const int32_t *));
    LOAD(unsigned, eglMakeCurrent, (void *, void *, void *, void *));
#undef LOAD
    eglGetProcAddressPtr = (void *(*)(const char *))dlsym(egl, "eglGetProcAddress");
    if (!eglGetDisplayPtr || !eglInitializePtr || !eglTerminatePtr || !eglBindAPIPtr || !eglCreateContextPtr || !eglMakeCurrentPtr ||
        !eglGetProcAddressPtr) {
        return "libEGL.so.1 is missing a function";
    }

    // Asks for the graphics cards themselves, which works without a desktop. Mesa's software renderer comes last in the list.
    void *devices[16];
    int32_t deviceCount = 0;
    unsigned (*queryDevices)(int32_t, void **, int32_t *) =
        (unsigned (*)(int32_t, void **, int32_t *))eglGetProcAddressPtr("eglQueryDevicesEXT");
    void *(*getPlatformDisplay)(unsigned, void *, const int32_t *) =
        (void *(*)(unsigned, void *, const int32_t *))eglGetProcAddressPtr("eglGetPlatformDisplayEXT");
    if (!queryDevices || !getPlatformDisplay || !queryDevices(16, devices, &deviceCount)) {
        deviceCount = 0;
    }

    // EGL_CONTEXT_MAJOR_VERSION, EGL_CONTEXT_MINOR_VERSION and EGL_NONE
    static const int32_t attributes[] = {0x3098, 4, 0x30FB, 3, 0x3038};
    for (int32_t i = 0; i <= deviceCount; ++i) {
        // EGL_PLATFORM_DEVICE_EXT, and after the last device whatever the desktop uses
        void *display = i < deviceCount ? getPlatformDisplay(0x313F, devices[i], NULL) : eglGetDisplayPtr(NULL);
        if (!display || !eglInitializePtr(display, NULL, NULL)) {
            continue;
        }
        void *context = eglBindAPIPtr(0x30A2) ? eglCreateContextPtr(display, NULL, NULL, attributes) : NULL; // EGL_OPENGL_API
        if (context && eglMakeCurrentPtr(display, NULL, NULL, context)) {
            return NULL;
        }
        eglTerminatePtr(display);
    }
    return "no graphics driver with OpenGL 4.3 was found";
}
#endif

// Returns NULL after printing why it failed
static sisb_gpu *
open_gpu(void)
{
    sisb_gpu *gpu = NULL;
    const char *error = make_context();
    if (!error) {
        gpu = sisb_gpu_create(load_gl, &error);
    }
    if (!gpu) {
        fprintf(stderr, "--gpu needs a graphics card and driver with OpenGL 4.3, and cannot start: %s\n", error);
        return NULL;
    }
    // Says which one it is, because it can also be a slow software renderer
    const unsigned char *(GL_CALL *getString)(unsigned) = (const unsigned char *(GL_CALL *)(unsigned))load_gl("glGetString");
    const unsigned char *name = getString ? getString(0x1F01) : NULL; // GL_RENDERER
    printf("Baking on %s\n", name ? (const char *)name : "the GPU");
    return gpu;
}

static void
close_gpu(sisb_gpu *gpu)
{
    sisb_gpu_destroy(gpu);
}
#else
static sisb_gpu *
open_gpu(void)
{
    fprintf(stderr, "--gpu is not in this build of ssbump. It needs OpenGL 4.3, which macOS does not have\n");
    return NULL;
}

static void
close_gpu(sisb_gpu *gpu)
{
    (void)gpu;
}
#endif

// Returns pixels that you free with free(), or NULL with the reason in "error". "gpu" is NULL to use the CPU.
static uint32_t *
bake_heights(sisb_gpu *gpu, const float *heights, int32_t w, int32_t h, const sisb_options *options, const char **error)
{
#if SSBUMP_USE_GPU
    if (gpu) {
        uint32_t *result = sisb_gpu_ssbump_from_heights(gpu, heights, w, h, options);
        *error = sisb_gpu_error(gpu);
        return result;
    }
#endif
    (void)gpu;
    *error = "out of memory";
    return sisb_ssbump_from_heights(heights, w, h, options);
}

static void
write_bytes(void *file, void *data, int size)
{
    fwrite(data, 1, (size_t)size, (FILE *)file);
}

// Returns 0 after printing why it failed. Changes "pixels".
static int
save_image(const char *path, uint32_t *pixels, int32_t w, int32_t h, int keepAlpha)
{
    int isTga = has_extension(path, ".tga");
    if (isTga && (w > 65535 || h > 65535)) {
        fprintf(stderr, "%s: too large for a TGA. Write a PNG instead\n", path);
        return 0;
    }

    int channels = keepAlpha ? 4 : 3;
    unsigned char *bytes = (unsigned char *)pixels;
    size_t count = (size_t)w * h;
    for (size_t i = 0; i < count; ++i) {
        uint32_t pixel = pixels[i];
        for (int32_t c = 0; c < channels; ++c) {
            bytes[i * channels + c] = (unsigned char)(pixel >> (c * 8));
        }
    }

    FILE *file = fopen(path, "wb");
    if (!file) {
        fprintf(stderr, "%s: cannot create the file\n", path);
        return 0;
    }
    stbi_write_tga_with_rle = 0; // Some tools only read uncompressed files
    int ok = isTga ? stbi_write_tga_to_func(write_bytes, file, w, h, channels, bytes)
                   : stbi_write_png_to_func(write_bytes, file, w, h, channels, bytes, w * channels);
    ok = !ferror(file) && ok;
    ok = !fclose(file) && ok;
    if (!ok) {
        fprintf(stderr, "%s: cannot write the file\n", path);
    }
    return ok;
}

// "gpu" is NULL to use the CPU. "occlusionPath" is an ambient occlusion map to bake in, or NULL.
static int
bake_file(sisb_gpu *gpu, const char *input, const char *output, const char *occlusionPath, const sisb_options *options)
{
    if (is_same_file(input, output)) {
        fprintf(stderr, "%s: the output would replace the height map\n", input);
        return 0;
    }
    if (occlusionPath && is_same_file(occlusionPath, output)) {
        fprintf(stderr, "%s: the output would replace the ambient occlusion map\n", occlusionPath);
        return 0;
    }

    int32_t w = 0, h = 0;
    float *heights = load_channel(input, options->heightSource, &w, &h);
    if (!heights) {
        return 0;
    }

    size_t count = (size_t)w * h, same = 1;
    while (same < count && heights[same] == heights[0]) {
        ++same;
    }
    if (same == count) {
        fprintf(stderr, "%s: warning: every height is the same, so the result is flat. Try another --heights\n", input);
    }

    sisb_options withMap = *options;
    float *occlusion = NULL;
    if (occlusionPath) {
        int32_t mapW = 0, mapH = 0;
        // Red is right for grey images, and for textures that pack ambient occlusion with other maps
        occlusion = load_channel(occlusionPath, sisb_height_red, &mapW, &mapH);
        if (occlusion && (mapW != w || mapH != h)) {
            fprintf(stderr,
                    "%s: is %dx%d, but the height map is %dx%d. Resize one of them first\n",
                    occlusionPath,
                    (int)mapW,
                    (int)mapH,
                    (int)w,
                    (int)h);
            free(occlusion);
            occlusion = NULL;
        }
        if (!occlusion) {
            free(heights);
            return 0;
        }
        withMap.occlusionMap = occlusion;
    }

    int ok = 0;
    const char *error;
    uint32_t *ssbump = bake_heights(gpu, heights, w, h, &withMap, &error);
    if (!ssbump) {
        fprintf(stderr, "%s: %s\n", input, error);
    } else if (save_image(output, ssbump, w, h, options->occlusionInAlpha)) {
        printf("%s -> %s (%dx%d)\n", input, output, (int)w, (int)h);
        ok = 1;
    }
    free(ssbump);
    free(occlusion);
    free(heights);
    return ok;
}

// Bakes "wall.png" to "wall-ssbump.tga", like Valve's height2ssbump
static int
bake_to_default_name(sisb_gpu *gpu, const char *input, const char *occlusionPath, const sisb_options *options)
{
    static const char suffix[] = "-ssbump.tga";
    size_t length = (size_t)(find_extension(input) - input);
    char *output = (char *)malloc(length + sizeof(suffix));
    if (!output) {
        fprintf(stderr, "%s: out of memory\n", input);
        return 0;
    }
    memcpy(output, input, length);
    memcpy(output + length, suffix, sizeof(suffix));
    int ok = bake_file(gpu, input, output, occlusionPath, options);
    free(output);
    return ok;
}

int
main(int argc, char **argv)
{
    sisb_options options = sisb_default_options();
    const char *output = NULL;
    const char *occlusionPath = NULL;
    const char *occlusionSetting = NULL; // The last option that changes the ambient occlusion
    const char *occlusionSearch = NULL;  // The last one that does nothing with an ambient occlusion map
    int useGpu = 0;
    int inputCount = 0; // Inputs are moved to the front of argv

    for (int i = 1; i < argc; ++i) {
        const char *name = argv[i];
        if (name[0] != '-') {
            argv[inputCount++] = argv[i];
            continue;
        }

        // Options without a value
        if (!strcmp(name, "-h") || !strcmp(name, "--help")) {
            fputs(helpText, stdout);
            return 0;
        } else if (!strcmp(name, "--version")) {
            printf("ssbump %s, with si_ssbump %d.%d\n", SSBUMP_VERSION, SISB_VERSION_MAJOR, SISB_VERSION_MINOR);
            return 0;
        } else if (!strcmp(name, "--gpu")) {
            useGpu = 1;
            continue;
        } else if (!strcmp(name, "--wrap")) {
            options.edge = sisb_edge_wrap;
            continue;
        } else if (!strcmp(name, "--ao")) {
            options.occlusionInAlpha = 1;
            continue;
        } else if (!strcmp(name, "--ao-colors")) {
            options.occlusionInColors = 1;
            continue;
        } else if (!strcmp(name, "--flip-y")) {
            options.flipY = 1;
            continue;
        }

        const char *value = i + 1 < argc ? argv[i + 1] : NULL;
        int ok = 0;
        if (!strcmp(name, "-o") || !strcmp(name, "--output")) {
            output = value;
            ok = value && (has_extension(value, ".tga") || has_extension(value, ".png"));
        } else if (!strcmp(name, "--scale")) {
            ok = value && parse_float(value, -1e6f, 1e6f, &options.scale);
        } else if (!strcmp(name, "--valve")) {
            ok = value && parse_float(value, -8e6f, 8e6f, &options.scale);
            options.scale /= 8.0f;
            options.shadowMode = sisb_shadow_valve;
            options.edge = sisb_edge_wrap;
            options.heightSource = sisb_height_alpha;
        } else if (!strcmp(name, "--heights")) {
            ok = value && parse_source(value, &options.heightSource);
        } else if (!strcmp(name, "--blur")) {
            ok = value && parse_float(value, 0.0f, 1e6f, &options.blurRadius);
        } else if (!strcmp(name, "--shadow")) {
            ok = value && parse_float(value, 0.0f, 1.0f, &options.shadow);
        } else if (!strcmp(name, "--brightness")) {
            ok = value && parse_float(value, 0.0f, 1e6f, &options.brightness);
        } else if (!strcmp(name, "--directions")) {
            ok = value && parse_count(value, &options.directions);
        } else if (!strcmp(name, "--samples")) {
            ok = value && parse_count(value, &options.samples);
        } else if (!strcmp(name, "--distance")) {
            ok = value && parse_count(value, &options.maxDistance);
        } else if (!strcmp(name, "--ao-map")) {
            occlusionPath = value;
            options.occlusionInColors = 1;
            ok = value != NULL;
        } else if (!strcmp(name, "--ao-strength")) {
            ok = value && parse_float(value, 0.0f, 1e6f, &options.occlusionStrength);
            occlusionSetting = name;
        } else if (!strcmp(name, "--ao-radius")) {
            ok = value && parse_count(value, &options.occlusionRadius);
            occlusionSetting = occlusionSearch = name;
        } else if (!strcmp(name, "--ao-directions")) {
            ok = value && parse_count(value, &options.occlusionDirections);
            occlusionSetting = occlusionSearch = name;
        } else if (!strcmp(name, "--ao-samples")) {
            ok = value && parse_count(value, &options.occlusionSamples);
            occlusionSetting = occlusionSearch = name;
        } else {
            fprintf(stderr, "Unknown option %s. Try ssbump --help\n", name);
            return 1;
        }
        if (!value) {
            fprintf(stderr, "%s needs a value. Try ssbump --help\n", name);
            return 1;
        }
        if (!ok) {
            fprintf(stderr, "%s cannot be \"%s\". Try ssbump --help\n", name, value);
            return 1;
        }
        ++i;
    }

    if (inputCount == 0) {
        fputs(helpText, stderr);
        return 1;
    }
    if (inputCount > 1 && (output || occlusionPath)) {
        fprintf(stderr, "%s only works with a single height map\n", output ? "--output" : "--ao-map");
        return 1;
    }
    if (occlusionPath && occlusionSearch) {
        fprintf(stderr, "%s does nothing with --ao-map, which is used as it is. Only --ao-strength can change it\n", occlusionSearch);
        return 1;
    }
    if (occlusionSetting && !options.occlusionInColors) {
        options.occlusionInAlpha = 1;
    }

    sisb_gpu *gpu = NULL;
    if (useGpu && !(gpu = open_gpu())) {
        return 1;
    }
    int failed = 0;
    for (int i = 0; i < inputCount; ++i) {
        failed |= output ? !bake_file(gpu, argv[i], output, occlusionPath, &options)
                         : !bake_to_default_name(gpu, argv[i], occlusionPath, &options);
    }
    close_gpu(gpu);
    return failed;
}
