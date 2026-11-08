# shellcheck shell=sh
# Release MBR: label-id 0x50f10071, p1/p2/p4 present, p3 empty until first boot.
# Constants are loaded by pf_layout_require_config, not at source time.
# Sourcing this file must not touch unset variables before the report exists.

pf_le32_bytes() {
    _n=$1
    _b0=$((_n & 255))
    _b1=$(((_n >> 8) & 255))
    _b2=$(((_n >> 16) & 255))
    _b3=$(((_n >> 24) & 255))
    printf "\\$(printf '%03o' "$_b0")\\$(printf '%03o' "$_b1")\\$(printf '%03o' "$_b2")\\$(printf '%03o' "$_b3")"
}

pf_mbr_id() {
    dd if="$1" bs=1 skip=440 count=4 2>/dev/null | od -An -tx1 | tr -d ' \n'
}

pf_part_bytes() {
    _img=$1
    _slot=$2
    dd if="$_img" bs=1 skip=$((446 + _slot * 16)) count=16 2>/dev/null | od -An -tx1 | tr -d ' \n'
}

pf_range_hash() {
    dd if="$1" bs=512 skip="$2" count="$3" 2>/dev/null | sha256sum | awk '{ print $1 }'
}

pf_firstboot_dir() {
    if [ -n "${PF_P1:-}" ]; then
        printf '%s\n' "$PF_P1/firstboot"
    else
        printf '%s\n' /boot/firstboot
    fi
}

# Mountpoint for PFBACKUP. Production is /backup. Tests use PF_P3 when set,
# else PF_BACKUP_MP (never the host's /backup).
pf_p3_mountpoint() {
    if [ -n "${PF_P3:-}" ]; then
        printf '%s\n' "$PF_P3"
        return 0
    fi
    if [ -n "${PF_BACKUP_MP:-}" ]; then
        printf '%s\n' "$PF_BACKUP_MP"
        return 0
    fi
    printf '%s\n' /backup
}

# mutation-anchor: layout-preconditions
pf_layout_ok_release() {
    _img=$PF_SD_DEV
    _id=$(pf_mbr_id "$_img")
    _want=$PF_LABEL_ID_LE
    if [ "$_id" != "$_want" ]; then
        return 1
    fi
    _fb=$(pf_firstboot_dir)
    if [ ! -d "$_fb" ]; then
        return 2
    fi
    _p3=$(pf_part_bytes "$_img" 2)
    case "$_p3" in
        *00000000000000000000000000000000* | '') ;;
        *)
            _start=$(dd if="$_img" bs=1 skip=486 count=4 2>/dev/null | od -An -tu4 | awk '{ print $1 }')
            if [ "$_start" = "$PF_P3_START" ]; then
                return 0
            fi
            return 3
            ;;
    esac
    return 0
}
# mutation-anchor: layout-preconditions-end

# mutation-anchor: sd-sectors-derive
# Production sectors are PF_SD_BYTES / 512. PF_SD_SECTORS is a test fixture
# only and is never read here.
pf_sd_sectors() {
    _sb=${PF_SD_BYTES-}
    if ! pf_canon_positive "$_sb"; then
        pf_log "size: sd sectors unavailable"
        pf_die E-16 "device size unavailable" \
            "could not derive the SD size in sectors"
    fi
    _srem=$(awk -v b="$_sb" 'BEGIN { printf "%.0f\n", (b + 0) % 512 }')
    _ssec=$(awk -v b="$_sb" 'BEGIN { printf "%.0f\n", (b + 0) / 512 }')
    _sback=$(awk -v s="$_ssec" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }')
    if [ "$_srem" != 0 ] || [ "$_sback" != "$_sb" ] || ! pf_canon_positive "$_ssec"; then
        pf_log "size: sd sectors inconsistent"
        pf_die E-16 "device size unavailable" \
            "could not derive the SD size in sectors"
    fi
    _sname=${PF_SD_NAME-}
    if [ -n "$_sname" ]; then
        _ssf=
        if [ -f "$(pf_sys)/class/block/$_sname/size" ] \
            && [ ! -L "$(pf_sys)/class/block/$_sname/size" ]; then
            _ssf=$(pf_sys)/class/block/$_sname/size
        elif [ -f "$(pf_sys)/block/$_sname/size" ] \
            && [ ! -L "$(pf_sys)/block/$_sname/size" ]; then
            _ssf=$(pf_sys)/block/$_sname/size
        fi
        if [ -n "$_ssf" ]; then
            _ssys=
            IFS= read -r _ssys < "$_ssf" || _ssys=
            if pf_canon_positive "$_ssys" && [ "$_ssys" != "$_ssec" ]; then
                pf_log "size: sd sectors inconsistent"
                pf_die E-16 "device size unavailable" \
                    "could not derive the SD size in sectors"
            fi
        fi
    fi
    printf '%s\n' "$_ssec"
}
# mutation-anchor: sd-sectors-derive-end

