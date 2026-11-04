# shellcheck shell=sh
# Extract Wi-Fi and touch firmware. Unknown hashes warn and continue.

pf_fwtool() {
    "${PF_FWTOOL:-/usr/bin/fwtool}" "$@"
}

pf_check_firmware() {
    "${PF_CHECK_FIRMWARE:-/usr/lib/pf1007/check-firmware.sh}" "$@"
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

pf_extract_from_image() {
    _img=$1
    _out=$2
    _mbr=$PF_WORK/mbr.txt
    pf_fwtool mbr "$_img" > "$_mbr" || {
        pf_die E-08 "stock system partition not found or not ext4" \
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
        pf_die E-08 "stock system partition not found or not ext4" \
            "no ext4 volume named system"
    fi
    if [ ! -f "$_script" ]; then
        pf_fwtool bootpkg "$_img" > "$_script" 2>/dev/null || true
    fi
    if [ ! -f "$_script" ]; then
        pf_die E-11 "touch variant (ctp_name) not found" "script.bin was not in the boot volume or boot package"
    fi
    mkdir -p "$_out"
    _sys_off=$(awk -v s="$_sys_start" 'BEGIN { printf "%.0f\n", s * 512 }')
    _sys_dev=$_img?offset=$_sys_off
    pf_wifi_names > "$PF_WORK/wifi.txt"
    while IFS= read -r _name; do
        [ -n "$_name" ] || continue
        if ! pf_fwtool ext4map "$_img" "$_sys_start" "$_sys_size" \
            "/vendor/modules/$_name" >/dev/null 2>"$PF_WORK/map.err"; then
            pf_die E-09 "required Wi-Fi firmware missing" "$_name is not in the stock system volume"
        fi
        _dump=$PF_WORK/wifi-$_name
        rm -f "$_dump"
        _q=$(pf_debugfs_quote "$_dump")
        if ! debugfs -c -R "dump /vendor/modules/$_name $_q" "$_sys_dev" \
            >/dev/null 2>"$PF_WORK/debugfs.err"; then
            pf_die E-09 "required Wi-Fi firmware missing" "could not copy $_name"
        fi
        mv -f "$_dump" "$_out/$_name"
    done < "$PF_WORK/wifi.txt"
    if ! pf_fwtool ext4map "$_img" "$_sys_start" "$_sys_size" \
        "/vendor/modules/gslX680new.ko" >/dev/null 2>"$PF_WORK/map.err"; then
        pf_die E-12 "touch firmware extraction failed" "gslX680new.ko is missing"
    fi
    _ko=$PF_WORK/gslX680new.ko
    _q=$(pf_debugfs_quote "$_ko")
    if ! debugfs -c -R "dump /vendor/modules/gslX680new.ko $_q" "$_sys_dev" \
        >/dev/null 2>"$PF_WORK/debugfs.err"; then
        pf_die E-12 "touch firmware extraction failed" "could not copy gslX680new.ko"
    fi
    _variant=$(pf_fwtool scriptbin "$_script" ctp_para ctp_name) || _variant=
    if [ -z "$_variant" ]; then
        pf_die E-11 "touch variant (ctp_name) not found" "script.bin has no ctp_name"
    fi
    mkdir -p "$_out/silead"
    rm -f "$_out/silead/$_variant.fw" "$_out/silead/gsl_m86_hd.fw"
    if ! pf_fwtool gsl "$_ko" "$_variant" "$_out/silead/$_variant.fw"; then
        pf_die E-12 "touch firmware extraction failed" "fwtool gsl failed for $_variant"
    fi
    # The shipping touch blob name.
    if [ "$_variant" != gsl_m86_hd ] && [ -f "$_out/silead/$_variant.fw" ]; then
        cp "$_out/silead/$_variant.fw" "$_out/silead/gsl_m86_hd.fw" 2>/dev/null || true
    fi
}

pf_extract_real_mount() {
    _out=$1
    _img=$PF_EMMC_DEV
    _mbr=$PF_WORK/mbr.txt
    pf_fwtool mbr "$_img" > "$_mbr" || pf_die E-08 "stock system partition not found or not ext4" "mbr"
    _sys_start=
    _sys_size=
    _sys_num=
    while IFS= read -r _line; do
        set -- $_line
        _num=${1#p}
        _start=$2
        _size=$3
        _label=$(pf_fwtool ext4 "$_img" "$_start" "$3" 2>/dev/null) || _label=
        if [ "$_label" = system ]; then
            _sys_start=$_start
            _sys_size=$3
            _sys_num=$_num
        fi
    done < "$_mbr"
    if [ -z "$_sys_num" ]; then
        pf_die E-08 "stock system partition not found or not ext4" "no system volume"
    fi
    mkdir -p "$PF_WORK/mnt-sys" "$PF_WORK/mnt-boot" "$_out"
    if ! mount -o ro,noload "${PF_EMMC_DEV}p${_sys_num}" "$PF_WORK/mnt-sys"; then
        pf_die E-08 "stock system partition not found or not ext4" "mount of the system volume failed"
    fi
    pf_wifi_names > "$PF_WORK/wifi.txt"
    while IFS= read -r _name; do
        if [ ! -f "$PF_WORK/mnt-sys/vendor/modules/$_name" ]; then
            umount "$PF_WORK/mnt-sys" 2>/dev/null || true
            pf_die E-09 "required Wi-Fi firmware missing" "$_name"
        fi
        cp "$PF_WORK/mnt-sys/vendor/modules/$_name" "$_out/$_name"
    done < "$PF_WORK/wifi.txt"
    if [ ! -f "$PF_WORK/mnt-sys/vendor/modules/gslX680new.ko" ]; then
        umount "$PF_WORK/mnt-sys" 2>/dev/null || true
        pf_die E-12 "touch firmware extraction failed" "gslX680new.ko"
    fi
    cp "$PF_WORK/mnt-sys/vendor/modules/gslX680new.ko" "$PF_WORK/gslX680new.ko"
    umount "$PF_WORK/mnt-sys" 2>/dev/null || true
    _script=$PF_WORK/script.bin
    rm -f "$_script"
    # Try FAT boot partition (p2 on stock).
    while IFS= read -r _line; do
        set -- $_line
        _num=${1#p}
        if pf_fwtool fat "$_img" script.bin "$2" "$3" >"$PF_WORK/script.try" 2>/dev/null; then
            mv "$PF_WORK/script.try" "$_script"
            break
        fi
        rm -f "$PF_WORK/script.try"
    done < "$_mbr"
    if [ ! -f "$_script" ]; then
        pf_fwtool bootpkg "$_img" > "$_script" 2>/dev/null || true
    fi
    if [ ! -f "$_script" ]; then
        pf_die E-11 "touch variant (ctp_name) not found" "script.bin"
    fi
    _variant=$(pf_fwtool scriptbin "$_script" ctp_para ctp_name) || _variant=
    if [ -z "$_variant" ]; then
        pf_die E-11 "touch variant (ctp_name) not found" "ctp_name"
    fi
    mkdir -p "$_out/silead"
    if ! pf_fwtool gsl "$PF_WORK/gslX680new.ko" "$_variant" "$_out/silead/$_variant.fw"; then
        pf_die E-12 "touch firmware extraction failed" "gsl"
    fi
    if [ "$_variant" != gsl_m86_hd ]; then
        cp "$_out/silead/$_variant.fw" "$_out/silead/gsl_m86_hd.fw" 2>/dev/null || true
    fi
}

# mutation-anchor: unknown-hash-continue
pf_extract() {
    _dest=${PF_FIRMWARE_DEST:?}
    mkdir -p "$_dest" "$PF_WORK"
    if pf_fault firmware kill; then
        mkdir -p "$_dest"
        printf x > "$_dest/partial.bin"
        exit 137
    fi
    if pf_is_test; then
        _src=${PF_EXTRACT_IMG:-$PF_P3/emmc-user.img.gz}
        if [ -f "$_src" ]; then
            case "$_src" in
                *.gz)
                    gzip -dc "$_src" > "$PF_WORK/emmc-user.img"
                    pf_extract_from_image "$PF_WORK/emmc-user.img" "$_dest"
                    ;;
                *)
                    pf_extract_from_image "$_src" "$_dest"
                    ;;
            esac
        else
            pf_extract_from_image "$PF_EMMC_DEV" "$_dest"
        fi
    else
        pf_extract_real_mount "$_dest"
    fi
    PF_FW_WARN=0
    if ! pf_check_firmware "$_dest" "$PF_WORK/fw-check.out" >"$PF_WORK/fw-check.full"; then
        cat "$PF_WORK/fw-check.full" >> "$PF_WORK/fw-check.out" 2>/dev/null || true
        if grep -q 'missing required firmware' "$PF_WORK/fw-check.full" \
            "$PF_WORK/fw-check.out" 2>/dev/null; then
            pf_die E-09 "required Wi-Fi firmware missing" "check-firmware.sh reported a missing Wi-Fi file"
        fi
    fi
    cat "$PF_WORK/fw-check.full" >> "$PF_WORK/fw-check.out" 2>/dev/null || true
    PF_FW_WARN=$(grep -c 'unknown firmware hash' "$PF_WORK/fw-check.out" "$PF_WORK/fw-check.full" 2>/dev/null | awk -F: '{s+=$NF} END{print s+0}')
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
