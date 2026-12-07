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
        pf_die E-16.01 "device size unavailable" \
            "could not derive the SD size in sectors"
    fi
    _srem=$(awk -v b="$_sb" 'BEGIN { printf "%.0f\n", (b + 0) % 512 }')
    _ssec=$(awk -v b="$_sb" 'BEGIN { printf "%.0f\n", (b + 0) / 512 }')
    _sback=$(awk -v s="$_ssec" 'BEGIN { printf "%.0f\n", (s + 0) * 512 }')
    if [ "$_srem" != 0 ] || [ "$_sback" != "$_sb" ] || ! pf_canon_positive "$_ssec"; then
        pf_log "size: sd sectors inconsistent"
        pf_die E-16.01 "device size unavailable" \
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
                pf_die E-16.01 "device size unavailable" \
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
    _psz=$1
    if ! pf_layout_sector_ok "$_psz"; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "the backup partition does not fit on the card"
    fi
    # mutation-anchor: p3-write-crumb
    pf_log "write_p3 start"
    # mutation-anchor: p3-write-crumb-end
    # slot 2 at 446+32=478: boot=0, type=0x83, start LE, size LE. 16 bytes only.
    printf '\000\000\000\000\203\000\000\000' > "$PF_WORK/p3ent"
    pf_le32_bytes "$PF_P3_START" >> "$PF_WORK/p3ent"
    pf_le32_bytes "$_psz" >> "$PF_WORK/p3ent"
    _nent=$(wc -c < "$PF_WORK/p3ent" | awk '{ print $1 }')
    if [ "$_nent" != 16 ]; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "the backup partition entry is not the release layout"
    fi
    dd if="$PF_WORK/p3ent" of="$_img" bs=1 seek=478 conv=notrunc 2>/dev/null
    if command -v fsync >/dev/null 2>&1; then
        fsync "$_img" 2>/dev/null || true
    fi
    pf_log "write_p3 ok"
}

# Mounted p1/p2/p4 bytes change under a live filesystem. Compare the MBR
# fields the 16-byte p3 write must leave untouched. Never hash those partitions.
pf_mbr_read_hex() {
    _img=$1
    _off=$2
    _len=$3
    _hex=$(dd if="$_img" bs=1 skip="$_off" count="$_len" 2>/dev/null | LC_ALL=C od -An -tx1 | tr -d ' \t\n' | tr 'A-F' 'a-f')
    _want=$((_len * 2))
    if [ "${#_hex}" -ne "$_want" ]; then
        return 1
    fi
    case "$_hex" in
        *[!0-9a-f]*) return 1 ;;
    esac
    printf '%s\n' "$_hex"
}

# mutation-anchor: p124-unchanged
pf_mbr_fixed_fields() {
    _id=$(pf_mbr_read_hex "$PF_SD_DEV" 440 4) || return 1
    _p1=$(pf_mbr_read_hex "$PF_SD_DEV" 446 16) || return 1
    _p2=$(pf_mbr_read_hex "$PF_SD_DEV" 462 16) || return 1
    _p4=$(pf_mbr_read_hex "$PF_SD_DEV" 494 16) || return 1
    _sig=$(pf_mbr_read_hex "$PF_SD_DEV" 510 2) || return 1
    printf '%s\n' "$_id $_p1 $_p2 $_p4 $_sig"
}
# mutation-anchor: p124-unchanged-end

pf_mbr_u32() {
    _hex=$(pf_mbr_read_hex "$1" "$2" 4) || return 1
    awk -v h="$_hex" 'BEGIN {
        if (length(h) != 8) exit 1
        n = 0
        mult = 1
        for (i = 0; i < 4; i++) {
            pair = substr(h, i * 2 + 1, 2)
            hi = index("0123456789abcdef", substr(pair, 1, 1)) - 1
            lo = index("0123456789abcdef", substr(pair, 2, 1)) - 1
            if (hi < 0 || lo < 0) exit 1
            n += (hi * 16 + lo) * mult
            mult *= 256
        }
        printf "%.0f\n", n
    }'
}

pf_slot_lba() {
    _img=$1
    _base=$2
    _hs=$(pf_mbr_u32 "$_img" $((_base + 8))) || return 1
    _hz=$(pf_mbr_u32 "$_img" $((_base + 12))) || return 1
    printf '%s %s\n' "$_hs" "$_hz"
}

