# Pure image-build checks. image/common.sh sources this file.
# No docker, no network, and no work at source time.

# Refuse a symlink at an output subdirectory the image scripts read, and
# refuse anything under p1 or sd-p2 that is not a regular file or a directory.
# $1 is the output tree. The path is used as given. Links are not followed.
# Missing entries are allowed. Subdirs: p1, initramfs, sd-p2, sd-work.
pf_assert_tree_no_links() {
    _tn_out=$1
    # mutation-anchor: tree-links-p1
    if [ -L "$_tn_out/p1" ]; then
        echo "refuse symlink $_tn_out/p1" >&2
        return 1
    fi
    # mutation-anchor: tree-links-p1-end
    # mutation-anchor: tree-links-initramfs
    if [ -L "$_tn_out/initramfs" ]; then
        echo "refuse symlink $_tn_out/initramfs" >&2
        return 1
    fi
    # mutation-anchor: tree-links-initramfs-end
    # mutation-anchor: tree-links-sdp2
    if [ -L "$_tn_out/sd-p2" ]; then
        echo "refuse symlink $_tn_out/sd-p2" >&2
        return 1
    fi
    # mutation-anchor: tree-links-sdp2-end
    # mutation-anchor: tree-links-sdwork
    if [ -L "$_tn_out/sd-work" ]; then
        echo "refuse symlink $_tn_out/sd-work" >&2
        return 1
    fi
    # mutation-anchor: tree-links-sdwork-end
    if ! _pf_assert_tree_regular "$_tn_out/p1" tree-links-find-p1; then
        return 1
    fi
    if ! _pf_assert_tree_regular "$_tn_out/sd-p2" tree-links-find-sdp2; then
        return 1
    fi
    return 0
}

# $1 directory, $2 anchor id (tree-links-find-p1 or tree-links-find-sdp2).
# The anchors stay next to the find -P predicate so a mutation can see it.
_pf_assert_tree_regular() {
    _tr_dir=$1
    _tr_id=$2
    if [ ! -d "$_tr_dir" ] || [ -L "$_tr_dir" ]; then
        return 0
    fi
    _tr_list=$(mktemp)
    case "$_tr_id" in
        tree-links-find-p1)
            # mutation-anchor: tree-links-find-p1
            find -P "$_tr_dir" ! -type f ! -type d -print > "$_tr_list"
            # mutation-anchor: tree-links-find-p1-end
            ;;
        tree-links-find-sdp2)
            # mutation-anchor: tree-links-find-sdp2
            find -P "$_tr_dir" ! -type f ! -type d -print > "$_tr_list"
            # mutation-anchor: tree-links-find-sdp2-end
            ;;
        *)
            rm -f "$_tr_list"
            echo "refuse non-regular $_tr_dir" >&2
            return 1
            ;;
    esac
    if [ -s "$_tr_list" ]; then
        _tr_hit=$(head -n 1 "$_tr_list")
        rm -f "$_tr_list"
        if [ -L "$_tr_hit" ]; then
            echo "refuse symlink $_tr_hit" >&2
        else
            echo "refuse non-regular $_tr_hit" >&2
        fi
        return 1
    fi
    rm -f "$_tr_list"
    return 0
}

# $1 canonical parent of the SD target, $2 canonical dev output directory.
pf_refuse_dev_sd_dir() {
    # mutation-anchor: mksd-dev-dir-equal
    if [ "$1" != "$2" ]; then
        echo "dev firmware image must be in the dev output directory" >&2
        return 1
    fi
    # mutation-anchor: mksd-dev-dir-equal-end
    return 0
}

