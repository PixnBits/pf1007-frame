# shellcheck shell=sh
# Extract Wi-Fi and touch firmware. Unknown hashes warn and continue.

pf_fwtool() {
    "${PF_FWTOOL:-/usr/bin/fwtool}" "$@"
}

pf_check_firmware() {
    "${PF_CHECK_FIRMWARE:-/usr/lib/pf1007/check-firmware.sh}" "$@"
}

pf_debugfs() {
    "${PF_DEBUGFS:-/usr/sbin/debugfs}" "$@"
}

# Only the installer's gunzip work copy. Never other p3 or PF_WORK files.
pf_extract_remove_work_img() {
    _ei=${PF_EXTRACT_WORK_IMG:-}
    [ -n "$_ei" ] || return 0
    _ok=0
    if [ -n "${PF_P3:-}" ] && [ "$_ei" = "$PF_P3/emmc-user.img" ]; then
        _ok=1
    fi
    if [ -n "${PF_WORK:-}" ] && [ "$_ei" = "$PF_WORK/emmc-user.img" ]; then
        _ok=1
    fi
    if [ "$_ok" = 1 ]; then
        rm -f -- "$_ei" || true
    fi
    PF_EXTRACT_WORK_IMG=
    export PF_EXTRACT_WORK_IMG
}

pf_debugfs_quote() {
    _dq=$1
    _do=
    while [ -n "$_dq" ]; do
        _dc=${_dq%"${_dq#?}"}
        _dq=${_dq#?}
        case "$_dc" in
            '\'|'"') _do=${_do}\\$_dc ;;
            *) _do=${_do}$_dc ;;
        esac
    done
    printf '"%s"' "$_do"
}

pf_wifi_names() {
    printf '%s\n' \
        aic_userconfig_8800dc.txt \
        fmacfw_calib_8800dc_h_u02.bin \
        fmacfw_patch_8800dc_h_u02.bin \
        fmacfw_patch_tbl_8800dc_h_u02.bin \
        fw_adid_8800dc_u02h.bin \
        fw_patch_8800dc_u02h.bin \
        fw_patch_table_8800dc_u02h.bin
}

# Fail closed if a dumped firmware file is missing or all zero bytes.
# busybox tr/head/wc: a file of only NUL compresses to empty, so wc is 0.
pf_extract_nonzero_file() {
    _nz_path=$1
    _nz_code=$2
    _nz_what=$3
    _nz_detail=$4
    # mutation-anchor: extract-nonzero
    if [ ! -f "$_nz_path" ]; then
        pf_die "$_nz_code" "$_nz_what" "$_nz_detail"
    fi
    _nz_n=$(tr -d '\000' < "$_nz_path" | head -c 1 | wc -c)
    _nz_n=$(printf '%s' "$_nz_n" | tr -d ' \n')
    if [ "$_nz_n" = 0 ]; then
        pf_die "$_nz_code" "$_nz_what" "$_nz_detail"
    fi
    # mutation-anchor: extract-nonzero-end
}