# 0 when [start, start+size) is a safe interval and misses p3. 1 otherwise.
# Size 0 claims nothing. Sums that leave the MBR field width are unsafe.
pf_p3_range_disjoint() {
    awk -v a="$1" -v asz="$2" -v b="$PF_P3_START" -v bsz="$3" 'BEGIN {
        if (a ~ /^0[0-9]/ || asz ~ /^0[0-9]/) exit 1
        if (a !~ /^[0-9]+$/ || asz !~ /^[0-9]+$/) exit 1
        if (b !~ /^[1-9][0-9]*$/ || bsz !~ /^[1-9][0-9]*$/) exit 1
        if (length(a) > 10 || length(asz) > 10 || length(b) > 10 || length(bsz) > 10) exit 1
        if ((asz + 0) == 0) exit 0
        if ((a + 0) > 4294967295 || (asz + 0) > 4294967295) exit 1
        if ((b + 0) > 2147483647 || (bsz + 0) > 2147483647) exit 1
        aend = (a + 0) + (asz + 0)
        bend = (b + 0) + (bsz + 0)
        if (aend > 4294967296 || bend > 4294967296) exit 1
        if (sprintf("%.0f", aend) + 0 != aend || sprintf("%.0f", bend) + 0 != bend) exit 1
        if ((a + 0) < bend && (b + 0) < aend) exit 1
        exit 0
    }'
}

pf_p3_ranges_clear() {
    _psz=$1
    pf_p3_range_disjoint "$PF_P1_START" "$PF_P1_SIZE" "$_psz" || return 1
    pf_p3_range_disjoint "$PF_P2_START" "$PF_P2_SIZE" "$_psz" || return 1
    pf_p3_range_disjoint "$PF_P4_START" "$PF_P4_SIZE" "$_psz" || return 1
    _img=$PF_SD_DEV
    for _base in 446 462 494; do
        _line=$(pf_slot_lba "$_img" "$_base") || return 1
        case "$_line" in
            *\ *) ;;
            *) return 1 ;;
        esac
        _a=${_line%% *}
        _z=${_line#* }
        pf_p3_range_disjoint "$_a" "$_z" "$_psz" || return 1
    done
    return 0
}

# Sector count for p3, from production bytes. Never reads PF_SD_SECTORS.
# Writes $PF_WORK/p3.size. E-03 when the card has no room. E-04 on overlap
# or on a range that is not a safe MBR count.
pf_p3_assert_geometry() {
    mkdir -p "$PF_WORK"
    pf_sd_sectors > "$PF_WORK/sd.secs"
    IFS= read -r _secs < "$PF_WORK/sd.secs" || _secs=
    _plan=$(awk -v s="$_secs" -v a="$PF_P3_START" 'BEGIN {
        if (s !~ /^[1-9][0-9]*$/ || a !~ /^[1-9][0-9]*$/) { print "bad"; exit }
        if (length(s) > 15 || length(a) > 15) { print "bad"; exit }
        if (sprintf("%.0f", s + 0) != s || sprintf("%.0f", a + 0) != a) { print "bad"; exit }
        if ((s + 0) > 2147483647 || (a + 0) > 2147483647) { print "bad"; exit }
        if ((s + 0) <= (a + 0)) { print "small"; exit }
        d = (s + 0) - (a + 0)
        dd = sprintf("%.0f", d)
        if ((d + 0) <= 0 || (d + 0) > 2147483647) { print "bad"; exit }
        if (sprintf("%.0f", (d + 0) + (a + 0)) != sprintf("%.0f", s + 0)) { print "bad"; exit }
        printf "ok %s\n", dd
    }') || _plan=bad
    case "$_plan" in
        small)
            pf_die E-03.01 "SD card too small" \
                "the card has no room for the backup partition" \
                "need more than 1121 MiB"
            ;;
        ok\ *)
            _psz=${_plan#ok }
            ;;
        *)
            pf_die E-04.01 "card is not a fresh release card (layout differs)" \
                "the backup partition does not fit on the card"
            ;;
    esac
    # mutation-anchor: p3-geometry
    if ! pf_p3_ranges_clear "$_psz"; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "the backup partition overlaps another partition"
    fi
    # mutation-anchor: p3-geometry-end
    printf '%s\n' "$_psz" > "$PF_WORK/p3.size"
}

