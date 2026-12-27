#!/bin/sh
# Tests the command line tool. Returns 0 if everything passes.
#
#     sh tests/test.sh ./ssbump
#     sh tests/test.sh ./ssbump gpu     also compares --gpu with the CPU, which needs OpenGL 4.3
#
# Makes small PGM and PPM height maps and compares the pixels with the same hand-worked values as the tests of si_ssbump.
tool=$1
dir=$(mktemp -d) || exit 2
trap 'rm -rf "$dir"' EXIT
failures=0

fail()
{
    echo "  FAIL $1"
    failures=$((failures + 1))
}

# Pixel <index> of a TGA from the tool with <channels> channels, as "r g b" or "r g b a". Rows are stored bottom up.
pixel()
{
    od -An -v -tu1 -j $((18 + $2 * $3)) -N "$3" "$1" | awk '{ print $3, $2, $1 (NF > 3 ? " " $4 : "") }'
}

expect_pixel()
{
    actual=$(pixel "$1" "$2" "$3")
    [ "$actual" = "$4" ] || fail "$5: expected $4 but got $actual"
}

expect_error()
{
    what=$1
    shift
    if "$tool" "$@" > "$dir/log" 2>&1; then
        fail "$what should fail"
    elif [ ! -s "$dir/log" ]; then
        fail "$what should say why"
    fi
}

# Flat, 9x9
awk 'BEGIN { print "P5 9 9 255"; for (i = 0; i < 81; ++i) printf "d" }' > "$dir/flat.pgm"
"$tool" "$dir/flat.pgm" > "$dir/log" 2>&1 || fail "flat"
expect_pixel "$dir/flat-ssbump.tga" 40 3 "147 147 147" "flat"
[ "$(wc -c < "$dir/flat-ssbump.tga")" -eq $((18 + 81 * 3)) ] || fail "no alpha channel by default"
grep -q warning "$dir/log" || fail "flat heights give a warning"
"$tool" --ao --brightness 0.57735 "$dir/flat.pgm" > "$dir/log" 2>&1 || fail "flat with ambient occlusion"
expect_pixel "$dir/flat-ssbump.tga" 40 4 "85 85 85 255" "flat with ambient occlusion"

# Rises by 1 of 255 per pixel to the right, so a scale of 255 / 8 is a 45 degree slope. The bytes are letters
# that count up, because awk cannot print every byte in every locale.
awk 'BEGIN { print "P5 9 9 255"; for (i = 0; i < 81; ++i) printf "%s", substr("ABCDEFGHI", i % 9 + 1, 1) }' > "$dir/ramp.pgm"
"$tool" "$dir/ramp.pgm" -o "$dir/out.tga" --scale 31.875 --distance 2 > "$dir/log" 2>&1 || fail "ramp"
expect_pixel "$dir/out.tga" 40 3 "0 178 178" "ramp to the right"

# The same slope with 16 bits, rising by 1 of 65535 per pixel. In 8 bits it would be flat.
awk 'BEGIN { print "P5 9 9 65535"; for (i = 0; i < 81; ++i) printf "A%s", substr("ABCDEFGHI", i % 9 + 1, 1) }' > "$dir/deep.pgm"
"$tool" "$dir/deep.pgm" -o "$dir/out.tga" --scale 8191.875 --distance 2 > "$dir/log" 2>&1 || fail "16 bit ramp"
expect_pixel "$dir/out.tga" 40 3 "0 178 178" "16 bit ramp"

# Only red rises, so --heights red sees the ramp
awk 'BEGIN { print "P6 9 9 255"; for (i = 0; i < 81; ++i) printf "%szz", substr("ABCDEFGHI", i % 9 + 1, 1) }' > "$dir/red.ppm"
"$tool" "$dir/red.ppm" -o "$dir/out.tga" --scale 31.875 --distance 2 --heights red > "$dir/log" 2>&1 || fail "red heights"
expect_pixel "$dir/out.tga" 40 3 "0 178 178" "red heights"