# $1 canonical SD target, $2 canonical out/image, $3 canonical out/image-devconsole.
pf_refuse_dev_sd_prefix() {
    # mutation-anchor: mksd-dev-prefix
    case "$1" in
        "$2" | "$2"/* | "$3" | "$3"/*)
            echo "dev firmware image must not be written under a release output" >&2
            return 1
            ;;
    esac
    # mutation-anchor: mksd-dev-prefix-end
    return 0
}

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
    # mutation-anchor: tree-links-gate-nofw
    if ! pf_assert_tree_no_links "$_fw_root"; then
        return 1
    fi
    # mutation-anchor: tree-links-gate-nofw-end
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
        # Dev mode may store caller-supplied firmware only under this output's
        # p1/firmware. Release mode leaves PF_FIRMWARE_DIR empty, so this is a no-op.
        _fw_dev_here=0
        # mutation-anchor: fw-dev-exempt-root
        if [ -n "${PF_FIRMWARE_DIR:-}" ] && [ -n "${PF_GEN_OUT:-}" ] \
            && [ "$(realpath -m "$_fw_root")" = "$(realpath -m "$PF_GEN_OUT")" ]; then
            _fw_dev_here=1
        fi
        # mutation-anchor: fw-dev-exempt-root-end
        # mutation-anchor: fw-dev-exempt-p1
        if [ "$_fw_dev_here" = 1 ]; then
            case "$_fw_rel" in
                p1/firmware | p1/firmware/*) continue ;;
            esac
        fi
        # mutation-anchor: fw-dev-exempt-p1-end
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
        '^file /lib/modules/(aic8800_(bsp|fdrv)|silead)\.ko ([^ ]*/)?modules/(aic8800_(bsp|fdrv)|silead)\.ko 644 0 0$' \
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

# $1 path to update-pub.pem. Text check only: exactly two
# "-----BEGIN PUBLIC KEY-----" lines, no PRIVATE text, and no
# PF1007-UPDATE-KEY-PLACEHOLDER marker (PF_UPD_KEY_PLACEHOLDER).
image_assert_update_pub_pem() {
    _up=$1
    if [ ! -e "$_up" ]; then
        echo "missing $_up" >&2
        return 1
    fi
    if [ -L "$_up" ] || [ ! -f "$_up" ]; then
        echo "update-pub.pem is not a regular file: $_up" >&2
        return 1
    fi
    # mutation-anchor: upd-pub-two-blocks
    _up_blocks=$(grep -F -x -c -- '-----BEGIN PUBLIC KEY-----' "$_up" || true)
    if [ "$_up_blocks" != 2 ]; then
        echo "update-pub.pem public key blocks $_up_blocks" >&2
        return 1
    fi
    # mutation-anchor: upd-pub-two-blocks-end
    # mutation-anchor: upd-pub-no-private
    if grep -F -q -- PRIVATE "$_up"; then
        echo "update-pub.pem contains PRIVATE" >&2
        return 1
    fi
    # mutation-anchor: upd-pub-no-private-end
    # mutation-anchor: upd-pub-no-placeholder
    if grep -F -q -- PF1007-UPDATE-KEY-PLACEHOLDER "$_up"; then
        echo "update-pub.pem contains placeholder" >&2
        return 1
    fi
    # mutation-anchor: upd-pub-no-placeholder-end
    return 0
}