pf_dev_root() {
    if [ -n "${PF_DEV_ROOT:-}" ]; then
        printf '%s\n' "$PF_DEV_ROOT"
        return 0
    fi
    printf '%s\n' /dev
}

pf_write_p3_mbr() {
    _img=$PF_SD_DEV
    _secs=$(pf_sd_sectors)
    if [ "$_secs" -le "$PF_P3_START" ]; then
        pf_die E-03 "SD card too small" "the card has no room for the backup partition" \
            "need more than 1121 MiB"
    fi
    _psz=$((_secs - PF_P3_START))
    # mutation-anchor: p3-write-crumb
    pf_log "write_p3 start"
    # mutation-anchor: p3-write-crumb-end
    # slot 2 at 446+32=478: boot=0, type=0x83, start LE, size LE
    printf '\000\000\000\000\203\000\000\000' > "$PF_WORK/p3ent"
    pf_le32_bytes "$PF_P3_START" >> "$PF_WORK/p3ent"
    pf_le32_bytes "$_psz" >> "$PF_WORK/p3ent"
    dd if="$PF_WORK/p3ent" of="$_img" bs=1 seek=478 conv=notrunc 2>/dev/null
    if command -v fsync >/dev/null 2>&1; then
        fsync "$_img" 2>/dev/null || true
    fi
    pf_log "write_p3 ok"
}

# mutation-anchor: p124-unchanged
pf_hash_p124() {
    _img=$PF_SD_DEV
    # mutation-anchor: hash-p124-crumb
    pf_log "hash_p124 start"
    if command -v pf_wdt_feed >/dev/null 2>&1; then
        pf_wdt_feed || true
    fi
    _h1=$(pf_range_hash "$_img" "$PF_P1_START" "$PF_P1_SIZE")
    pf_log "hash_p124 p1"
    if command -v pf_wdt_feed >/dev/null 2>&1; then
        pf_wdt_feed || true
    fi
    _h2=$(pf_range_hash "$_img" "$PF_P2_START" "$PF_P2_SIZE")
    pf_log "hash_p124 p2"
    if command -v pf_wdt_feed >/dev/null 2>&1; then
        pf_wdt_feed || true
    fi
    _h3=$(pf_range_hash "$_img" "$PF_P4_START" "$PF_P4_SIZE")
    pf_log "hash_p124 p4"
    # mutation-anchor: hash-p124-crumb-end
    printf '%s %s %s\n' "$_h1" "$_h2" "$_h3"
}
# mutation-anchor: p124-unchanged-end

pf_p3_hex2() {
    dd if="$1" bs=1 skip="$2" count=2 2>/dev/null | od -An -tx1 | tr -d ' \n'
}

# Ext superblock magic 0xEF53 lives at byte 1080 of the filesystem.
pf_p3_has_ext_magic() {
    _off=$(awk -v s="$PF_P3_START" 'BEGIN { printf "%.0f\n", (s + 0) * 512 + 1080 }')
    _mg=$(pf_p3_hex2 "$PF_SD_DEV" "$_off")
    case "$_mg" in
        53ef|53EF) return 0 ;;
    esac
    return 1
}

pf_p3_has_gzip_magic() {
    _off=$(awk -v s="$PF_P3_START" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }')
    _mg=$(pf_p3_hex2 "$PF_SD_DEV" "$_off")
    case "$_mg" in
        1f8b|1F8B) return 0 ;;
    esac
    return 1
}

# Conservative: any backup marker or leftover file means do not mkfs.
pf_p3_has_backup_evidence() {
    _fb=$(pf_firstboot_dir)
    if [ -f "$_fb/backup.done" ] || [ -f "$_fb/verify.fail" ]; then
        return 0
    fi
    if pf_p3_has_gzip_magic; then
        return 0
    fi
    _mp=$(pf_p3_mountpoint)
    if [ -d "$_mp" ]; then
        if [ -f "$_mp/MANIFEST.txt" ] || [ -f "$_mp/emmc-user.img.gz" ] \
            || [ -f "$_mp/emmc-user.img.gz.partial" ]; then
            return 0
        fi
    fi
    return 1
}

pf_p3_needs_mkfs() {
    if pf_p3_has_ext_magic; then
        return 1
    fi
    if pf_p3_has_backup_evidence; then
        return 1
    fi
    return 0
}