pf_extract_from_image() {
    _img=$1
    _out=$2
    _mbr=$PF_WORK/mbr.txt
    pf_fwtool mbr "$_img" > "$_mbr" || {
        pf_die E-08.01 "stock system partition not found or not ext4" \
            "fwtool could not read the eMMC partition table"
    }
    _sys_start=
    _sys_size=
    _script=$PF_WORK/script.bin
    rm -f "$_script"
    while IFS= read -r _line; do
        set -- $_line
        _start=$2
        _size=$3
        _typ=$4
        case "$_typ" in
            05|0f|85) continue ;;
        esac
        _label=$(pf_fwtool ext4 "$_img" "$_start" "$_size" 2>/dev/null) || _label=
        if [ "$_label" = system ] && [ -z "$_sys_start" ]; then
            _sys_start=$_start
            _sys_size=$_size
        fi
        if [ ! -f "$_script" ]; then
            if pf_fwtool fat "$_img" script.bin "$_start" "$_size" \
                >"$PF_WORK/script.try" 2>/dev/null; then
                mv "$PF_WORK/script.try" "$_script"
            else
                rm -f "$PF_WORK/script.try"
            fi
        fi
    done < "$_mbr"
    if [ -z "$_sys_start" ]; then
        _why="no ext4 volume named system"
        if [ -n "${PF_EXTRACT_PREFIX_BYTES_USED:-}" ]; then
            _why="$_why (prefix ${PF_EXTRACT_PREFIX_BYTES_USED} bytes)"
        fi
        pf_die E-08.01 "stock system partition not found or not ext4" "$_why"
    fi
    # mutation-anchor: extract-sys-end
    if [ -n "${PF_EXTRACT_PREFIX_BYTES_USED:-}" ]; then
        _sys_end_sec=$(pf_awk_add "$_sys_start" "$_sys_size")
        _sys_end_b=$(pf_awk_mul "$_sys_end_sec" 512)
        if ! pf_awk_cmp "$_sys_end_b" le "$PF_EXTRACT_PREFIX_BYTES_USED"; then
            pf_die E-08.01 "stock system partition not found or not ext4" \
                "system volume extends past the extract prefix (prefix ${PF_EXTRACT_PREFIX_BYTES_USED} bytes)"
        fi
    fi
    # mutation-anchor: extract-sys-end-end
    if [ ! -f "$_script" ]; then
        pf_fwtool bootpkg "$_img" > "$_script" 2>/dev/null || true
    fi
    if [ ! -f "$_script" ]; then
        pf_die E-11.01 "touch variant (ctp_name) not found" "script.bin was not in the boot volume or boot package"
    fi
    mkdir -p "$_out"
    _sys_off=$(awk -v s="$_sys_start" 'BEGIN { printf "%.0f\n", s * 512 }')
    _sys_dev=$_img?offset=$_sys_off
    pf_wifi_names > "$PF_WORK/wifi.txt"
    while IFS= read -r _name; do
        [ -n "$_name" ] || continue
        if ! pf_fwtool ext4map "$_img" "$_sys_start" "$_sys_size" \
            "/vendor/modules/$_name" >/dev/null 2>"$PF_WORK/map.err"; then
            pf_die E-09.01 "required Wi-Fi firmware missing" "$_name is not in the stock system volume"
        fi
        _dump=$PF_WORK/wifi-$_name
        rm -f "$_dump"
        _q=$(pf_debugfs_quote "$_dump")
        if ! pf_debugfs -c -R "dump /vendor/modules/$_name $_q" "$_sys_dev" \
            >/dev/null 2>"$PF_WORK/debugfs.err"; then
            pf_die E-09.01 "required Wi-Fi firmware missing" "could not copy $_name"
        fi
        mv -f "$_dump" "$_out/$_name"
        pf_extract_nonzero_file "$_out/$_name" E-09.01 \
            "required Wi-Fi firmware missing" "$_name is all zero bytes"
    done < "$PF_WORK/wifi.txt"
    if ! pf_fwtool ext4map "$_img" "$_sys_start" "$_sys_size" \
        "/vendor/modules/gslX680new.ko" >/dev/null 2>"$PF_WORK/map.err"; then
        pf_die E-12.01 "touch firmware extraction failed" "gslX680new.ko is missing"
    fi
    _ko=$PF_WORK/gslX680new.ko
    _q=$(pf_debugfs_quote "$_ko")
    if ! pf_debugfs -c -R "dump /vendor/modules/gslX680new.ko $_q" "$_sys_dev" \
        >/dev/null 2>"$PF_WORK/debugfs.err"; then
        pf_die E-12.01 "touch firmware extraction failed" "could not copy gslX680new.ko"
    fi
    pf_extract_nonzero_file "$_ko" E-12.01 \
        "touch firmware extraction failed" "gslX680new.ko is all zero bytes"
    _variant=$(pf_fwtool scriptbin "$_script" ctp_para ctp_name) || _variant=
    if [ -z "$_variant" ]; then
        pf_die E-11.01 "touch variant (ctp_name) not found" "script.bin has no ctp_name"
    fi
    mkdir -p "$_out/silead"
    rm -f "$_out/silead/$_variant.fw" "$_out/silead/gsl_m86_hd.fw"
    if ! pf_fwtool gsl "$_ko" "$_variant" "$_out/silead/$_variant.fw"; then
        pf_die E-12.01 "touch firmware extraction failed" "fwtool gsl failed for $_variant"
    fi
    pf_extract_nonzero_file "$_out/silead/$_variant.fw" E-12.01 \
        "touch firmware extraction failed" "$_variant.fw is all zero bytes"
    # The shipping touch blob name.
    if [ "$_variant" != gsl_m86_hd ] && [ -f "$_out/silead/$_variant.fw" ]; then
        cp "$_out/silead/$_variant.fw" "$_out/silead/gsl_m86_hd.fw" 2>/dev/null || true
    fi
    if [ -f "$_out/silead/gsl_m86_hd.fw" ]; then
        pf_extract_nonzero_file "$_out/silead/gsl_m86_hd.fw" E-12.01 \
            "touch firmware extraction failed" "gsl_m86_hd.fw is all zero bytes"
    fi
}

# pf_dd_ro_range refuses a count above this. 128 MiB.
# Sparse truncate is not a copy and is capped at PF_LOGICAL_MAX (64 GiB).
# A 512-byte MBR image fails mbr-start-past-eof. A 4096-byte ext4 probe
# fails ext4-past-eof. The MBR file is therefore sparse out to the logical
# device size, and each ext4 probe is sparse out to that partition's byte
# length. Only the copied bytes are read from the source.
PF_DD_RO_MAX=${PF_DD_RO_MAX:-134217728}
PF_LOGICAL_MAX=${PF_LOGICAL_MAX:-68719476736}
# Boot package default offset is sector 38192. Copy this much from byte 0
# (24 MiB) so the header and a few MiB of payload are real bytes.
PF_BOOT_HEAD_BYTES=${PF_BOOT_HEAD_BYTES:-25165824}