# --valve takes the bumpscale, which is 8 times the scale, and later options still count
"$tool" "$dir/ramp.pgm" -o "$dir/out.tga" --valve 255 --heights luminance --shadow 0 > "$dir/log" 2>&1 || fail "--valve"
expect_pixel "$dir/out.tga" 40 3 "0 178 178" "--valve without shadows"
# In this mode a slope shadows itself a little
"$tool" "$dir/ramp.pgm" -o "$dir/out.tga" --valve 255 --heights luminance --distance 2 > "$dir/log" 2>&1 || fail "--valve"
[ "$(pixel "$dir/out.tga" 40 3)" != "0 178 178" ] || fail "--valve changes the shadows"
expect_error "--valve without alpha heights" "$dir/ramp.pgm" --valve 8

# The --ao- options turn on ambient occlusion and only change alpha. The middle column of the valley is 100 lower.
awk 'BEGIN { print "P5 9 9 255"; for (i = 0; i < 81; ++i) printf "%s", i % 9 == 4 ? "\024" : "x" }' > "$dir/valley.pgm"
alpha_of()
{
    "$tool" "$dir/valley.pgm" -o "$dir/out.tga" --scale 8 "$@" > "$dir/log" 2>&1 || fail "$*"
    [ "$(wc -c < "$dir/out.tga")" -eq $((18 + 81 * 4)) ] || fail "$* writes an alpha channel"
    [ "$(pixel "$dir/out.tga" 40 4 | cut -d " " -f 1-3)" = "$color" ] || fail "$* changes the color"
    pixel "$dir/out.tga" 40 4 | cut -d " " -f 4
}
"$tool" "$dir/valley.pgm" -o "$dir/out.tga" --scale 8 > "$dir/log" 2>&1 || fail "valley"
color=$(pixel "$dir/out.tga" 40 3)
normal=$(alpha_of --ao)
[ "$normal" -lt 255 ] || fail "a valley has ambient occlusion"
[ "$(alpha_of --ao-strength 1)" = "$normal" ] || fail "--ao-strength 1 is the default"
[ "$(alpha_of --ao-strength 0)" = 255 ] || fail "--ao-strength 0 is no ambient occlusion"
[ "$(alpha_of --ao-strength 2)" -lt "$normal" ] || fail "--ao-strength 2 is darker"
[ "$(alpha_of --ao-radius 2)" -gt "$normal" ] || fail "--ao-radius 2 is lighter"
[ "$(alpha_of --ao-directions 16 --ao-samples 16)" = "$normal" ] || fail "the default --ao-directions and --ao-samples"
[ "$(alpha_of --ao-directions 3)" != "$normal" ] || fail "--ao-directions changes the ambient occlusion"

# --ao-map darkens the colors. "@" is 64 and a flat surface is 147, so 147.2 * 64 / 255 is 37. 81 pixels of "@zz" only have it in red.
awk 'BEGIN { print "P5 9 9 255"; for (i = 0; i < 81; ++i) printf "@" }' > "$dir/ao.pgm"
awk 'BEGIN { print "P6 9 9 255"; for (i = 0; i < 81; ++i) printf "@zz" }' > "$dir/packed.ppm"
for map in ao.pgm packed.ppm; do
    "$tool" "$dir/flat.pgm" -o "$dir/out.tga" --ao-map "$dir/$map" > "$dir/log" 2>&1 || fail "--ao-map $map"
    [ "$(wc -c < "$dir/out.tga")" -eq $((18 + 81 * 3)) ] || fail "--ao-map $map writes no alpha channel"
    expect_pixel "$dir/out.tga" 40 3 "37 37 37" "--ao-map $map"