pf_p3_prepare() {
    pf_p3_assert_geometry
    IFS= read -r _psz < "$PF_WORK/p3.size" || _psz=
    if ! pf_layout_sector_ok "$_psz"; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "the backup partition does not fit on the card"
    fi
}

# mutation-anchor: mbr-p3-exact
pf_p3_entry_exact() {
    _psz=$1
    _img=$PF_SD_DEV
    if ! pf_layout_sector_ok "$_psz"; then
        return 1
    fi
    printf '\000\000\000\000\203\000\000\000' > "$PF_WORK/p3exp"
    pf_le32_bytes "$PF_P3_START" >> "$PF_WORK/p3exp"
    pf_le32_bytes "$_psz" >> "$PF_WORK/p3exp"
    _nent=$(wc -c < "$PF_WORK/p3exp" | awk '{ print $1 }')
    if [ "$_nent" != 16 ]; then
        return 1
    fi
    _want=$(LC_ALL=C od -An -tx1 "$PF_WORK/p3exp" | tr -d ' \t\n' | tr 'A-F' 'a-f')
    _got=$(pf_mbr_read_hex "$_img" 478 16) || return 1
    [ -n "$_want" ] && [ "$_want" = "$_got" ]
}
# mutation-anchor: mbr-p3-exact-end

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
    pf_die E-17.01 "backup partition node missing" \
        "the kernel did not create the backup partition device"
}

# BusyBox 1.37 mke2fs is ext2-only and has no -t. It accepts -N and ignores
# it, so the inode table is set with -i. 8388608 bytes per inode, with
# -b 4096, is 16 inodes per group before the clamp: one 4 KiB block of
# 256-byte inodes, which is the busybox minimum. blocks_per_group stays
# 32768, so the count does not grow inside a group from 4 GiB through
# 64 GiB (4 GiB = 512 inodes, 28 GiB = 3584, 64 GiB = 8192). The default
# ratio on a volume >= 512 MiB is 16384 and is about 1.8e6 inodes on 28 GiB.
# This is the only flag list. Callers append the device path. Tests read
# this function.
pf_mke2fs_backup_argv() {
    # mutation-anchor: mkfs-argv
    printf '%s\n' -F -b 4096 -L PFBACKUP
    # mutation-anchor: mkfs-inodes
    printf '%s\n' -i 8388608
    # mutation-anchor: mkfs-inodes-end
    # mutation-anchor: mkfs-argv-end
}

# Ext superblock magic 0xEF53 is the little-endian bytes at offset 1080.
# mutation-anchor: mkfs-magic
pf_backup_magic_ok() {
    _mg=$(pf_p3_hex2 "$1" 1080)
    case "$_mg" in
        53ef|53EF) return 0 ;;
    esac
    return 1
}
# mutation-anchor: mkfs-magic-end

# Volume label is 16 bytes at superblock offset 120 (device offset 1144).
# mutation-anchor: mkfs-label
pf_backup_label_ok() {
    _hex=$(dd if="$1" bs=1 skip=1144 count=16 2>/dev/null | od -An -tx1 | tr -d ' \n\t' | tr 'A-F' 'a-f')
    [ "$_hex" = 50464241434b55500000000000000000 ]
}
# mutation-anchor: mkfs-label-end

pf_die_e18() {
    # mutation-anchor: mkfs-e18
    pf_die E-18.01 "backup partition format failed" \
        "the backup partition could not be formatted"
    # mutation-anchor: mkfs-e18-end
}

# Run the shared argv on $1. Log mke2fs's status. E-18 on a non-zero
# status or a superblock that is not ext magic plus PFBACKUP.
pf_mke2fs_backup_on() {
    _mk_dev=$1
    mkdir -p "$PF_WORK"
    pf_mke2fs_backup_argv > "$PF_WORK/mke2fs.argv"
    set --
    while IFS= read -r _mk_arg; do
        [ -n "$_mk_arg" ] || continue
        set -- "$@" "$_mk_arg"
    done < "$PF_WORK/mke2fs.argv"
    _mk_rc=0
    mke2fs "$@" "$_mk_dev" || _mk_rc=$?
    pf_log "mkfs rc=$_mk_rc"
    if [ "$_mk_rc" != 0 ]; then
        pf_die_e18
    fi
    if ! pf_backup_magic_ok "$_mk_dev" || ! pf_backup_label_ok "$_mk_dev"; then
        pf_log "mkfs verify fail"
        pf_die_e18
    fi
}