# mutation-anchor: addp3-call
# The helper independently validates SD identity. This passes the resolved
# path so a mismatch is refused. Never pass an eMMC node.
pf_add_p3_kernel() {
    _dev=$PF_SD_DEV
    _bin=${PF_ADDP3:-/usr/bin/pf1007-addp3}
    pf_log "p3-node add start"
    case "$_dev" in
        *mmcblk*p* | *mmcblk*boot*)
            pf_log "p3-node add refuse-part"
            return 1
            ;;
    esac
    if [ ! -x "$_bin" ]; then
        pf_log "p3-node add missing-helper"
        return 1
    fi
    if ! "$_bin" "$_dev"; then
        pf_log "p3-node add refuse"
        return 1
    fi
    pf_log "p3-node add ok"
    return 0
}
# mutation-anchor: addp3-call-end

# mutation-anchor: p3-node-wait
pf_wait_p3_node() {
    _node=$1
    _limit=${PF_P3_NODE_WAIT_S:-10}
    case "$_limit" in
        ''|*[!0-9]*) _limit=10 ;;
    esac
    pf_log "p3-node wait start"
    _i=0
    _pf_up0=0
    if command -v pf_mono_up >/dev/null 2>&1; then
        _pf_up0=$(pf_mono_up)
    fi
    while [ ! -e "$_node" ] && [ "$_i" -lt "$_limit" ]; do
        if command -v pf_sleep >/dev/null 2>&1; then
            pf_sleep 1 || true
        else
            sleep 1
            if command -v pf_wdt_feed >/dev/null 2>&1; then
                pf_wdt_feed || true
            fi
        fi
        _i=$((_i + 1))
        pf_log "p3-node wait i=$_i"
    done
    if [ -e "$_node" ]; then
        _el=0
        if command -v pf_elapsed_s >/dev/null 2>&1 && command -v pf_mono_up >/dev/null 2>&1; then
            _el=$(pf_elapsed_s "$_pf_up0" "$(pf_mono_up)")
        fi
        pf_log "p3-node wait ok elapsed=$_el"
        return 0
    fi
    pf_log "p3-node wait missing"
    return 1
}
# mutation-anchor: p3-node-wait-end

# mutation-anchor: p3-node-mknod
# mknod only <sd>p3 after the disk is type SD on 1c0f000.mmc.
pf_mknod_p3_from_sysfs() {
    _disk=$1
    _root=$(pf_dev_root)
    _node=$_root/${_disk}p3
    case "$_disk" in
        mmcblk[0-9] | mmcblk[0-9][0-9]) ;;
        *)
            pf_log "p3-node mknod refuse-name"
            return 1
            ;;
    esac
    _link=$(pf_sysfs_target "$(pf_sys)/block/$_disk/device")
    case "$_link" in
        *1c0f000.mmc*) ;;
        *)
            pf_log "p3-node mknod refuse-ctl"
            return 1
            ;;
    esac
    case "$_link" in
        *1c11000.mmc* | *1c10000.mmc*)
            pf_log "p3-node mknod refuse-emmc"
            return 1
            ;;
    esac
    _typ=$(cat "$(pf_sys)/block/$_disk/device/type" 2>/dev/null || true)
    if [ "$_typ" != SD ]; then
        pf_log "p3-node mknod refuse-type"
        return 1
    fi
    _devf=$(pf_sys)/class/block/${_disk}p3/dev
    if [ ! -f "$_devf" ] || [ -L "$_devf" ]; then
        _devf=$(pf_sys)/block/${_disk}p3/dev
    fi
    if [ ! -f "$_devf" ] || [ -L "$_devf" ]; then
        pf_log "p3-node mknod missing-sysfs"
        return 1
    fi
    _mm=$(tr -d ' \n' < "$_devf")
    _maj=${_mm%%:*}
    _min=${_mm#*:}
    if ! pf_canon_positive "$_maj" || ! pf_canon_positive "$_min"; then
        pf_log "p3-node mknod refuse-dev"
        return 1
    fi
    if [ -e "$_node" ]; then
        return 0
    fi
    if ! mknod "$_node" b "$_maj" "$_min"; then
        pf_log "p3-node mknod fail"
        return 1
    fi
    pf_log "p3-node mknod ok"
    return 0
}
# mutation-anchor: p3-node-mknod-end

