# shellcheck shell=sh
# Release MBR: label-id 0x50f10071, p1/p2/p4 present, p3 empty until first boot.

if [ -n "${PF_LIB:-}" ] && [ -f "$PF_LIB/mbr-layout.env" ]; then
    # shellcheck disable=SC1091
    . "$PF_LIB/mbr-layout.env"
elif [ -n "${PF_INSTALLER_ROOT:-}" ] && [ -f "$PF_INSTALLER_ROOT/lib/mbr-layout.env" ]; then
    # shellcheck disable=SC1091
    . "$PF_INSTALLER_ROOT/lib/mbr-layout.env"
fi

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

pf_write_p3_mbr() {
    _img=$PF_SD_DEV
    _secs=${PF_SD_SECTORS:?}
    if [ "$_secs" -le "$PF_P3_START" ]; then
        pf_die E-03 "SD card too small" "the card has no room for the backup partition" \
            "need more than 1121 MiB"
    fi
    _psz=$((_secs - PF_P3_START))
    # slot 2 at 446+32=478: boot=0, type=0x83, start LE, size LE
    printf '\000\000\000\000\203\000\000\000' > "$PF_WORK/p3ent"
    pf_le32_bytes "$PF_P3_START" >> "$PF_WORK/p3ent"
    pf_le32_bytes "$_psz" >> "$PF_WORK/p3ent"
    dd if="$PF_WORK/p3ent" of="$_img" bs=1 seek=478 conv=notrunc 2>/dev/null
    if command -v fsync >/dev/null 2>&1; then
        fsync "$_img" 2>/dev/null || true
    fi
}

# mutation-anchor: p124-unchanged
pf_hash_p124() {
    _img=$PF_SD_DEV
    printf '%s %s %s\n' \
        "$(pf_range_hash "$_img" "$PF_P1_START" "$PF_P1_SIZE")" \
        "$(pf_range_hash "$_img" "$PF_P2_START" "$PF_P2_SIZE")" \
        "$(pf_range_hash "$_img" "$PF_P4_START" "$PF_P4_SIZE")"
}
# mutation-anchor: p124-unchanged-end

pf_mkfs_p3() {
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
        return 0
    fi
    mke2fs -t ext4 -L PFBACKUP -F "$PF_SD_DEV"p3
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

pf_layout() {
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
            if ! pf_is_test && command -v blockdev >/dev/null 2>&1; then
                blockdev --rereadpt "$PF_SD_DEV" 2>/dev/null || true
            fi
            pf_mkfs_p3
            pf_mount_p3
            ;;
        *)
            # mutation-anchor: p3-resume-no-mkfs
            # Resume: p3 slot is already written. Never mkfs from a missing
            # mountpoint directory. Mount or die (E-07).
            pf_mount_p3
            # mutation-anchor: p3-resume-no-mkfs-end
            ;;
    esac
}
