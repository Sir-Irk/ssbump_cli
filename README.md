# ssbump

A small command line tool that bakes self-shadowing bump maps (SSBUMP) from height map images, for the Source engine and others.

```
ssbump wall.png --scale 2 --wrap --ao
```

This writes `wall-ssbump.tga`. Use `-o` to pick the name, as `.tga` or `.png`. You can pass several height maps at once, for example `ssbump *.png`.

It reads PNG, TGA, JPG, BMP, PSD, HDR and more. 16 bit PNGs keep their full precision, which avoids steps on smooth slopes.

The baking is done by [si_ssbump](https://github.com/Sir-Irk/si_ssbump), a single header library for C and C++. Its README explains what the channels mean and how to light with an SSBUMP.

### Download

`ssbump.exe` for 64 bit Windows is on the [releases page](https://github.com/Sir-Irk/ssbump_cli/releases). It does not need to be installed. You can also drop height maps onto it to bake them with the default options.

On other systems, [build it](#building) from the source.

### Options

| Option | What it does |
| --- | --- |
| `-o`, `--output <file>` | Where to write the SSBUMP. Only for a single height map |
| `--gpu` | Bakes on the graphics card. [See below](#baking-on-the-graphics-card) |
| `--scale <number>` | Depth. At 1, white is 8 pixels above black. Negative sinks bright areas. Default 1 |
| `--heights <source>` | Where the image keeps its heights: `luminance`, `red` or `alpha`. Default `luminance` |
| `--wrap` | For textures that tile. Continues past the border from the opposite side |
| `--blur <pixels>` | Blurs the heights first. Below 1 is off. Default 0 |
| `--ao` | Writes ambient occlusion to the alpha channel. Without it there is no alpha channel |
| `--flip-y` | Swaps green and blue, for textures with y pointing up |
| `--shadow <0 to 1>` | Strength of the shadows. 0 gives the same light as a normal map. Default 1 |
| `--brightness <number>` | Multiplies red, green and blue. At 1, a flat surface is 147. Default 1 |
| `--valve <bumpscale>` | Bakes like Valve's `height2ssbump`. See below |
| `--directions <count>` | Directions to search for shadows around each pixel. Default 16 |
| `--samples <count>` | Heights to check along each direction. Default 16 |
| `--distance <pixels>` | How far away something can cast a shadow. Default 128 |
| `--ao-colors` | Darkens red, green and blue by the ambient occlusion, for games that ignore alpha. Add `--ao` to write it to alpha too |
| `--ao-map <file>` | Like `--ao-colors`, but with an ambient occlusion map that you already have. See below |
| `--ao-strength <number>` | Strength of the ambient occlusion. 0 is none, and above 1 is darker. Open areas stay white. Default 1 |
| `--ao-radius <pixels>` | Ambient occlusion fades out with distance and is gone this far away. Default is `--distance`, with no fade |
| `--ao-directions <count>` | Directions to search for ambient occlusion around each pixel. Default is `--directions` |
| `--ao-samples <count>` | Heights to check along each of those directions. Default is `--samples` |

The defaults suit most textures. Tall vertical walls need more, for example `--samples 32 --distance 256`.

`--ao-strength`, `--ao-radius`, `--ao-directions` and `--ao-samples` turn on `--ao`, unless you use `--ao-colors` or `--ao-map`. The last three make baking slower, because ambient occlusion then gets a search of its own.

### Ambient occlusion for the Source engine

The shaders of the Source engine ignore the alpha channel of an SSBUMP, so ambient occlusion has to be baked into red, green and blue. `--ao-map` does that with a map that you already have, and `--ao-colors` works it out from the height map:

```
ssbump wall.png --ao-map wall_ao.png
ssbump wall.png --ao-colors
```

The map has to be the same size as the height map. Its red channel is used, which works for grey images and for textures that pack ambient occlusion into red with other maps in green and blue. `--ao-strength` makes it weaker or stronger. The other `--ao-` settings only work without a map.

An SSBUMP already has shadows in its colors, and they block some of the same light as ambient occlusion. Baking both darkens low areas twice. If that is too dark, lower `--shadow` or `--ao-strength`. With `--shadow 0` nothing counts twice.

### Coming from height2ssbump

```
ssbump wall.tga --valve 8
```

`--valve` takes the bumpscale that you would give to Valve's `height2ssbump`. It uses that tool's darker and wider shadows, wraps around the borders, and reads heights from the alpha channel. Options after it can change that, for example `--valve 8 --heights luminance`.

The result is close but not identical. Valve's output is shifted by half a pixel, has some noise and keeps the heights in alpha.

### Baking on the graphics card

```
ssbump *.png --gpu
```

`--gpu` works with all the other options, and the result is normally within 1 or 2 out of 255 of the CPU. It needs OpenGL 4.3, so it does not work on macOS. If it cannot start, it says why and bakes nothing.

Starting OpenGL takes a moment on every run, so small maps are quicker without it. These are the times of the whole command, with loading and saving, on a Ryzen 5 5600X and a Radeon RX 6800 XT on Linux:

| Height map | CPU | `--gpu` |
| --- | --- | --- |
| 256x256 | 0.02 s | 0.04 s |
| 512x512 | 0.08 s | 0.05 s |
| 2048x2048 | 1.0 s | 0.15 s |
| 2048x2048 with `--ao --directions 32 --samples 32` | 4.2 s | 0.18 s |
| 4096x4096 | 5.2 s | 0.47 s |
| Ten of 1024x1024 | 3.3 s | 0.24 s |

It prints the name of the graphics card. If that is `llvmpipe`, there is no usable graphics driver and it runs on the CPU after all.

### Building

Any C compiler works, and there is nothing else to install:

```
cc -O2 ssbump.c -o ssbump -lm
```

With MSVC, from a developer command prompt:

```
cl /O2 ssbump.c
```

On Linux with a glibc older than 2.34, add `-ldl`. `-DSSBUMP_USE_GPU=0` leaves out `--gpu`.

`sh tests/test.sh ./ssbump` runs the tests. Add `gpu` at the end to test `--gpu` too.

### License

MIT. See [LICENSE](LICENSE). Images are read and written with [stb_image and stb_image_write](https://github.com/nothings/stb) by Sean Barrett and others, which are MIT or public domain.