done
"$tool" "$dir/flat.pgm" -o "$dir/out.tga" --ao-strength 0.5 --ao-map "$dir/ao.pgm" > "$dir/log" 2>&1 || fail "--ao-map with a strength"
expect_pixel "$dir/out.tga" 40 3 "74 74 74" "--ao-map with a strength"
"$tool" "$dir/flat.pgm" -o "$dir/out.tga" --ao-map "$dir/ao.pgm" --ao > "$dir/log" 2>&1 || fail "--ao-map with --ao"
expect_pixel "$dir/out.tga" 40 4 "37 37 37 64" "--ao-map with --ao"
"$tool" "$dir/valley.pgm" -o "$dir/out.tga" --scale 8 --ao-colors --ao-directions 16 > "$dir/log" 2>&1 || fail "--ao-colors"
[ "$(wc -c < "$dir/out.tga")" -eq $((18 + 81 * 3)) ] || fail "--ao-colors writes no alpha channel"
[ "$(pixel "$dir/out.tga" 40 3 | cut -d " " -f 1)" -lt "$(echo "$color" | cut -d " " -f 1)" ] || fail "--ao-colors darkens the colors"

# A PNG can be read back, and several files at once each get their own output
"$tool" "$dir/ramp.pgm" -o "$dir/out.PNG" --ao --wrap --flip-y > "$dir/log" 2>&1 || fail "write a PNG"
"$tool" "$dir/out.PNG" "$dir/ramp.pgm" --heights luminance --blur 1.5 > "$dir/log" 2>&1 || fail "read the PNG"
[ -s "$dir/out-ssbump.tga" ] && [ -s "$dir/ramp-ssbump.tga" ] || fail "several files at once"
"$tool" "$dir/out.PNG" --heights alpha > "$dir/log" 2>&1 || fail "alpha heights"

"$tool" --help > "$dir/log" && [ -s "$dir/log" ] || fail "--help"
"$tool" --version > "$dir/log" && [ -s "$dir/log" ] || fail "--version"
expect_error "no height map"
expect_error "a missing file" "$dir/missing.png"
expect_error "a file that is not an image" "$0"
expect_error "one bad file of two" "$dir/missing.png" "$dir/ramp.pgm"
expect_error "alpha heights without alpha" "$dir/ramp.pgm" --heights alpha
expect_error "an unknown option" "$dir/ramp.pgm" --bogus
expect_error "a missing value" "$dir/ramp.pgm" --scale
expect_error "a value that is not a number" "$dir/ramp.pgm" --scale 2x
expect_error "NaN" "$dir/ramp.pgm" --scale nan
expect_error "0 samples" "$dir/ramp.pgm" --samples 0
expect_error "a negative strength" "$dir/ramp.pgm" --ao-strength -1
expect_error "a radius of 0" "$dir/ramp.pgm" --ao-radius 0
expect_error "0 ambient occlusion directions" "$dir/ramp.pgm" --ao-directions 0
expect_error "0 ambient occlusion samples" "$dir/ramp.pgm" --ao-samples 0
expect_error "shadow above 1" "$dir/ramp.pgm" --shadow 1.5
expect_error "an unknown output type" "$dir/ramp.pgm" -o "$dir/out.jpg"
expect_error "one output for two files" "$dir/ramp.pgm" "$dir/flat.pgm" -o "$dir/out.tga"
expect_error "a missing ambient occlusion map" "$dir/ramp.pgm" --ao-map "$dir/missing.png"
awk 'BEGIN { print "P5 3 27 255"; for (i = 0; i < 81; ++i) printf "@" }' > "$dir/shape.pgm"
expect_error "an ambient occlusion map of another size" "$dir/ramp.pgm" --ao-map "$dir/shape.pgm"
expect_error "one ambient occlusion map for two files" "$dir/ramp.pgm" "$dir/flat.pgm" --ao-map "$dir/ao.pgm"
expect_error "a radius for an ambient occlusion map" "$dir/ramp.pgm" --ao-map "$dir/ao.pgm" --ao-radius 4
expect_error "output over the ambient occlusion map" "$dir/ramp.pgm" --ao-map "$dir/out.tga" -o "$dir/./out.tga"
# The output never replaces the height map, however its path is written
cp "$dir/out.tga" "$dir/original"
expect_error "output over the input" "$dir/out.tga" -o "$dir/out.tga"
expect_error "output over the input by another path" "$dir/out.tga" -o "$dir/./out.tga"
if [ -e "$dir/OUT.TGA" ]; then
    expect_error "output over the input in upper case" "$dir/out.tga" -o "$dir/OUT.TGA"
