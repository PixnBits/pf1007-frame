#!/bin/sh
# Default extract uses the SD p3 backup gzip, not the live eMMC node.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
installer_setup
trap installer_cleanup EXIT

cat > "$T/fwtool-wrap.sh" << 'EOF'
#!/bin/sh
set -u
log=${PF_FWTOOL_LOG:?}
real=${PF_FWTOOL_REAL:?}
emmc=${PF_EMMC_DEV:?}
printf '%s\n' "$*" >> "$log"
for a in "$@"; do
    if [ "$a" = "$emmc" ]; then
        echo "fwtool saw PF_EMMC_DEV $a" >&2
        exit 97
    fi
    case "$a" in
        /dev | /dev/*)
            echo "fwtool saw device path $a" >&2
            exit 97
            ;;
    esac
done
exec "$real" "$@"
EOF
chmod +x "$T/fwtool-wrap.sh"

export PF_FWTOOL_REAL="$ROOT/out/host/fwtool"
export PF_FWTOOL="$T/fwtool-wrap.sh"
export PF_FWTOOL_LOG="$T/fwtool.log"
: > "$PF_FWTOOL_LOG"

if ! installer_run >"$T/out" 2>"$T/err"; then
    echo "backup extract failed" >&2
    cat "$T/err" >&2
    cat "$PF_FWTOOL_LOG" >&2
    exit 1
fi

if grep -F "$T/emmc.img" "$PF_FWTOOL_LOG"; then
    echo "fwtool was invoked on the eMMC image" >&2
    exit 1
fi
if grep -q 'emmc-mbr.img' "$PF_FWTOOL_LOG"; then
    echo "default extract used the real-mode slice path" >&2
    cat "$PF_FWTOOL_LOG" >&2
    exit 1
fi
if ! grep -q 'emmc-user.img' "$PF_FWTOOL_LOG"; then
    echo "fwtool was not called on the decompressed backup" >&2
    cat "$PF_FWTOOL_LOG" >&2
    exit 1
fi
if [ ! -f "$T/p1/firstboot/firmware.done" ]; then
    echo "firmware.done missing" >&2
    exit 1
fi
installer_emmc_unchanged
echo "test_extract_from_backup ok"
