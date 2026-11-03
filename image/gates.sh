# Pure image-build checks. image/common.sh sources this file.
# No docker, no network, and no work at source time.

# $1 is a host path or a cpio target path. Return 0 when it must not ship.
# Regulatory database files are allowed. A path whose text contains 8800 is
# forbidden unless it ends in .ko, so aic8800_*.ko modules pass and names such
# as fw_patch_table_8800d80_u02.bin, lmacfw_rf_8800d80_u02.bin, aic8800
# directories, and aic8800_fdrv.ko.bak do not. A firmware/*.bin path is
# forbidden at any depth, not only under /lib/firmware.
image_firmware_path_forbidden() {
    _fw_path=$1
    case "$_fw_path" in
        ./*) _fw_path=${_fw_path#./} ;;
    esac
    case "$_fw_path" in
        /*) _fw_rel=${_fw_path#/} ;;
        *) _fw_rel=$_fw_path ;;
    esac
    case "/$_fw_rel" in
        /lib/firmware/regulatory.db | /lib/firmware/regulatory.db.p7s | /lib/firmware)
            return 1
            ;;
        /lib/firmware/*)
            return 0
            ;;
    esac
    case "/$_fw_rel" in
        *.fw | *.fw/* | *aic*userconfig* | *8800*fw* | *fmacfw* | */silead | */silead/*)
            return 0
            ;;
    esac
    # mutation-anchor: fw-8800-name
    case "$_fw_rel" in
        *.ko) ;;
        *8800*) return 0 ;;
    esac
    # mutation-anchor: fw-8800-name-end
    # mutation-anchor: fw-firmware-bin
    case "$_fw_rel" in
        firmware/*.bin | */firmware/*.bin) return 0 ;;
    esac
    # mutation-anchor: fw-firmware-bin-end
    return 1
}

# $1 staging root. $2 is 1 when <root>/lib/firmware must exist.
# PF_NO_FIRMWARE=1 is the only mode; the check always runs in that mode.
image_assert_no_firmware() {
    # mutation-anchor: no-firmware
    _image_assert_no_firmware "$@"
    # mutation-anchor: no-firmware-end
}

_image_assert_no_firmware() {
    _fw_root=$1
    _fw_expect=${2:-0}
    if [ "${PF_NO_FIRMWARE:-1}" != 1 ]; then
        echo "PF_NO_FIRMWARE=1 is the only mode" >&2
        return 1
    fi
    if [ ! -d "$_fw_root" ]; then
        echo "not a directory: $_fw_root" >&2
        return 1
    fi
    _fw_dir=$_fw_root/lib/firmware
    if [ "$_fw_expect" = 1 ] && [ ! -d "$_fw_dir" ]; then
        echo "missing $_fw_dir" >&2
        return 1
    fi
    if [ -d "$_fw_dir" ]; then
        _fw_db=0
        _fw_p7s=0
        _fw_bad=0
        _fw_paths=$(mktemp)
        find "$_fw_dir" -mindepth 1 -print > "$_fw_paths"
        while IFS= read -r _fw_path; do
            [ -n "$_fw_path" ] || continue
            _fw_rel=${_fw_path#"$_fw_root"/}
            case "/$_fw_rel" in
                /lib/firmware/regulatory.db) _fw_db=1 ;;
                /lib/firmware/regulatory.db.p7s) _fw_p7s=1 ;;
                *)
                    echo "firmware path /$_fw_rel" >&2
                    _fw_bad=1
                    ;;
            esac
        done < "$_fw_paths"
        rm -f "$_fw_paths"
        if [ "$_fw_bad" != 0 ] || [ "$_fw_db" != 1 ] || [ "$_fw_p7s" != 1 ]; then
            echo "lib/firmware must contain only regulatory.db and regulatory.db.p7s" >&2
            return 1
        fi
    fi
    _fw_paths=$(mktemp)
    find "$_fw_root" -print > "$_fw_paths"
    while IFS= read -r _fw_path; do
        [ -n "$_fw_path" ] || continue
        _fw_rel=${_fw_path#"$_fw_root"/}
        [ "$_fw_path" != "$_fw_root" ] && [ -n "$_fw_rel" ] || continue
        if image_firmware_path_forbidden "$_fw_rel"; then
            echo "firmware path /$_fw_rel" >&2
            rm -f "$_fw_paths"
            return 1
        fi
    done < "$_fw_paths"
    rm -f "$_fw_paths"
    return 0
}

# $1 cpio list. file and dir target paths are checked. Both regulatory
# database entries must be present.
image_assert_no_firmware_list() {
    _fw_list=$1
    if [ "${PF_NO_FIRMWARE:-1}" != 1 ]; then
        echo "PF_NO_FIRMWARE=1 is the only mode" >&2
        return 1
    fi
    if [ ! -f "$_fw_list" ]; then
        echo "missing $_fw_list" >&2
        return 1
    fi
    _fw_db=0
    _fw_p7s=0
    while read -r _fw_kind _fw_target _fw_tail; do
        case "$_fw_kind" in
            "" | "#"*) continue ;;
        esac
        case "$_fw_target" in
            /lib/firmware/regulatory.db) _fw_db=1 ;;
            /lib/firmware/regulatory.db.p7s) _fw_p7s=1 ;;
        esac
        if image_firmware_path_forbidden "$_fw_target"; then
            echo "firmware path $_fw_target" >&2
            return 1
        fi
    done < "$_fw_list"
    if [ "$_fw_db" != 1 ] || [ "$_fw_p7s" != 1 ]; then
        echo "regulatory.db entries missing from $_fw_list" >&2
        return 1
    fi
    return 0
}

# Print cpio-list lines that install firmware or the upstream driver tree.
# The two AIC8800 modules are allowed. Returns 1 when anything else matches.
image_cpio_forbidden_lines() {
    # mutation-anchor: cpio-forbidden
    _cpio_list=$1
    _cpio_tmp=$(mktemp)
    grep -E '\.fw|aic_userconfig|fmacfw|/silead/|/fw/|driver_fw/fw|third_party/aic8800' \
        "$_cpio_list" > "$_cpio_tmp" || true
    grep -E '8800|\.ko(\.[a-z0-9]+)?( |$)' "$_cpio_list" | grep -v -E \
        '^file /lib/modules/aic8800_(bsp|fdrv)\.ko ([^ ]*/)?modules/aic8800_(bsp|fdrv)\.ko 644 0 0$' \
        >> "$_cpio_tmp" || true
    if [ -s "$_cpio_tmp" ]; then
        cat "$_cpio_tmp" >&2
        rm -f "$_cpio_tmp"
        return 1
    fi
    rm -f "$_cpio_tmp"
    return 0
    # mutation-anchor: cpio-forbidden-end
}
