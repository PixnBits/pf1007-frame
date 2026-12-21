#!/bin/sh
# Mutations of the ARMv7 SHA-256 path. Each one must make
# streamstat --selftest fail. Docker with --network none, pinned images.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
cd "$ROOT"
survived=0
survivor_n=0

report() {
    printf '%s | %s | %s\n' "$1" "$2" "$3"
    if [ "$3" != caught ]; then
        survived=1
        survivor_n=$((survivor_n + 1))
    fi
}

skip() {
    echo "SKIP check_sha_mutations: $1"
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

prepare() {
    work=$(mktemp -d)
    pf_tmp_register "$work"
    mkdir -p "$work/tools/fw" "$work/third_party"
    cp "$ROOT/Makefile" "$work/Makefile"
    cp "$ROOT/tools/fw/streamstat.c" "$work/tools/fw/streamstat.c"
    cp -a "$ROOT/third_party/sha256-armv4" "$work/third_party/"
    # Targets are container paths. A host absolute link does not resolve
    # under `docker run -v "$work:/src"`.
    ln -s /opt/pf-docker "$work/docker"
    ln -s /opt/pf-lvgl "$work/third_party/lvgl"
    # Keep the directory for the caller. A failure before this line still
    # removes it when the subshell exits.
    pf_tmp_handoff "$work"
    printf '%s\n' "$work"
}

docker_make() {
    work=$1
    shift
    docker run --rm --network none -u "$(id -u):$(id -g)" \
        -v "$work:/src" -w /src \
        -v "$ROOT/docker:/opt/pf-docker:ro" \
        -v "$ROOT/third_party/lvgl:/opt/pf-lvgl:ro" \
        "$FRAME_IMAGE" \
        make "$@" CC=arm-linux-gnueabihf-gcc
}

selftest_rc() {
    work=$1
    set +e
    docker run --rm --network none \
        -v "$work/out/kat:/work:ro" "$QEMU_IMAGE" \
        qemu-arm -cpu cortex-a7 /work/streamstat-arm --selftest >/dev/null
    rc=$?
    set -e
    printf '%s\n' "$rc"
}

# Build, run --selftest, and require a non-zero status.
expect_caught() {
    mutation=$1
    work=$2
    set +e
    build=$(docker_make "$work" out/kat/streamstat-arm 2>&1)
    brc=$?
    set -e
    if [ "$brc" -ne 0 ]; then
        report "$mutation" "build" survived
        printf '%s\n' "$build" >&2
        rm -rf "$work"
        return
    fi
    rc=$(selftest_rc "$work")
    if [ "$rc" -ne 0 ]; then
        report "$mutation" "streamstat --selftest" caught
    else
        report "$mutation" "streamstat --selftest" survived
    fi
    rm -rf "$work"
}

printf '%s\n' 'mutation | failing test name(s) | result'

# prepare runs under $(...). Arm here so the work directory stays on
# this shell's list after the function returns.
pf_tmp_arm

# (i) Flip one round constant in the generated assembly.
work=$(prepare)
docker_make "$work" out/gen/sha256-core.S
sed -i 's/0x428a2f98/0x428a2f99/' "$work/out/gen/sha256-core.S"
touch "$work/out/gen/sha256-core.S"
expect_caught flip-k256 "$work"

# (ii) Report neon but run the integer block function.
work=$(prepare)
sed -i '/\/\* mutation-anchor: impl-dispatch \*\//,/\/\* mutation-anchor: impl-dispatch-end \*\//c\
        *fn = sha256_block_data_order;' \
    "$work/tools/fw/streamstat.c"
expect_caught neon-reports-integer "$work"

# (iii) Drop the self-check fallback so a bad asm result would be kept.
work=$(prepare)
sed -i '/\/\* mutation-anchor: selfcheck-fallback \*\//,/\/\* mutation-anchor: selfcheck-fallback-end \*\//d' \
    "$work/tools/fw/streamstat.c"
expect_caught no-selfcheck-fallback "$work"

# (iv) Always hash with C while the selected name stays arm or neon.
work=$(prepare)
sed -i '/\/\* mutation-anchor: impl-dispatch \*\//,/\/\* mutation-anchor: impl-dispatch-end \*\//c\
        *fn = sha256_block_c;' \
    "$work/tools/fw/streamstat.c"
expect_caught select-c-report-asm "$work"

# (v) Change the embedded 64 MiB digest.
work=$(prepare)
sed -i 's/1046642938b3953ffdebcc09046cfe21c76b49c418254b64593a1b47c9bd2852/0046642938b3953ffdebcc09046cfe21c76b49c418254b64593a1b47c9bd2852/' \
    "$work/tools/fw/streamstat.c"
expect_caught bad-expected-digest "$work"

# (vi) Drop the 0..130 length sweep, and drop the large-stream compare.
work=$(prepare)
sed -i '/\/\* mutation-anchor: kat-len-sweep \*\//,/\/\* mutation-anchor: kat-len-sweep-end \*\//d' \
    "$work/tools/fw/streamstat.c"
expect_caught drop-len-sweep "$work"

work=$(prepare)
sed -i '/\/\* mutation-anchor: kat-large \*\//,/\/\* mutation-anchor: kat-large-end \*\//d' \
    "$work/tools/fw/streamstat.c"
expect_caught drop-large-stream "$work"

# (vii) Feed aligned 64-byte chunks so a block-boundary bug would be missed.
work=$(prepare)
sed -i '/\/\* mutation-anchor: kat-chunk-schedule \*\//,/\/\* mutation-anchor: kat-chunk-schedule-end \*\//c\
    chunk = 64;' \
    "$work/tools/fw/streamstat.c"
expect_caught aligned-chunks "$work"

n=$(printf '%s\n' \
    flip-k256 neon-reports-integer no-selfcheck-fallback select-c-report-asm \
    bad-expected-digest drop-len-sweep drop-large-stream aligned-chunks \
    | wc -l | tr -d ' ')
printf 'sha mutations: %s\n' "$n"
printf 'sha mutation survivors: %s\n' "$survivor_n"
exit "$survived"