# Byte counts above 2 GiB do not fit in signed 32-bit shell arithmetic.
pf_awk_cmp() {
    awk -v a="$1" -v op="$2" -v b="$3" 'BEGIN {
        a += 0
        b += 0
        ok = 0
        if (op == "lt" && a < b) ok = 1
        if (op == "le" && a <= b) ok = 1
        if (op == "gt" && a > b) ok = 1
        if (op == "ge" && a >= b) ok = 1
        if (op == "eq" && a == b) ok = 1
        exit (ok ? 0 : 1)
    }'
}

pf_awk_min() {
    awk -v a="$1" -v b="$2" 'BEGIN {
        a += 0
        b += 0
        if (a < b) printf "%.0f\n", a
        else printf "%.0f\n", b
    }'
}

pf_awk_mul() {
    awk -v a="$1" -v b="$2" 'BEGIN { printf "%.0f\n", (a + 0) * (b + 0) }'
}

pf_awk_add() {
    awk -v a="$1" -v b="$2" 'BEGIN { printf "%.0f\n", (a + 0) + (b + 0) }'
}

pf_awk_sub() {
    awk -v a="$1" -v b="$2" 'BEGIN {
        d = (a + 0) - (b + 0)
        if (d < 0) d = 0
        printf "%.0f\n", d
    }'
}

pf_align_down() {
    awk -v c="$1" -v u="$2" 'BEGIN {
        c += 0
        u += 0
        if (u <= 0) exit 1
        printf "%.0f\n", int(c / u) * u
    }'
}

pf_under_work() {
    uw_p=$1
    uw_w=${PF_WORK:?}
    case "$uw_p" in
        "$uw_w"/*) ;;
        *) return 1 ;;
    esac
    uw_rest=${uw_p#/}
    while [ -n "$uw_rest" ]; do
        uw_comp=${uw_rest%%/*}
        if [ -z "$uw_comp" ] || [ "$uw_comp" = ".." ] || [ "$uw_comp" = "." ]; then
            return 1
        fi
        case "$uw_rest" in
            */*) uw_rest=${uw_rest#*/} ;;
            *) break ;;
        esac
    done
    return 0
}

# Copy count_bytes from src at skip_bytes into dest.
# count_bytes must be > 0 and <= PF_DD_RO_MAX. dest must be under $PF_WORK.
# A symlink or other non-regular dest is refused. src is opened read-only
# (dd if=). The result is a regular file of exactly count_bytes.
# Sector-aligned ranges use bs=512 so skip and count stay in sectors
# (busybox dd has no iflag=skip_bytes). Other ranges use bs=1.
pf_dd_ro_range() {
    dr_src=$1
    dr_dest=$2
    dr_skip=$3
    dr_count=$4
    [ -n "${PF_WORK:-}" ] || pf_die E-08.01 "stock system partition not found or not ext4" "PF_WORK is unset"
    # mutation-anchor: dd-ro-numeric
    case "$dr_skip" in
        ''|*[!0-9]*) pf_die E-08.01 "stock system partition not found or not ext4" "dd skip is not a number" ;;
    esac
    case "$dr_count" in
        ''|*[!0-9]*) pf_die E-08.01 "stock system partition not found or not ext4" "dd count is not a number" ;;
    esac
    # mutation-anchor: dd-ro-numeric-end
    pf_under_work "$dr_dest" || pf_die E-08.01 "stock system partition not found or not ext4" "dd dest is outside PF_WORK"
    if [ "$dr_dest" = "$dr_src" ]; then
        pf_die E-08.01 "stock system partition not found or not ext4" "dd dest is the source"
    fi
    if [ -L "$dr_dest" ] || { [ -e "$dr_dest" ] && [ ! -f "$dr_dest" ]; }; then
        pf_die E-08.01 "stock system partition not found or not ext4" "dd dest is not a regular file"
    fi
    pf_awk_cmp "$dr_count" gt 0 || pf_die E-08.01 "stock system partition not found or not ext4" "dd count must be > 0"
    pf_awk_cmp "$dr_count" le "$PF_DD_RO_MAX" || pf_die E-08.01 "stock system partition not found or not ext4" "dd count exceeds $PF_DD_RO_MAX"
    if [ -L "$dr_src" ] || [ ! -e "$dr_src" ] || [ -d "$dr_src" ]; then
        pf_die E-08.01 "stock system partition not found or not ext4" "dd source is not a readable file or device"
    fi
    dr_aligned=$(awk -v s="$dr_skip" -v c="$dr_count" 'BEGIN {
        s += 0
        c += 0
        print (s % 512 == 0 && c % 512 == 0) ? 1 : 0
    }')
    rm -f "$dr_dest"
    if [ "$dr_aligned" = 1 ]; then
        dr_ssec=$(awk -v s="$dr_skip" 'BEGIN { printf "%.0f\n", int((s + 0) / 512) }')
        dr_csec=$(awk -v c="$dr_count" 'BEGIN { printf "%.0f\n", int((c + 0) / 512) }')
        dd if="$dr_src" of="$dr_dest" bs=512 skip="$dr_ssec" count="$dr_csec" status=none || true
    else
        pf_awk_cmp "$dr_skip" le 2147483647 || pf_die E-08.01 "stock system partition not found or not ext4" "unaligned dd skip is too large"
        pf_awk_cmp "$dr_count" le 2147483647 || pf_die E-08.01 "stock system partition not found or not ext4" "unaligned dd count is too large"
        dd if="$dr_src" of="$dr_dest" bs=1 skip="$dr_skip" count="$dr_count" status=none || true
    fi
    if [ -L "$dr_dest" ] || [ ! -f "$dr_dest" ]; then
        pf_die E-08.01 "stock system partition not found or not ext4" "dd did not leave a regular file"
    fi
    dr_got=$(stat -c %s "$dr_dest")
    pf_awk_cmp "$dr_got" eq "$dr_count" || pf_die E-08.01 "stock system partition not found or not ext4" "dd short read"
}

