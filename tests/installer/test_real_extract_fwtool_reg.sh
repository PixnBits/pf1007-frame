#!/bin/sh
# Real-mode extract must hand fwtool only regular files under $PF_WORK.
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
work=${PF_WORK:?}
dest=${PF_FIRMWARE_DEST:?}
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
    if [ -e "$a" ]; then
        if [ -L "$a" ] || [ ! -f "$a" ]; then
            echo "fwtool saw non-regular $a" >&2
            exit 97
        fi
        case "$a" in
            "$work"/* | "$dest"/*) ;;
            *)
                echo "fwtool saw regular file outside work: $a" >&2
                exit 97
                ;;
        esac
    fi
done
exec "$real" "$@"
EOF
chmod +x "$T/fwtool-wrap.sh"

export PF_EXTRACT_MODE=real
export PF_FWTOOL_REAL="$ROOT/out/host/fwtool"
export PF_FWTOOL="$T/fwtool-wrap.sh"
export PF_FWTOOL_LOG="$T/fwtool.log"
: > "$PF_FWTOOL_LOG"

if ! installer_run >"$T/out" 2>"$T/err"; then
    echo "real extract failed" >&2
    cat "$T/err" >&2
    echo "-- fwtool log --" >&2
    cat "$PF_FWTOOL_LOG" >&2
    exit 1
fi

if [ ! -s "$PF_FWTOOL_LOG" ]; then
    echo "fwtool was not invoked" >&2
    exit 1
fi
if grep -F "$T/emmc.img" "$PF_FWTOOL_LOG"; then
    echo "fwtool log names the eMMC image" >&2
    exit 1
fi
if ! grep -q 'emmc-mbr.img' "$PF_FWTOOL_LOG"; then
    echo "fwtool was not called on the MBR slice" >&2
    cat "$PF_FWTOOL_LOG" >&2
    exit 1
fi
if ! grep -q 'system.img' "$PF_FWTOOL_LOG"; then
    echo "fwtool was not called on the system slice" >&2
    cat "$PF_FWTOOL_LOG" >&2
    exit 1
fi

if [ ! -f "$T/p1/firstboot/firmware.done" ]; then
    echo "firmware.done missing" >&2
    exit 1
fi

for name in \
    aic_userconfig_8800dc.txt \
    fmacfw_calib_8800dc_h_u02.bin \
    fmacfw_patch_8800dc_h_u02.bin \
    fmacfw_patch_tbl_8800dc_h_u02.bin \
    fw_adid_8800dc_u02h.bin \
    fw_patch_8800dc_u02h.bin \
    fw_patch_table_8800dc_u02h.bin \
    silead/test_variant.fw \
    silead/gsl_m86_hd.fw
do
    if [ ! -f "$T/p1/firmware/$name" ]; then
        echo "missing $name" >&2
        exit 1
    fi
done
cmp "$T/p1/firmware/silead/test_variant.fw" "$T/fix/expected/test_variant.fw"
installer_emmc_unchanged
installer_no_wifi_trace
echo "test_real_extract_fwtool_reg ok"