# Update members: root-only apply, two copies of fw_printenv, the public
# key set, the eMMC boot script source, and the health-commit script.
# The public key file must pass image_assert_update_pub_pem.
# /run/pf-p1 is created at boot and is not a cpio entry.
image_assert_update_cpio_list() {
    _ul=$1
    _ul_print=
    _ul_set=
    if [ ! -f "$_ul" ]; then
        echo "missing $_ul" >&2
        return 1
    fi
    if ! grep -q '^file /usr/sbin/pf1007-apply .* 700 0 0$' "$_ul"; then
        echo "pf1007-apply must be mode 700 root" >&2
        return 1
    fi
    if ! grep -q '^file /usr/sbin/fw_printenv .* 755 0 0$' "$_ul"; then
        echo "fw_printenv missing from $_ul" >&2
        return 1
    fi
    if ! grep -q '^file /usr/sbin/fw_setenv .* 755 0 0$' "$_ul"; then
        echo "fw_setenv missing from $_ul" >&2
        return 1
    fi
    if grep -q '^slink /usr/sbin/fw_' "$_ul"; then
        echo "fw_printenv tools must be file copies, not symlinks" >&2
        return 1
    fi
    _ul_print=$(awk '$1 == "file" && $2 == "/usr/sbin/fw_printenv" { print $3 }' "$_ul")
    _ul_set=$(awk '$1 == "file" && $2 == "/usr/sbin/fw_setenv" { print $3 }' "$_ul")
    if [ -z "$_ul_print" ] || [ "$_ul_print" != "$_ul_set" ]; then
        echo "fw_setenv must be a second copy of fw_printenv" >&2
        return 1
    fi
    if ! grep -q '^file /etc/fw_env.config .* 644 0 0$' "$_ul"; then
        echo "fw_env.config missing from $_ul" >&2
        return 1
    fi
    if ! grep -q '^file /usr/share/pf1007/update-pub.pem .* 644 0 0$' "$_ul"; then
        echo "update-pub.pem missing from $_ul" >&2
        return 1
    fi
    # mutation-anchor: upd-pub-list-call
    _ul_pub=$(awk '$1 == "file" && $2 == "/usr/share/pf1007/update-pub.pem" { print $3 }' "$_ul")
    if [ -z "$_ul_pub" ]; then
        echo "update-pub.pem source missing from $_ul" >&2
        return 1
    fi
    case "$_ul_pub" in
        /*) _ul_pub_path=$_ul_pub ;;
        *) _ul_pub_path=$ROOT/$_ul_pub ;;
    esac
    if ! image_assert_update_pub_pem "$_ul_pub_path"; then
        return 1
    fi
    # mutation-anchor: upd-pub-list-call-end
    if ! grep -q '^file /usr/share/pfboot/boot-emmc.cmd .* 644 0 0$' "$_ul"; then
        echo "boot-emmc.cmd missing from $_ul" >&2
        return 1
    fi
    if ! grep -q '^file /usr/lib/pf1007/pf-update-commit.sh .* 755 0 0$' "$_ul"; then
        echo "pf-update-commit.sh missing from $_ul" >&2
        return 1
    fi
    if grep -q '/run/pf-p1' "$_ul"; then
        echo "cpio list must not contain /run/pf-p1" >&2
        return 1
    fi
    return 0
}

# Names from the manifest, or a basename of one of those names.
_image_release_manifest_names() {
    _rn_root=$1
    _rn_man=$2
    _rn_list=$(mktemp)
    find -P "$_rn_root" -type f -print > "$_rn_list"
    if [ -f "$_rn_root/initramfs/list.txt" ]; then
        awk '
            $0 ~ /^#/ || NF < 2 { next }
            { print $2; if (NF >= 3) print $3 }
        ' "$_rn_root/initramfs/list.txt" >> "$_rn_list"
    fi
    while IFS= read -r _rn_path; do
        [ -n "$_rn_path" ] || continue
        case "$_rn_path" in
            "$_rn_root"/*) _rn_rel=${_rn_path#"$_rn_root"/} ;;
            *) _rn_rel=$_rn_path ;;
        esac
        _rn_base=${_rn_rel##*/}
        if awk -v p="$_rn_rel" -v b="$_rn_base" '
            $1 ~ /^[0-9a-f]{64}$/ && NF >= 2 {
                name = $2
                base = name
                sub(/.*\//, "", base)
                if (name == p || base == b) found = 1
            }
            END { exit found ? 0 : 1 }
        ' "$_rn_man"; then
            echo "firmware manifest name $_rn_rel" >&2
            rm -f "$_rn_list"
            return 1
        fi
    done < "$_rn_list"
    rm -f "$_rn_list"
    return 0
}

# Any file whose sha256 appears in the manifest.
_image_release_manifest_hashes() {
    _rh_root=$1
    _rh_man=$2
    _rh_list=$(mktemp)
    find -P "$_rh_root" -type f -print > "$_rh_list"
    while IFS= read -r _rh_path; do
        [ -n "$_rh_path" ] || continue
        [ -f "$_rh_path" ] || continue
        _rh_hash=$(sha256sum "$_rh_path" | awk '{ print $1 }')
        if awk -v h="$_rh_hash" '
            $1 ~ /^[0-9a-f]{64}$/ && $1 == h { found = 1 }
            END { exit found ? 0 : 1 }
        ' "$_rh_man"; then
            echo "firmware manifest hash $_rh_path" >&2
            rm -f "$_rh_list"
            return 1
        fi
    done < "$_rh_list"
    rm -f "$_rh_list"
    return 0
}