# mutation-anchor: p3-node-e17
pf_ensure_p3_node() {
    _disk=$PF_SD_NAME
    _root=$(pf_dev_root)
    _node=$_root/${_disk}p3
    case "$_disk" in
        mmcblk[0-9] | mmcblk[0-9][0-9]) ;;
        *)
            pf_log "p3-node refuse-name"
            return 1
            ;;
    esac
    if ! pf_add_p3_kernel; then
        return 1
    fi
    if pf_wait_p3_node "$_node"; then
        return 0
    fi
    pf_log "p3-node mdev"
    if command -v mdev >/dev/null 2>&1; then
        mdev -s >/dev/null 2>&1 || true
    fi
    if [ -e "$_node" ]; then
        pf_log "p3-node wait ok"
        return 0
    fi
    pf_mknod_p3_from_sysfs "$_disk" || true
    if [ -e "$_node" ]; then
        return 0
    fi
    return 1
}
# mutation-anchor: p3-node-e17-end

pf_die_e17() {
    pf_die E-17 "backup partition node missing" \
        "the kernel did not create the backup partition device"
}

pf_mkfs_p3() {
    # mutation-anchor: mkfs-crumb
    pf_log "mkfs start"
    # mutation-anchor: mkfs-crumb-end
    if [ -n "${PF_MKFS_LOG:-}" ]; then
        printf 'mkfs\n' >> "$PF_MKFS_LOG"
    fi
    if pf_fault mkfs fail; then
        false
    fi
    if pf_is_test; then
        mkdir -p "$(pf_p3_mountpoint)"
        if command -v mke2fs >/dev/null 2>&1 && [ -n "${PF_P3_IMG:-}" ]; then
            dd if=/dev/zero of="$PF_P3_IMG" bs=1024 count=1024 2>/dev/null
            mke2fs -q -F -t ext4 -L PFBACKUP "$PF_P3_IMG" >/dev/null 2>&1 || true
        fi
        pf_log "mkfs ok"
        return 0
    fi
    mke2fs -t ext4 -L PFBACKUP -F "$(pf_dev_root)/${PF_SD_NAME}p3"
    pf_log "mkfs ok"
}

# Bind PF_P3 to the backup mountpoint. Never mkfs here.
# On hardware, mount failure is E-07 (the backup partition is not usable;
# the installer does not reformat an existing p3).
pf_mount_p3() {
    _mp=$(pf_p3_mountpoint)
    if pf_fault p3mount fail; then
        false
    fi
    mkdir -p "$_mp"
    if pf_is_test; then
        PF_P3=$_mp
        export PF_P3
        return 0
    fi
    if ! mount -o rw "${PF_SD_DEV}p3" "$_mp"; then
        pf_die E-07 "SD write error or card full" \
            "the backup partition could not be mounted"
    fi
    PF_P3=$_mp
    export PF_P3
}

# Path of the packaged layout file. The file is the only source of the
# constants: callers unset them before reading it.
pf_layout_env_path() {
    if [ -n "${PF_LIB:-}" ]; then
        printf '%s\n' "$PF_LIB/mbr-layout.env"
        return 0
    fi
    if [ -n "${PF_INSTALLER_ROOT:-}" ] && [ -d "$PF_INSTALLER_ROOT/lib" ]; then
        printf '%s\n' "$PF_INSTALLER_ROOT/lib/mbr-layout.env"
        return 0
    fi
    if [ -n "${PF_INSTALLER_ROOT:-}" ]; then
        printf '%s\n' "$PF_INSTALLER_ROOT/installer/lib/mbr-layout.env"
        return 0
    fi
    printf '%s\n' /usr/lib/pf1007/installer/lib/mbr-layout.env
}

pf_layout_note() {
    pf_log "layout config: $1"
    pf_die E-15 "installer layout config error" "$1"
}

# Decimal sector count used by the MBR writer. Reject 0, leading zeros
# (the shell would treat them as octal), and values above 2147483647.
pf_layout_sector_ok() {
    _v=$1
    case "$_v" in
        ''|*[!0-9]*|0|0*) return 1 ;;
    esac
    case "$_v" in
        ???????????*) return 1 ;;
    esac
    awk -v n="$_v" 'BEGIN { exit !((n + 0) <= 2147483647) }'
}

# $1 name, $2 "${name+x}", $3 "${name-}", $4 hex|sector.
# The expansions are done by the caller so this stays safe under set -u.
pf_layout_need() {
    _name=$1
    _isset=$2
    _val=$3
    _kind=$4
    if [ "$_isset" != x ]; then
        pf_layout_note "$_name is unset"
    fi
    if [ -z "$_val" ]; then
        pf_layout_note "$_name is empty"
    fi
    case "$_kind" in
        hex)
            case "$_val" in
                [0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f][0-9a-f]) ;;
                *) pf_layout_note "$_name is not an 8-digit hex id" ;;
            esac
            ;;
        sector)
            if ! pf_layout_sector_ok "$_val"; then
                pf_layout_note "$_name is not a decimal sector count"
            fi
            ;;
        *)
            pf_layout_note "$_name is not a decimal sector count"
            ;;
    esac
}

