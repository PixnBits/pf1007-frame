#!/bin/sh
# Compare one synthetic JPEG decoded by the host libjpeg (SIMD off) and the
# armhf NEON libjpeg. Not part of make test. Needs the armhf static library,
# a cross compiler, and qemu-arm so the device library actually runs.
set -eu
cd "$(dirname "$0")/.."
src="out/test-photos/small.jpg"
host_bin="out/bin/pf1007-jpeg-pixels"
arm_bin="out/bin/pf1007-jpeg-pixels-arm"
arm_lib="out/libjpeg/armhf/lib/libjpeg.a"
mkdir -p out/jpeg-check out/bin
if [ ! -f "$src" ]; then
    python3 tools/gen_test_photos.py out/test-photos
fi
if [ ! -x "$host_bin" ]; then
    echo "missing $host_bin (build it with make jpeg-neon-check)" >&2
    exit 1
fi
if [ ! -f "$arm_lib" ]; then
    echo "missing $arm_lib; run make frame once so the NEON library exists" >&2
    exit 1
fi
"$host_bin" "$src" out/jpeg-check/host.raw

cc_arm=""
frame_image="pf1007-frame-build:$(cat docker/frame.Dockerfile docker/snapshot.sources | sha256sum | awk '{print $1}')"
if command -v arm-linux-gnueabihf-gcc >/dev/null 2>&1; then
    cc_arm="arm-linux-gnueabihf-gcc"
elif docker image inspect "$frame_image" >/dev/null 2>&1; then
    docker run --rm --network=none -u "$(id -u):$(id -g)" -v "$PWD:/src" -w /src "$frame_image" \
        arm-linux-gnueabihf-gcc -std=c11 -O2 -I. -Iphoto -Iout/libjpeg/armhf/include \
        -o "$arm_bin" tools/jpeg_pixels.c photo/decoder_jpeg.c photo/exif.c \
        "$arm_lib" -lm -static
    cc_arm="docker"
else
    echo "no arm-linux-gnueabihf-gcc and no $frame_image; run make frame once" >&2
    exit 1
fi
if [ "$cc_arm" != "docker" ]; then
    "$cc_arm" -std=c11 -O2 -I. -Iphoto -Iout/libjpeg/armhf/include \
        -o "$arm_bin" tools/jpeg_pixels.c photo/decoder_jpeg.c photo/exif.c \
        "$arm_lib" -lm -static
fi

qemu=""
if command -v qemu-arm-static >/dev/null 2>&1; then
    qemu="qemu-arm-static"
elif command -v qemu-arm >/dev/null 2>&1; then
    qemu="qemu-arm"
else
    echo "no qemu-arm; install qemu-user-static to run the NEON decode" >&2
    exit 1
fi
"$qemu" "$arm_bin" "$src" out/jpeg-check/arm.raw
if ! cmp -s out/jpeg-check/host.raw out/jpeg-check/arm.raw; then
    echo "NEON decode differs from the host library" >&2
    exit 1
fi
echo "jpeg neon check ok"