# Place one source sector into a regular file under $PF_WORK. The source
# is only the dd if=. conv=notrunc keeps a sparse logical size intact.
pf_place_sector() {
    ps_src=$1
    ps_dest=$2
    ps_lba=$3
    pf_under_work "$ps_dest" || pf_die E-08.01 "stock system partition not found or not ext4" "sector dest is outside PF_WORK"
    if [ -L "$ps_dest" ] || [ ! -f "$ps_dest" ]; then
        pf_die E-08.01 "stock system partition not found or not ext4" "sector dest is not a regular file"
    fi
    case "$ps_lba" in
        ''|*[!0-9]*) pf_die E-08.01 "stock system partition not found or not ext4" "bad sector" ;;
    esac
    pf_awk_cmp "$ps_lba" le 2147483647 || pf_die E-08.01 "stock system partition not found or not ext4" "sector is too large"
    dd if="$ps_src" of="$ps_dest" bs=512 skip="$ps_lba" seek="$ps_lba" count=1 conv=notrunc status=none
}

pf_src_bytes() {
    sb_src=$1
    if [ -b "$sb_src" ]; then
        sb_name=${sb_src##*/}
        sb_secs=$(cat "$(pf_sys)/block/$sb_name/size" 2>/dev/null) || return 1
        pf_awk_mul "$sb_secs" 512
        return 0
    fi
    if [ -f "$sb_src" ] && [ ! -L "$sb_src" ]; then
        stat -c %s "$sb_src"
        return 0
    fi
    return 1
}

pf_u8_hex() {
    uh_hex=$(od -An -tx1 -j "$2" -N 1 "$1" 2>/dev/null) || return 1
    uh_hex=$(printf '%s' "$uh_hex" | tr -d ' \n')
    case "$uh_hex" in
        '') return 1 ;;
        ?) uh_hex=0$uh_hex ;;
    esac
    printf '%s\n' "$uh_hex"
}

pf_le32_file() {
    le_hex=$(od -An -tx1 -j "$2" -N 4 "$1" 2>/dev/null) || return 1
    le_val=$(
        # shellcheck disable=SC2086
        set -- $le_hex
        if [ "$#" -ne 4 ]; then
            exit 1
        fi
        printf '%s\n' $((0x$1 + 0x$2 * 256 + 0x$3 * 65536 + 0x$4 * 16777216))
    ) || return 1
    printf '%s\n' "$le_val"
}

pf_mbr_slot() {
    ms_base=$((446 + $2 * 16))
    ms_typ=$(pf_u8_hex "$1" $((ms_base + 4))) || return 1
    ms_st=$(pf_le32_file "$1" $((ms_base + 8))) || return 1
    ms_ct=$(pf_le32_file "$1" $((ms_base + 12))) || return 1
    printf '%s %s %s\n' "$ms_typ" "$ms_st" "$ms_ct"
}

pf_sector_tmp() {
    rm -f "$PF_WORK/sec.tmp"
    dd if="$1" of="$PF_WORK/sec.tmp" bs=512 skip="$2" count=1 status=none
    [ -f "$PF_WORK/sec.tmp" ]
}

