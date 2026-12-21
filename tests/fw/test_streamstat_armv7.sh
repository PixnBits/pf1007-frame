#!/bin/sh
# Cross-build the frame streamstat and run the known-answer test under qemu.
# CPU: cortex-a7 (the A33). QEMU's cortex-a7 sets HWCAP_NEON, so impl=neon
# must pass. Docker uses --network none and the pinned local images only.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"

skip() {
    echo "SKIP test_streamstat_armv7: $1"
    if [ "${PF_REQUIRE_KAT:-}" = 1 ]; then
        exit 1
    fi
    exit 0
}

FRAME_IMAGE=pf1007-frame-build:$(cat docker/frame.Dockerfile docker/snapshot.sources | sha256sum | awk '{ print $1 }')
QEMU_IMAGE=pf1007-qemu-kat:$(cat docker/qemu.Dockerfile docker/snapshot.sources | sha256sum | awk '{ print $1 }')

if ! command -v docker >/dev/null 2>&1; then
    skip "docker is not installed"
fi
if ! docker image inspect "$FRAME_IMAGE" >/dev/null 2>&1; then
    skip "frame image $FRAME_IMAGE is not present"
fi
if ! docker image inspect "$QEMU_IMAGE" >/dev/null 2>&1; then
    skip "qemu image $QEMU_IMAGE is not present"
fi

docker run --rm --network none -u "$(id -u):$(id -g)" \
    -v "$ROOT:/src" -w /src "$FRAME_IMAGE" \
    make out/kat/streamstat-arm CC=arm-linux-gnueabihf-gcc

self=$(docker run --rm --network none \
    -v "$ROOT/out/kat:/work:ro" "$QEMU_IMAGE" \
    qemu-arm -cpu cortex-a7 /work/streamstat-arm --selftest)
printf '%s\n' "$self"
printf '%s\n' "$self" | grep -qx 'impl=c ok'
printf '%s\n' "$self" | grep -qx 'impl=arm ok'
printf '%s\n' "$self" | grep -qx 'impl=neon ok'
if printf '%s\n' "$self" | grep -q 'FAIL'; then
    echo "selftest reported FAIL" >&2
    exit 1
fi

d=$(mktemp -d)
pf_tmp_register "$d"
trap 'rm -rf "$d"' EXIT
cat > "$d/gen.c" << 'EOF'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
/* Same bytes as tools/fw/streamstat.c kat_stream: seed 0xC0FFEE01,
 * xorshift32, zero while index % 9973 < 2500.
 */
int main(int argc, char **argv)
{
    unsigned long long total;
    unsigned long long idx = 0;
    uint32_t x = 0xC0FFEE01u;
    unsigned char buf[65536];
    size_t n = 0;
    if (argc != 2) {
        return 2;
    }
    total = strtoull(argv[1], 0, 10);
    while (idx < total) {
        unsigned char b;
        if ((idx % 9973ull) < 2500ull) {
            b = 0;
        } else {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            b = (unsigned char)x;
        }
        buf[n++] = b;
        idx++;
        if (n == sizeof buf) {
            if (fwrite(buf, 1, n, stdout) != n) {
                return 1;
            }
            n = 0;
        }
    }
    if (n != 0 && fwrite(buf, 1, n, stdout) != n) {
        return 1;
    }
    return 0;
}
EOF
cc -O2 -o "$d/gen" "$d/gen.c"
make -C "$ROOT" -s out/host/streamstat >/dev/null
# 256 MiB. One file so sha256sum, host streamstat, and qemu see the same bytes.
"$d/gen" 268435456 > "$d/stream.bin"
want=$(sha256sum "$d/stream.bin" | awk '{ print $1 }')
"$ROOT/out/host/streamstat" -s "$d/host.stat" -o /dev/null < "$d/stream.bin"
docker run --rm --network none -i \
    -v "$ROOT/out/kat:/work:ro" "$QEMU_IMAGE" \
    qemu-arm -cpu cortex-a7 /work/streamstat-arm -o /dev/null \
    < "$d/stream.bin" >"$d/arm.stdout" 2>"$d/arm.stat"
[ ! -s "$d/arm.stdout" ]
host_sha=$(awk -F= '$1=="sha256"{print $2}' "$d/host.stat")
arm_sha=$(awk -F= '$1=="sha256"{print $2}' "$d/arm.stat")
host_bytes=$(awk -F= '$1=="bytes"{print $2}' "$d/host.stat")
arm_bytes=$(awk -F= '$1=="bytes"{print $2}' "$d/arm.stat")
host_nz=$(awk -F= '$1=="nonzero"{print $2}' "$d/host.stat")
arm_nz=$(awk -F= '$1=="nonzero"{print $2}' "$d/arm.stat")
[ "$want" = "$host_sha" ]
[ "$want" = "$arm_sha" ]
[ "$host_bytes" = "268435456" ]
[ "$arm_bytes" = "$host_bytes" ]
[ "$arm_nz" = "$host_nz" ]
grep -qx 'impl=c' "$d/host.stat"
grep -qx 'impl=neon' "$d/arm.stat"
echo "test_streamstat_armv7 ok"
