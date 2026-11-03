# Pure image-build checks. image/common.sh sources this file.
# No docker, no network, and no work at source time.

# $1 is a host path or a cpio target path. Return 0 when it must not ship.
# Regulatory database files and /lib/modules/*.ko are allowed. A follow-up
# build installs aic8800_*.ko under /lib/modules; those are drivers, not
# firmware, so the name check looks for firmware blob names rather than 8800.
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
        [ -n "$_fw_rel" ] || continue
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