# Build a regular MBR image under $PF_WORK. Sector 0 and each EBR sector are
# copied. The file is sparse out to the logical device size so fwtool's
# start-past-EOF check sees the same partitions as the source.
pf_real_mbr_image() {
    mb_src=$1
    mb_dest=$2
    mb_src_bytes=$(pf_src_bytes "$mb_src") || pf_die E-08.01 "stock system partition not found or not ext4" "cannot size the eMMC"
    mb_logical=$(pf_awk_min "$mb_src_bytes" "$PF_LOGICAL_MAX")
    pf_awk_cmp "$mb_logical" ge 512 || pf_die E-08.01 "stock system partition not found or not ext4" "eMMC image is smaller than one sector"
    rm -f "$mb_dest"
    : > "$mb_dest"
    if [ -L "$mb_dest" ] || [ ! -f "$mb_dest" ]; then
        pf_die E-08.01 "stock system partition not found or not ext4" "MBR image is not a regular file"
    fi
    truncate -s "$mb_logical" "$mb_dest"
    pf_place_sector "$mb_src" "$mb_dest" 0
    : > "$PF_WORK/ebr-lbas.txt"
    : > "$PF_WORK/ebr-seen.txt"
    pf_sector_tmp "$mb_dest" 0
    mb_ext=
    mb_slot=0
    while [ "$mb_slot" -lt 4 ]; do
        mb_line=$(pf_mbr_slot "$PF_WORK/sec.tmp" "$mb_slot") || break
        mb_typ=${mb_line%% *}
        mb_rest=${mb_line#* }
        mb_st=${mb_rest%% *}
        mb_ct=${mb_rest#* }
        case "$mb_typ" in
            05|0f|85)
                if [ "$mb_ct" != 0 ]; then
                    mb_ext=$mb_st
                fi
                ;;
        esac
        mb_slot=$((mb_slot + 1))
    done
    if [ -z "$mb_ext" ]; then
        return 0
    fi
    mb_ebr=$mb_ext
    mb_n=0
    while [ "$mb_n" -lt 64 ]; do
        if grep -qxF "$mb_ebr" "$PF_WORK/ebr-seen.txt" 2>/dev/null; then
            break
        fi
        mb_off=$(pf_awk_mul "$mb_ebr" 512)
        mb_end=$(pf_awk_add "$mb_off" 512)
        pf_awk_cmp "$mb_end" le "$mb_logical" || break
        pf_awk_cmp "$mb_end" le "$mb_src_bytes" || break
        pf_place_sector "$mb_src" "$mb_dest" "$mb_ebr"
        printf '%s\n' "$mb_ebr" >> "$PF_WORK/ebr-lbas.txt"
        printf '%s\n' "$mb_ebr" >> "$PF_WORK/ebr-seen.txt"
        pf_sector_tmp "$mb_dest" "$mb_ebr"
        mb_line=$(pf_mbr_slot "$PF_WORK/sec.tmp" 1) || break
        mb_typ=${mb_line%% *}
        mb_rest=${mb_line#* }
        mb_st=${mb_rest%% *}
        mb_ct=${mb_rest#* }
        case "$mb_typ" in
            05|0f|85) ;;
            *) break ;;
        esac
        if [ "$mb_ct" = 0 ]; then
            break
        fi
        mb_ebr=$(pf_awk_add "$mb_ext" "$mb_st")
        mb_n=$((mb_n + 1))
    done
}

pf_real_copy_modules_from_ext4() {
    cm_img=$1
    cm_start=$2
    cm_size=$3
    cm_out=$4
    pf_wifi_names > "$PF_WORK/wifi.txt"
    while IFS= read -r cm_name; do
        [ -n "$cm_name" ] || continue
        if ! pf_fwtool ext4map "$cm_img" "$cm_start" "$cm_size" \
            "/vendor/modules/$cm_name" >/dev/null 2>"$PF_WORK/map.err"; then
            pf_die E-09.01 "required Wi-Fi firmware missing" "$cm_name is not in the stock system volume"
        fi
        cm_dump=$PF_WORK/wifi-$cm_name
        rm -f "$cm_dump"
        cm_q=$(pf_debugfs_quote "$cm_dump")
        if ! pf_debugfs -c -R "dump /vendor/modules/$cm_name $cm_q" "$cm_img" \
            >/dev/null 2>"$PF_WORK/debugfs.err"; then
            pf_die E-09.01 "required Wi-Fi firmware missing" "could not copy $cm_name"
        fi
        mv -f "$cm_dump" "$cm_out/$cm_name"
    done < "$PF_WORK/wifi.txt"
    if ! pf_fwtool ext4map "$cm_img" "$cm_start" "$cm_size" \
        "/vendor/modules/gslX680new.ko" >/dev/null 2>"$PF_WORK/map.err"; then
        pf_die E-12.01 "touch firmware extraction failed" "gslX680new.ko is missing"
    fi
    cm_ko=$PF_WORK/gslX680new.ko
    rm -f "$cm_ko"
    cm_q=$(pf_debugfs_quote "$cm_ko")
    if ! pf_debugfs -c -R "dump /vendor/modules/gslX680new.ko $cm_q" "$cm_img" \
        >/dev/null 2>"$PF_WORK/debugfs.err"; then
        pf_die E-12.01 "touch firmware extraction failed" "could not copy gslX680new.ko"
    fi
}

pf_real_copy_modules_mounted() {
    mo_src=$1
    mo_num=$2
    mo_out=$3
    mkdir -p "$PF_WORK/mnt-sys"
    if ! mount -o ro,noload "${mo_src}p${mo_num}" "$PF_WORK/mnt-sys"; then
        pf_die E-08.01 "stock system partition not found or not ext4" "mount of the system volume failed"
    fi
    pf_wifi_names > "$PF_WORK/wifi.txt"
    while IFS= read -r mo_name; do
        [ -n "$mo_name" ] || continue
        if [ ! -f "$PF_WORK/mnt-sys/vendor/modules/$mo_name" ]; then
            umount "$PF_WORK/mnt-sys" 2>/dev/null || true
            pf_die E-09.01 "required Wi-Fi firmware missing" "$mo_name"
        fi
        cp "$PF_WORK/mnt-sys/vendor/modules/$mo_name" "$mo_out/$mo_name"
    done < "$PF_WORK/wifi.txt"
    if [ ! -f "$PF_WORK/mnt-sys/vendor/modules/gslX680new.ko" ]; then
        umount "$PF_WORK/mnt-sys" 2>/dev/null || true
        pf_die E-12.01 "touch firmware extraction failed" "gslX680new.ko"
    fi
    cp "$PF_WORK/mnt-sys/vendor/modules/gslX680new.ko" "$PF_WORK/gslX680new.ko"
    umount "$PF_WORK/mnt-sys" 2>/dev/null || true
}

# Copy a bounded head, then sparse-extend and place any EBR that sits past
# that head so fwtool bootpkg can scan the partition table.
pf_real_bootpkg() {
    bp_src=$1
    bp_script=$2
    bp_src_bytes=$(pf_src_bytes "$bp_src") || return 1
    bp_head=$(pf_awk_min "$bp_src_bytes" "$PF_BOOT_HEAD_BYTES")
    bp_head=$(pf_align_down "$bp_head" 512)
    pf_awk_cmp "$bp_head" ge 512 || return 1
    pf_dd_ro_range "$bp_src" "$PF_WORK/emmc-head.img" 0 "$bp_head"
    bp_logical=$(pf_awk_min "$bp_src_bytes" "$PF_LOGICAL_MAX")
    if pf_awk_cmp "$bp_logical" gt "$bp_head"; then
        truncate -s "$bp_logical" "$PF_WORK/emmc-head.img"
    fi
    if [ -f "$PF_WORK/ebr-lbas.txt" ]; then
        while IFS= read -r bp_lba; do
            [ -n "$bp_lba" ] || continue
            bp_off=$(pf_awk_mul "$bp_lba" 512)
            if pf_awk_cmp "$bp_off" ge "$bp_head"; then
                pf_place_sector "$bp_src" "$PF_WORK/emmc-head.img" "$bp_lba"
            fi
        done < "$PF_WORK/ebr-lbas.txt"
    fi
    if ! pf_fwtool bootpkg "$PF_WORK/emmc-head.img" > "$bp_script" 2>/dev/null; then
        rm -f "$bp_script"
        return 1
    fi
    if [ ! -s "$bp_script" ]; then
        rm -f "$bp_script"
        return 1
    fi
    return 0
}

# mutation-anchor: real-fwtool-reg
pf_extract_real_mount() {
    rx_out=$1
    rx_src=${PF_EMMC_DEV:?}
    mkdir -p "$PF_WORK" "$rx_out"
    pf_real_mbr_image "$rx_src" "$PF_WORK/emmc-mbr.img"
    pf_fwtool mbr "$PF_WORK/emmc-mbr.img" > "$PF_WORK/mbr.txt" || pf_die E-08.01 "stock system partition not found or not ext4" "fwtool could not read the eMMC partition table"
    rx_sys_start=
    rx_sys_size=
    rx_sys_num=
    rx_src_bytes=$(pf_src_bytes "$rx_src") || pf_die E-08.01 "stock system partition not found or not ext4" "cannot size the eMMC"
    while IFS= read -r rx_line; do
        [ -n "$rx_line" ] || continue
        rx_num=${rx_line%% *}
        rx_num=${rx_num#p}
        rx_rest=${rx_line#* }
        rx_start=${rx_rest%% *}
        rx_rest=${rx_rest#* }
        rx_size=${rx_rest%% *}
        rx_rest=${rx_rest#* }
        rx_typ=${rx_rest%% *}
        case "$rx_typ" in
            05|0f|85) continue ;;
        esac
        [ "$rx_size" = 0 ] && continue
        rx_part_bytes=$(pf_awk_mul "$rx_size" 512)
        pf_awk_cmp "$rx_part_bytes" le "$PF_LOGICAL_MAX" || continue
        rx_off=$(pf_awk_mul "$rx_start" 512)
        rx_remain=$(pf_awk_sub "$rx_src_bytes" "$rx_off")
        pf_awk_cmp "$rx_remain" gt 0 || continue
        rx_copy=$(pf_awk_min 4096 "$rx_part_bytes")
        rx_copy=$(pf_awk_min "$rx_copy" "$rx_remain")
        rx_copy=$(pf_align_down "$rx_copy" 512)
        pf_awk_cmp "$rx_copy" ge 2048 || continue
        rx_probe=$PF_WORK/ext4-probe-$rx_num.img
        pf_dd_ro_range "$rx_src" "$rx_probe" "$rx_off" "$rx_copy"
        if pf_awk_cmp "$rx_part_bytes" gt "$rx_copy"; then
            truncate -s "$rx_part_bytes" "$rx_probe"
        fi
        rx_label=$(pf_fwtool ext4 "$rx_probe" 0 "$rx_size" 2>/dev/null) || rx_label=
        if [ "$rx_label" = system ]; then
            rx_sys_start=$rx_start
            rx_sys_size=$rx_size
            rx_sys_num=$rx_num
        fi
    done < "$PF_WORK/mbr.txt"
    if [ -z "$rx_sys_num" ]; then
        pf_die E-08.01 "stock system partition not found or not ext4" "no ext4 volume named system"
    fi
    if [ -b "$rx_src" ]; then
        pf_real_copy_modules_mounted "$rx_src" "$rx_sys_num" "$rx_out"
    else
        rx_part_bytes=$(pf_awk_mul "$rx_sys_size" 512)
        pf_awk_cmp "$rx_part_bytes" le "$PF_DD_RO_MAX" || pf_die E-08.01 "stock system partition not found or not ext4" "system partition exceeds the regular-file copy cap"
        rx_off=$(pf_awk_mul "$rx_sys_start" 512)
        pf_dd_ro_range "$rx_src" "$PF_WORK/system.img" "$rx_off" "$rx_part_bytes"
        pf_real_copy_modules_from_ext4 "$PF_WORK/system.img" 0 "$rx_sys_size" "$rx_out"
    fi
    rx_script=$PF_WORK/script.bin
    rm -f "$rx_script"
    while IFS= read -r rx_line; do
        [ -n "$rx_line" ] || continue
        [ -f "$rx_script" ] && break
        rx_num=${rx_line%% *}
        rx_num=${rx_num#p}
        rx_rest=${rx_line#* }
        rx_start=${rx_rest%% *}
        rx_rest=${rx_rest#* }
        rx_size=${rx_rest%% *}
        rx_rest=${rx_rest#* }
        rx_typ=${rx_rest%% *}
        case "$rx_typ" in
            05|0f|85) continue ;;
        esac
        [ "$rx_size" = 0 ] && continue
        rx_part_bytes=$(pf_awk_mul "$rx_size" 512)
        rx_off=$(pf_awk_mul "$rx_start" 512)
        rx_remain=$(pf_awk_sub "$rx_src_bytes" "$rx_off")
        rx_copy=$(pf_awk_min "$rx_part_bytes" "$PF_DD_RO_MAX")
        rx_copy=$(pf_awk_min "$rx_copy" "$rx_remain")
        rx_copy=$(pf_align_down "$rx_copy" 512)
        pf_awk_cmp "$rx_copy" ge 512 || continue
        rx_secs=$(awk -v c="$rx_copy" 'BEGIN { printf "%.0f\n", int((c + 0) / 512) }')
        rx_part=$PF_WORK/part-$rx_num.img
        pf_dd_ro_range "$rx_src" "$rx_part" "$rx_off" "$rx_copy"
        if pf_fwtool fat "$rx_part" script.bin 0 "$rx_secs" >"$PF_WORK/script.try" 2>/dev/null; then
            mv "$PF_WORK/script.try" "$rx_script"
            break
        fi
        rm -f "$PF_WORK/script.try"
    done < "$PF_WORK/mbr.txt"
    if [ ! -f "$rx_script" ]; then
        pf_real_bootpkg "$rx_src" "$rx_script" || true
    fi
    if [ ! -f "$rx_script" ]; then
        pf_die E-11.01 "touch variant (ctp_name) not found" "script.bin was not in the boot volume or boot package"
    fi
    rx_variant=$(pf_fwtool scriptbin "$rx_script" ctp_para ctp_name) || rx_variant=
    if [ -z "$rx_variant" ]; then
        pf_die E-11.01 "touch variant (ctp_name) not found" "script.bin has no ctp_name"
    fi
    mkdir -p "$rx_out/silead"
    rm -f "$rx_out/silead/$rx_variant.fw" "$rx_out/silead/gsl_m86_hd.fw"
    if ! pf_fwtool gsl "$PF_WORK/gslX680new.ko" "$rx_variant" "$rx_out/silead/$rx_variant.fw"; then
        pf_die E-12.01 "touch firmware extraction failed" "fwtool gsl failed for $rx_variant"
    fi
    if [ "$rx_variant" != gsl_m86_hd ] && [ -f "$rx_out/silead/$rx_variant.fw" ]; then
        cp "$rx_out/silead/$rx_variant.fw" "$rx_out/silead/gsl_m86_hd.fw" 2>/dev/null || true
    fi
    for rx_f in "$rx_out"/* "$rx_out"/silead/*; do
        [ -f "$rx_f" ] || continue
        rx_base=${rx_f##*/}
        case "$rx_f" in
            *.fw)
                pf_extract_nonzero_file "$rx_f" E-12.01 \
                    "touch firmware extraction failed" "$rx_base is all zero bytes"
                ;;
            *)
                pf_extract_nonzero_file "$rx_f" E-09.01 \
                    "required Wi-Fi firmware missing" "$rx_base is all zero bytes"
                ;;
        esac
    done
}
# mutation-anchor: real-fwtool-reg-end

# Positive raw_bytes= from MANIFEST.txt, else PF_EMMC_BYTES. Else fail closed.
pf_extract_raw_bytes() {
    _erb=
    if [ -n "${PF_P3:-}" ] && [ -f "$PF_P3/MANIFEST.txt" ]; then
        _erb=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$PF_P3/MANIFEST.txt")
    fi
    # mutation-anchor: extract-raw-bytes
    if pf_manifest_bytes_ok "$_erb"; then
        printf '%s\n' "$_erb"
        return 0
    fi
    _erb=${PF_EMMC_BYTES:-}
    if pf_manifest_bytes_ok "$_erb"; then
        printf '%s\n' "$_erb"
        return 0
    fi
    return 1
    # mutation-anchor: extract-raw-bytes-end
}

# mutation-anchor: unknown-hash-continue
pf_extract() {
    PF_FN=pf_extract
    export PF_FN
    unset PF_EXTRACT_PREFIX_BYTES_USED
    _dest=${PF_FIRMWARE_DEST:?}
    mkdir -p "$_dest" "$PF_WORK"
    if pf_fault firmware kill; then
        mkdir -p "$_dest"
        printf x > "$_dest/partial.bin"
        exit 137
    fi
    # PF_EXTRACT_MODE=real keeps the read-only slice path for tests.
    # Production extracts from the SD p3 backup gzip, not live eMMC p7.
    # mutation-anchor: extract-from-backup
    if [ "${PF_EXTRACT_MODE:-}" = real ]; then
        pf_extract_real_mount "$_dest"
    else
        if [ -n "${PF_EXTRACT_IMG:-}" ]; then
            _src=$PF_EXTRACT_IMG
        else
            _src=${PF_P3:?}/emmc-user.img.gz
        fi
        if [ ! -f "$_src" ]; then
            pf_die E-08.01 "stock system partition not found or not ext4" \
                "the SD backup image is missing"
        fi
        case "$_src" in
            *.gz)
                _work_img=$PF_WORK/emmc-user.img
                if ! pf_is_test; then
                    _work_img=$PF_P3/emmc-user.img
                fi
                # mutation-anchor: extract-work-img
                PF_EXTRACT_WORK_IMG=$_work_img
                export PF_EXTRACT_WORK_IMG
                rm -f "$_work_img"
                # Decompress only the prefix. A sparse hole out to raw_bytes
                # keeps fwtool's length checks. Nothing larger than the
                # prefix is written. Stock system p7 ends at byte 1195376640;
                # the default cap is 1280 MiB.
                _raw=$(pf_extract_raw_bytes) || pf_die E-08.01 \
                    "stock system partition not found or not ext4" \
                    "raw image size is missing or invalid"
                _cap=${PF_EXTRACT_PREFIX_BYTES:-1342177280}
                if ! pf_manifest_bytes_ok "$_cap"; then
                    pf_die E-08.01 "stock system partition not found or not ext4" \
                        "extract prefix is missing or invalid"
                fi
                _n=$(pf_awk_min "$_raw" "$_cap")
                PF_EXTRACT_PREFIX_BYTES_USED=$_n
                export PF_EXTRACT_PREFIX_BYTES_USED
                _need=$(pf_awk_add "$_n" 67108864)
                # mutation-anchor: extract-prefix-space
                pf_space_check "$_need"
                # mutation-anchor: extract-prefix-space-end
                # gzip is stopped with SIGPIPE once head has N bytes.
                # The pipeline status is head's. A short stream is E-08 below.
                # mutation-anchor: extract-prefix-limit
                gzip -dc "$_src" | head -c "$_n" > "$_work_img"
                # mutation-anchor: extract-prefix-limit-end
                _got=$(wc -c < "$_work_img" | tr -d ' ')
                # mutation-anchor: extract-prefix-size
                if [ "$_got" != "$_n" ]; then
                    pf_die E-08.01 "stock system partition not found or not ext4" \
                        "short read of the backup"
                fi
                # mutation-anchor: extract-prefix-size-end
                truncate -s "$_raw" "$_work_img"
                pf_extract_from_image "$_work_img" "$_dest"
                pf_extract_remove_work_img
                # mutation-anchor: extract-work-img-end
                ;;
            *)
                pf_extract_from_image "$_src" "$_dest"
                ;;
        esac
    fi
    # mutation-anchor: extract-from-backup-end
    PF_FW_WARN=0
    if ! pf_check_firmware "$_dest" "$PF_WORK/fw-check.out" >"$PF_WORK/fw-check.full"; then
        if grep -q 'missing required firmware' "$PF_WORK/fw-check.full" 2>/dev/null; then
            pf_die E-09.01 "required Wi-Fi firmware missing" "check-firmware.sh reported a missing Wi-Fi file"
        fi
    fi
    # Count once from the report file. check-firmware also prints the same
    # lines to stdout (fw-check.full); concatenating would triple the count.
    if [ -f "$PF_WORK/fw-check.out" ]; then
        PF_FW_WARN=$(grep -c 'unknown firmware hash' "$PF_WORK/fw-check.out" || true)
    fi
    PF_FW_WARN=${PF_FW_WARN:-0}
    if [ "$PF_FW_WARN" -gt 0 ]; then
        PF_FW_STATUS="$PF_FW_WARN warnings (unknown versions, continuing)"
        pf_log "WARNING unknown firmware hash; continuing"
    else
        PF_FW_STATUS=OK
    fi
    export PF_FW_STATUS PF_FW_WARN
    (cd "$_dest" && find . -type f -print | sed 's|^\./||' | LC_ALL=C sort | while IFS= read -r _f; do
        sha256sum "$_f"
    done) | pf_marker_write firmware.done
    pf_log "firmware.done $PF_FW_STATUS"
}
# mutation-anchor: unknown-hash-continue-end