# Hash column 3 of every `file` line in $1/initramfs/list.txt. Relative
# sources resolve against ROOT. The path is followed for reading only.
# A missing source is a failure.
_image_release_manifest_list_sources() {
    _ls_root=$1
    _ls_man=$2
    _ls_list=$_ls_root/initramfs/list.txt
    if [ ! -f "$_ls_list" ]; then
        return 0
    fi
    while read -r _ls_kind _ls_target _ls_src _ls_rest; do
        case "$_ls_kind" in
            file) ;;
            *) continue ;;
        esac
        [ -n "$_ls_src" ] || continue
        case "$_ls_src" in
            /*) _ls_path=$_ls_src ;;
            *) _ls_path=$ROOT/$_ls_src ;;
        esac
        if [ ! -e "$_ls_path" ]; then
            echo "missing list source $_ls_path" >&2
            return 1
        fi
        _ls_hash=$(sha256sum "$_ls_path" | awk '{ print $1 }')
        if awk -v h="$_ls_hash" '
            $1 ~ /^[0-9a-f]{64}$/ && $1 == h { found = 1 }
            END { exit found ? 0 : 1 }
        ' "$_ls_man"; then
            echo "firmware manifest hash $_ls_path" >&2
            return 1
        fi
    done < "$_ls_list"
    return 0
}

# Release trees reject manifest names, manifest hashes, list.txt sources,
# and p1/firmware. $1 root, $2 optional manifest (default image/firmware.sha256).
image_assert_release_manifest() {
    _rel_root=$1
    _rel_manifest=${2:-$ROOT/image/firmware.sha256}
    if [ ! -d "$_rel_root" ]; then
        echo "not a directory: $_rel_root" >&2
        return 1
    fi
    # mutation-anchor: tree-links-gate-manifest
    if ! pf_assert_tree_no_links "$_rel_root"; then
        return 1
    fi
    # mutation-anchor: tree-links-gate-manifest-end
    if [ ! -f "$_rel_manifest" ]; then
        echo "missing $_rel_manifest" >&2
        return 1
    fi
    # mutation-anchor: release-manifest-name
    if ! _image_release_manifest_names "$_rel_root" "$_rel_manifest"; then
        return 1
    fi
    # mutation-anchor: release-manifest-name-end
    # mutation-anchor: release-manifest-hash
    if ! _image_release_manifest_hashes "$_rel_root" "$_rel_manifest"; then
        return 1
    fi
    # mutation-anchor: release-manifest-hash-end
    # mutation-anchor: release-manifest-list-source
    if ! _image_release_manifest_list_sources "$_rel_root" "$_rel_manifest"; then
        return 1
    fi
    # mutation-anchor: release-manifest-list-source-end
    if [ -d "$_rel_root/p1/firmware" ]; then
        echo "firmware directory $_rel_root/p1/firmware" >&2
        return 1
    fi
    return 0
}

# $1 uInitrd path, $2 optional manifest. Skip the 64-byte mkimage header,
# gunzip, unpack with cpio, then image_assert_release_manifest on the root.
# Host tools only. Missing or non-regular input is a failure.
image_assert_release_uinitrd() {
    _ui_file=$1
    _ui_man=${2:-$ROOT/image/firmware.sha256}
    if [ ! -e "$_ui_file" ]; then
        echo "missing uInitrd" >&2
        return 1
    fi
    if [ -L "$_ui_file" ] || [ ! -f "$_ui_file" ]; then
        echo "uInitrd is not a regular file" >&2
        return 1
    fi
    _ui_dir=$(mktemp -d)
    if ! dd if="$_ui_file" of="$_ui_dir/payload.gz" bs=64 skip=1 status=none; then
        echo "uInitrd unpack failed" >&2
        rm -rf "$_ui_dir"
        return 1
    fi
    if ! gzip -dc "$_ui_dir/payload.gz" > "$_ui_dir/initrd.cpio"; then
        echo "uInitrd unpack failed" >&2
        rm -rf "$_ui_dir"
        return 1
    fi
    mkdir -p "$_ui_dir/root"
    set +e
    (cd "$_ui_dir/root" && cpio -idm --quiet --no-absolute-filenames \
        < "$_ui_dir/initrd.cpio") >"$_ui_dir/cpio.err" 2>&1
    _ui_rc=$?
    set -e
    if [ "$_ui_rc" -ne 0 ]; then
        if grep -v -E 'mknod|Operation not permitted|privileged' "$_ui_dir/cpio.err" | grep -q .; then
            cat "$_ui_dir/cpio.err" >&2
            echo "uInitrd unpack failed" >&2
            rm -rf "$_ui_dir"
            return 1
        fi
    fi
    if ! image_assert_release_manifest "$_ui_dir/root" "$_ui_man"; then
        rm -rf "$_ui_dir"
        return 1
    fi
    rm -rf "$_ui_dir"
    return 0
}

# mutation-anchor: layout-env-cpio
# $1 cpio archive, $2 tracked mbr-layout.env. The member must occur once
# and its bytes must match. Names may be relative or absolute. Host cpio
# only. This is not the release-manifest check.
image_assert_layout_env_cpio() {
    _le_cpio=$1
    _le_want=$2
    if [ ! -e "$_le_cpio" ] || [ -L "$_le_cpio" ] || [ ! -f "$_le_cpio" ]; then
        echo "initrd cpio is not a regular file" >&2
        return 1
    fi
    if [ ! -e "$_le_want" ] || [ -L "$_le_want" ] || [ ! -f "$_le_want" ]; then
        echo "layout env expected file missing" >&2
        return 1
    fi
    _le_dir=$(mktemp -d)
    if ! cpio -t < "$_le_cpio" > "$_le_dir/names" 2>"$_le_dir/err"; then
        echo "initrd cpio listing failed" >&2
        rm -rf "$_le_dir"
        return 1
    fi
    : > "$_le_dir/norm"
    while IFS= read -r _le_line || [ -n "$_le_line" ]; do
        _le_n=$_le_line
        case "$_le_n" in
            ./*) _le_n=${_le_n#./} ;;
        esac
        while :; do
            case "$_le_n" in
                /*) _le_n=${_le_n#/} ;;
                *) break ;;
            esac
        done
        printf '%s\n' "$_le_n" >> "$_le_dir/norm"
    done < "$_le_dir/names"
    _le_hits=$(grep -F -x -c 'usr/lib/pf1007/installer/lib/mbr-layout.env' "$_le_dir/norm" || true)
    if [ "$_le_hits" != 1 ]; then
        echo "initrd layout env count $_le_hits" >&2
        rm -rf "$_le_dir"
        return 1
    fi
    mkdir -p "$_le_dir/root"
    if ! (cd "$_le_dir/root" && cpio -idm --quiet --no-absolute-filenames \
        'usr/lib/pf1007/installer/lib/mbr-layout.env' './usr/lib/pf1007/installer/lib/mbr-layout.env' '/usr/lib/pf1007/installer/lib/mbr-layout.env' < "$_le_cpio") >"$_le_dir/unpack.err" 2>&1; then
        echo "initrd layout env unpack failed" >&2
        rm -rf "$_le_dir"
        return 1
    fi
    _le_got=$_le_dir/root/usr/lib/pf1007/installer/lib/mbr-layout.env
    if [ -L "$_le_got" ] || [ ! -f "$_le_got" ]; then
        echo "initrd layout env is not a regular file" >&2
        rm -rf "$_le_dir"
        return 1
    fi
    if ! cmp -s "$_le_got" "$_le_want"; then
        echo "initrd layout env bytes differ" >&2
        rm -rf "$_le_dir"
        return 1
    fi
    rm -rf "$_le_dir"
    return 0
}
# mutation-anchor: layout-env-cpio-end

# mutation-anchor: addp3-cpio
# $1 cpio archive, $2 optional expected binary. Member usr/bin/pf1007-addp3
# must occur once. When $2 is set, extracted bytes must match.
image_assert_addp3_cpio() {
    _ap_cpio=$1
    _ap_want=${2-}
    if [ ! -e "$_ap_cpio" ] || [ -L "$_ap_cpio" ] || [ ! -f "$_ap_cpio" ]; then
        echo "initrd cpio is not a regular file" >&2
        return 1
    fi
    _ap_dir=$(mktemp -d)
    if ! cpio -t < "$_ap_cpio" > "$_ap_dir/names" 2>"$_ap_dir/err"; then
        echo "initrd cpio listing failed" >&2
        rm -rf "$_ap_dir"
        return 1
    fi
    : > "$_ap_dir/norm"
    while IFS= read -r _ap_line || [ -n "$_ap_line" ]; do
        _ap_n=$_ap_line
        case "$_ap_n" in
            ./*) _ap_n=${_ap_n#./} ;;
        esac
        while :; do
            case "$_ap_n" in
                /*) _ap_n=${_ap_n#/} ;;
                *) break ;;
            esac
        done
        printf '%s\n' "$_ap_n" >> "$_ap_dir/norm"
    done < "$_ap_dir/names"
    _ap_hits=$(grep -F -x -c 'usr/bin/pf1007-addp3' "$_ap_dir/norm" || true)
    if [ "$_ap_hits" != 1 ]; then
        echo "initrd addp3 count $_ap_hits" >&2
        rm -rf "$_ap_dir"
        return 1
    fi
    mkdir -p "$_ap_dir/root"
    if ! (cd "$_ap_dir/root" && cpio -idm --quiet --no-absolute-filenames \
        'usr/bin/pf1007-addp3' './usr/bin/pf1007-addp3' '/usr/bin/pf1007-addp3' \
        < "$_ap_cpio") >"$_ap_dir/unpack.err" 2>&1; then
        echo "initrd addp3 unpack failed" >&2
        rm -rf "$_ap_dir"
        return 1
    fi
    _ap_got=$_ap_dir/root/usr/bin/pf1007-addp3
    if [ -L "$_ap_got" ] || [ ! -f "$_ap_got" ]; then
        echo "initrd addp3 is not a regular file" >&2
        rm -rf "$_ap_dir"
        return 1
    fi
    if [ ! -s "$_ap_got" ]; then
        echo "initrd addp3 is empty" >&2
        rm -rf "$_ap_dir"
        return 1
    fi
    if [ -n "$_ap_want" ]; then
        if [ ! -e "$_ap_want" ] || [ -L "$_ap_want" ] || [ ! -f "$_ap_want" ]; then
            echo "addp3 expected file missing" >&2
            rm -rf "$_ap_dir"
            return 1
        fi
        if ! cmp -s "$_ap_got" "$_ap_want"; then
            echo "initrd addp3 bytes differ" >&2
            rm -rf "$_ap_dir"
            return 1
        fi
    fi
    rm -rf "$_ap_dir"
    return 0
}
# mutation-anchor: addp3-cpio-end

# mutation-anchor: debugfs-cpio
# $1 cpio archive, $2 optional expected binary. Member usr/sbin/debugfs
# must occur once. When $2 is set, extracted bytes must match.
image_assert_debugfs_cpio() {
    _df_cpio=$1
    _df_want=${2-}
    if [ ! -e "$_df_cpio" ] || [ -L "$_df_cpio" ] || [ ! -f "$_df_cpio" ]; then
        echo "initrd cpio is not a regular file" >&2
        return 1
    fi
    _df_dir=$(mktemp -d)
    if ! cpio -t < "$_df_cpio" > "$_df_dir/names" 2>"$_df_dir/err"; then
        echo "initrd cpio listing failed" >&2
        rm -rf "$_df_dir"
        return 1
    fi
    : > "$_df_dir/norm"
    while IFS= read -r _df_line || [ -n "$_df_line" ]; do
        _df_n=$_df_line
        case "$_df_n" in
            ./*) _df_n=${_df_n#./} ;;
        esac
        while :; do
            case "$_df_n" in
                /*) _df_n=${_df_n#/} ;;
                *) break ;;
            esac
        done
        printf '%s\n' "$_df_n" >> "$_df_dir/norm"
    done < "$_df_dir/names"
    _df_hits=$(grep -F -x -c 'usr/sbin/debugfs' "$_df_dir/norm" || true)
    if [ "$_df_hits" != 1 ]; then
        echo "initrd debugfs count $_df_hits" >&2
        rm -rf "$_df_dir"
        return 1
    fi
    mkdir -p "$_df_dir/root"
    if ! (cd "$_df_dir/root" && cpio -idm --quiet --no-absolute-filenames \
        'usr/sbin/debugfs' './usr/sbin/debugfs' '/usr/sbin/debugfs' \
        < "$_df_cpio") >"$_df_dir/unpack.err" 2>&1; then
        echo "initrd debugfs unpack failed" >&2
        rm -rf "$_df_dir"
        return 1
    fi
    _df_got=$_df_dir/root/usr/sbin/debugfs
    if [ -L "$_df_got" ] || [ ! -f "$_df_got" ]; then
        echo "initrd debugfs is not a regular file" >&2
        rm -rf "$_df_dir"
        return 1
    fi
    if [ ! -s "$_df_got" ]; then
        echo "initrd debugfs is empty" >&2
        rm -rf "$_df_dir"
        return 1
    fi
    if [ -n "$_df_want" ]; then
        if [ ! -e "$_df_want" ] || [ -L "$_df_want" ] || [ ! -f "$_df_want" ]; then
            echo "debugfs expected file missing" >&2
            rm -rf "$_df_dir"
            return 1
        fi
        if ! cmp -s "$_df_got" "$_df_want"; then
            echo "initrd debugfs bytes differ" >&2
            rm -rf "$_df_dir"
            return 1
        fi
    fi
    rm -rf "$_df_dir"
    return 0
}
# mutation-anchor: debugfs-cpio-end