# mutation-anchor: layout-config
# Fail closed before any partition byte is written. Inherited environment
# values are dropped so a missing file cannot look configured.
pf_layout_require_config() {
    unset PF_LABEL_ID_LE \
        PF_P1_START PF_P1_SIZE \
        PF_P2_START PF_P2_SIZE \
        PF_P4_START PF_P4_SIZE \
        PF_P3_START
    _env=$(pf_layout_env_path)
    if [ ! -f "$_env" ] || [ ! -r "$_env" ]; then
        pf_layout_note "mbr-layout.env is missing or unreadable"
    fi
    # A syntax error in `.` aborts the shell even inside `if`, before pf_die.
    # Probe in a subshell so a bad file still becomes E-15.
    # shellcheck disable=SC1090
    if ! ( . "$_env" ) >/dev/null 2>&1; then
        pf_layout_note "mbr-layout.env could not be read"
    fi
    # shellcheck disable=SC1090
    . "$_env"
    pf_layout_need PF_LABEL_ID_LE "${PF_LABEL_ID_LE+x}" "${PF_LABEL_ID_LE-}" hex
    pf_layout_need PF_P1_START "${PF_P1_START+x}" "${PF_P1_START-}" sector
    pf_layout_need PF_P1_SIZE "${PF_P1_SIZE+x}" "${PF_P1_SIZE-}" sector
    pf_layout_need PF_P2_START "${PF_P2_START+x}" "${PF_P2_START-}" sector
    pf_layout_need PF_P2_SIZE "${PF_P2_SIZE+x}" "${PF_P2_SIZE-}" sector
    pf_layout_need PF_P4_START "${PF_P4_START+x}" "${PF_P4_START-}" sector
    pf_layout_need PF_P4_SIZE "${PF_P4_SIZE+x}" "${PF_P4_SIZE-}" sector
    pf_layout_need PF_P3_START "${PF_P3_START+x}" "${PF_P3_START-}" sector
}
# mutation-anchor: layout-config-end

pf_layout() {
    # Report-first identify has already run. This is before p3 is written.
    pf_layout_require_config
    _fb=$(pf_firstboot_dir)
    _st=0
    pf_layout_ok_release || _st=$?
    if [ "$_st" = 1 ]; then
        pf_die E-04 "card is not a fresh release card (layout differs)" \
            "the partition table label-id is not the release value"
    fi
    if [ "$_st" = 2 ]; then
        pf_die E-04 "card is not a fresh release card (layout differs)" \
            "p1/firstboot/ is missing"
    fi
    if [ "$_st" = 3 ]; then
        pf_die E-04 "card is not a fresh release card (layout differs)" \
            "an unexpected extra partition is present"
    fi
    _p3=$(pf_part_bytes "$PF_SD_DEV" 2)
    case "$_p3" in
        *00000000000000000000000000000000* | '')
            _before=$(pf_hash_p124)
            pf_write_p3_mbr
            if pf_fault p3 kill; then
                pf_log "PF_FAULT p3:kill"
                exit 137
            fi
            _after=$(pf_hash_p124)
            if [ "$_before" != "$_after" ]; then
                pf_die E-04 "card is not a fresh release card (layout differs)" \
                    "writing p3 changed p1, p2, or p4"
            fi
            if ! pf_is_test; then
                if ! pf_ensure_p3_node; then
                    pf_die_e17
                fi
            fi
            pf_mkfs_p3
            pf_mount_p3
            ;;
        *)
            # mutation-anchor: p3-resume-no-mkfs
            # Resume: p3 slot is already written. Never mkfs from a missing
            # mountpoint directory. Empty slot (no ext magic, no backup
            # markers) is formatted, then mounted.
            # mutation-anchor: p3-resume-empty-mkfs
            if pf_p3_needs_mkfs; then
                pf_log "p3-resume mkfs"
                if ! pf_is_test; then
                    _p3n=$(pf_dev_root)/${PF_SD_NAME}p3
                    if [ ! -e "$_p3n" ]; then
                        if ! pf_ensure_p3_node; then
                            pf_die_e17
                        fi
                    fi
                fi
                pf_mkfs_p3
            fi
            # mutation-anchor: p3-resume-empty-mkfs-end
            pf_mount_p3
            # mutation-anchor: p3-resume-no-mkfs-end
            ;;
    esac
}