pf_mkfs_p3() {
    # mutation-anchor: mkfs-crumb
    pf_log "mkfs start"
    # mutation-anchor: mkfs-crumb-end
    if [ -n "${PF_MKFS_LOG:-}" ]; then
        printf 'mkfs\n' >> "$PF_MKFS_LOG"
    fi
    if pf_fault mkfs fail; then
        pf_log "mkfs rc=1"
        pf_die_e18
    fi
    if pf_is_test; then
        mkdir -p "$(pf_p3_mountpoint)"
        # The default fixture has no partition node. Do not open /dev.
        if [ -z "${PF_P3_IMG:-}" ]; then
            pf_log "mkfs ok"
            return 0
        fi
        if ! dd if=/dev/zero of="$PF_P3_IMG" bs=1024 count=1024 2>/dev/null; then
            pf_log "mkfs rc=1"
            pf_die_e18
        fi
        if ! command -v mke2fs >/dev/null 2>&1; then
            pf_log "mkfs rc=127"
            pf_die_e18
        fi
        pf_mke2fs_backup_on "$PF_P3_IMG"
        pf_log "mkfs ok"
        return 0
    fi
    pf_mke2fs_backup_on "$(pf_dev_root)/${PF_SD_NAME}p3"
    pf_log "mkfs ok"
}

# Bind PF_P3 to the backup mountpoint. Never mkfs here.
# Hardware mounts the ext2 backup with -t ext2. Mount failure is E-07.
# This function does not reformat an existing backup partition.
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
    # mutation-anchor: p3-mount-ext2
    if ! mount -t ext2 -o rw "${PF_SD_DEV}p3" "$_mp"; then
        pf_die E-07.03 "SD write error or card full" \
            "the backup partition could not be mounted"
    fi
    # mutation-anchor: p3-mount-ext2-end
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
    pf_die E-15.01 "installer layout config error" "$1"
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
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "the partition table label-id is not the release value"
    fi
    if [ "$_st" = 2 ]; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "p1/firstboot/ is missing"
    fi
    if [ "$_st" = 3 ]; then
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "an unexpected extra partition is present"
    fi
    _p3=$(pf_part_bytes "$PF_SD_DEV" 2)
    case "$_p3" in
        *00000000000000000000000000000000* | '')
            # mutation-anchor: mbr-guard-crumb
            pf_log "mbr-guard start"
            # mutation-anchor: mbr-guard-crumb-end
            pf_p3_prepare
            _before=$(pf_mbr_fixed_fields) || true
            if [ -z "$_before" ]; then
                pf_die E-04.01 "card is not a fresh release card (layout differs)" \
                    "could not read the partition table"
            fi
            pf_write_p3_mbr "$_psz"
            if pf_fault p3 kill; then
                pf_log "PF_FAULT p3:kill"
                exit 137
            fi
            _after=$(pf_mbr_fixed_fields) || true
            if [ -z "$_after" ] || [ "$_before" != "$_after" ]; then
                pf_die E-04.01 "card is not a fresh release card (layout differs)" \
                    "writing p3 changed p1, p2, or p4"
            fi
            if ! pf_p3_entry_exact "$_psz"; then
                pf_die E-04.01 "card is not a fresh release card (layout differs)" \
                    "the backup partition entry is not the release layout"
            fi
            pf_log "mbr-guard ok"
            if ! pf_is_test; then
                if ! pf_ensure_p3_node; then
                    pf_die_e17
                fi
            fi
            pf_mkfs_p3
            pf_mount_p3
            ;;
        *)
            # Exact entry before mkfs, node creation, or mount.
            pf_p3_prepare
            if ! pf_p3_entry_exact "$_psz"; then
                pf_die E-04.01 "card is not a fresh release card (layout differs)" \
                    "the backup partition entry is not the release layout"
            fi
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
