#!/bin/sh
# Host-native BusyBox 1.37.0 from the pinned tarball and busybox.config.
# The flag list is pf_mke2fs_backup_argv. No image build and no new source.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/layout.sh"

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

_argv=$(pf_mke2fs_backup_argv | tr '\n' ' ')
case "$_argv" in
    *"-i 8388608"*) ;;
    *) fail "argv missing -i 8388608: $_argv" ;;
esac
case "$_argv" in
    *"-N"*) fail "argv passed -N" ;;
esac

_sum=$(awk '$1 == "busybox" { print $3; exit }' "$ROOT/image/sources.lock")
[ -n "$_sum" ] || fail "sources.lock has no busybox entry"
_tarball=
if [ -n "${PF_SRC_CACHE:-}" ] && [ -f "$PF_SRC_CACHE/busybox" ]; then
    _tarball=$PF_SRC_CACHE/busybox
elif [ -f "$ROOT/out/src-cache/busybox" ]; then
    _tarball=$ROOT/out/src-cache/busybox
elif [ -f /home/pixnbits/projects/lgb-reviews/pf-installer/63-r6/src-cache/busybox ]; then
    _tarball=/home/pixnbits/projects/lgb-reviews/pf-installer/63-r6/src-cache/busybox
else
    fail "pinned busybox tarball is missing"
fi
_got=$(sha256sum "$_tarball" | awk '{ print $1 }')
[ "$_got" = "$_sum" ] || fail "busybox tarball hash mismatch"

_tag=$(cat "$ROOT/docker/image.Dockerfile" "$ROOT/docker/snapshot.sources" | sha256sum | awk '{ print $1 }')
_image=pf1007-image-build:$_tag
if ! docker image inspect "$_image" >/dev/null 2>&1; then
    fail "pinned image $_image is missing"
fi

_tmp=${TMPDIR:-/tmp}
_work=$(mktemp -d "$_tmp/mkfs-busybox.XXXXXX")
trap 'rm -rf "$_work"' EXIT
pf_mke2fs_backup_argv > "$_work/mke2fs.argv"
[ -s "$_work/mke2fs.argv" ] || fail "argv empty"

cat > "$_work/inner.sh" << 'EOF'
#!/bin/sh
set -eu
rm -rf /work/src /work/obj
mkdir -p /work/src /work/obj
tar -xjf /cache/busybox -C /work/src --strip-components=1
cp /src/image/initramfs/busybox.config /work/obj/.config
yes "" | make -C /work/src O=/work/obj oldconfig >/work/oldconfig.log
python3 - << 'PY'
from pathlib import Path
import sys
def lines(path):
    out = []
    for line in Path(path).read_text().splitlines():
        if line.startswith("CONFIG_") or (line.startswith("# CONFIG_") and line.endswith(" is not set")):
            out.append(line)
    return out
a = lines("/src/image/initramfs/busybox.config")
b = lines("/work/obj/.config")
if a != b:
    sa, sb = set(a), set(b)
    print("busybox oldconfig changed the committed config", file=sys.stderr)
    for line in sorted(sa - sb):
        print(" only committed", line, file=sys.stderr)
    for line in sorted(sb - sa):
        print(" only built", line, file=sys.stderr)
    sys.exit(1)
PY
make -C /work/src O=/work/obj -j"$(nproc)" busybox >/work/make.log
_secs=60038144
_bytes=$(awk -v s="$_secs" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }')
truncate -s "$_bytes" /work/p3.img
set --
while IFS= read -r _arg; do
    [ -n "$_arg" ] || continue
    set -- "$@" "$_arg"
done < /work/mke2fs.argv
set +e
/work/obj/busybox mke2fs "$@" /work/p3.img > /work/mke2fs.out 2> /work/mke2fs.err
_rc=$?
set -e
printf '%s\n' "$_rc" > /work/mkfs.rc
exit "$_rc"
EOF
chmod 755 "$_work/inner.sh"

_cache=$(CDPATH= cd -- "$(dirname "$_tarball")" && pwd)
docker run --rm --network none -u "$(id -u):$(id -g)" \
    -e HOME=/tmp \
    -v "$ROOT":/src:ro \
    -v "$_cache":/cache:ro \
    -v "$_work":/work \
    "$_image" sh /work/inner.sh

_rc=$(cat "$_work/mkfs.rc")
[ "$_rc" = 0 ] || fail "mke2fs rc $_rc"
_bytes=$(stat -c %s "$_work/p3.img")
[ "$_bytes" = 30739529728 ] || fail "image size $_bytes"
_mg=$(dd if="$_work/p3.img" bs=1 skip=1080 count=2 2>/dev/null | od -An -tx1 | tr -d ' \n')
case "$_mg" in
    53ef|53EF) ;;
    *) fail "magic $_mg" ;;
esac
_hex=$(dd if="$_work/p3.img" bs=1 skip=1144 count=16 2>/dev/null | od -An -tx1 | tr -d ' \n\t' | tr 'A-F' 'a-f')
[ "$_hex" = 50464241434b55500000000000000000 ] || fail "label $_hex"
printf '%s\n' "mkfs rc=$_rc magic=$_mg label=$_hex bytes=$_bytes"
echo "test_mkfs_busybox ok"