fi
if ln "$dir/out.tga" "$dir/link.tga" 2> /dev/null; then
    expect_error "output over a link to the input" "$dir/out.tga" -o "$dir/link.tga"
fi
cmp -s "$dir/out.tga" "$dir/original" || fail "the height map changed"
expect_error "a folder that does not exist" "$dir/ramp.pgm" -o "$dir/missing/out.tga"

# Without OpenGL 4.3, --gpu says why and writes nothing. It never uses the CPU instead.
if ! "$tool" "$dir/ramp.pgm" -o "$dir/gpu.tga" --gpu > "$dir/log" 2>&1; then
    grep -q -e "--gpu" "$dir/log" || fail "--gpu should say why it does not work"
    [ ! -e "$dir/gpu.tga" ] || fail "--gpu wrote a file after it failed"
fi

# Bakes with the CPU and with --gpu. No byte should differ by more than 2. cmp prints the bytes that differ in octal.
compare_gpu()
{
    "$tool" "$@" -o "$dir/cpu.tga" > "$dir/log" 2>&1 || fail "$* on the CPU"
    if ! "$tool" --gpu "$@" -o "$dir/gpu.tga" > "$dir/log" 2>&1; then
        fail "--gpu $*: $(cat "$dir/log")"
        return
    fi
    [ "$(wc -c < "$dir/cpu.tga")" -eq "$(wc -c < "$dir/gpu.tga")" ] || fail "--gpu $* writes another size"
    worst=$(cmp -l "$dir/cpu.tga" "$dir/gpu.tga" | awk '
        function decimal(octal) { return int(octal / 100) * 64 + int(octal / 10) % 10 * 8 + octal % 10 }
        { d = decimal($2) - decimal($3); d = d < 0 ? -d : d; if (d > worst) worst = d }
        END { print worst + 0 }')
    [ "$worst" -le 2 ] || fail "--gpu $* differs by $worst"
}
if [ "$2" = gpu ]; then
    awk 'BEGIN { srand(1); print "P5 97 64 255"; for (i = 0; i < 97 * 64; ++i) printf "%c", 65 + int(rand() * 26) }' > "$dir/noise.pgm"
    awk 'BEGIN { srand(2); print "P5 97 64 255"; for (i = 0; i < 97 * 64; ++i) printf "%c", 65 + int(rand() * 58) }' > "$dir/noise-ao.pgm"
    noise=$dir/noise.pgm
    compare_gpu "$noise"
    compare_gpu "$noise" --scale -4 --wrap --ao --blur 2 --flip-y
    compare_gpu "$noise" --valve 32 --heights luminance --ao
    compare_gpu "$noise" --shadow 0.4 --brightness 0.6 --directions 9 --samples 24 --distance 200
    compare_gpu "$noise" --ao-colors --ao-radius 12 --ao-directions 20 --ao-samples 10 --ao-strength 1.5
    compare_gpu "$noise" --ao --ao-map "$dir/noise-ao.pgm"
    # Files of different sizes one after another
    "$tool" --gpu "$noise" "$dir/valley.pgm" "$noise" > "$dir/log" 2>&1 || fail "--gpu with several files"
    [ -s "$dir/noise-ssbump.tga" ] && [ -s "$dir/valley-ssbump.tga" ] || fail "--gpu writes every file"
    expect_error "--gpu with one bad file of two" --gpu "$dir/missing.png" "$noise"
fi

[ "$failures" -eq 0 ] && echo "passed" || echo "FAILED"
[ "$failures" -eq 0 ]
