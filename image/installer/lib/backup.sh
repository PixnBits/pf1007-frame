# shellcheck shell=sh

pf_streamstat() {
    _ss=${PF_STREAMSTAT:-/usr/bin/streamstat}
    "$_ss" "$@"
}

pf_read_stat() {
    _sf=$1
    PF_STAT_BYTES=$(awk -F= '$1=="bytes"{print $2}' "$_sf")
    PF_STAT_NONZERO=$(awk -F= '$1=="nonzero"{print $2}' "$_sf")
    PF_STAT_SHA=$(awk -F= '$1=="sha256"{print $2}' "$_sf")
}

pf_backup_pass1() {
    PF_FN=pf_backup_pass1
    export PF_FN
    pf_progress pass1
    if pf_fault pass1 kill; then
        exit 137
    fi
    if pf_fault pass1 ioerr; then
        pf_die E-05.01 "eMMC read error" "a read of the eMMC failed during pass 1"
    fi
    pf_streamstat -s "$PF_WORK/pass1.stat" -o /dev/null < "$PF_EMMC_DEV"
    pf_read_stat "$PF_WORK/pass1.stat"
    PF_PASS1_SHA=$PF_STAT_SHA
    PF_NONZERO=$PF_STAT_NONZERO
    PF_EMMC_BYTES=$PF_STAT_BYTES
    export PF_PASS1_SHA PF_NONZERO PF_EMMC_BYTES
    pf_log "pass1 sha=$PF_PASS1_SHA nonzero=$PF_NONZERO bytes=$PF_EMMC_BYTES"
    _impl=$(awk -F= '$1=="impl"{print $2; exit}' "$PF_WORK/pass1.stat")
    if [ -n "${_impl}" ]; then
        pf_log "pass1 impl=${_impl}"
    fi
}

pf_gzip_one() {
    gzip -c "$1" > "$2"
}

# Regular file, or a block device that passes the identify whitelist.
# PF_BACKUP_SRC_BLOCK=1 is the test seam: treat an existing non-file path
# (fifo or other fake) as a readable backup source.
# PF_TEST_BLOCK_NODES lists paths the test treats as block devices. Those
# go through pf_refuse_node even in test mode, and [ -f ] is not consulted.
# mutation-anchor: boot-block-backup
pf_readable_backup_src() {
    _src=$1
    if pf_test_block_listed "$_src"; then
        # mutation-anchor: backup-src-block-gate
        pf_refuse_node "$_src"
        return $?
        # mutation-anchor: backup-src-block-gate-end
    fi
    if [ -f "$_src" ] && [ "${PF_BACKUP_SRC_BLOCK:-}" != 1 ]; then
        return 0
    fi
    if [ "${PF_BACKUP_SRC_BLOCK:-}" = 1 ] && [ -e "$_src" ]; then
        if pf_is_test; then
            return 0
        fi
    fi
    if [ -b "$_src" ]; then
        if pf_is_test; then
            return 1
        fi
        pf_refuse_node "$_src"
        return $?
    fi
    return 1
}
# mutation-anchor: boot-block-backup-end

pf_backup_pass2() {
    PF_FN=pf_backup_pass2
    export PF_FN
    pf_progress pass2
    mkdir -p "$PF_P3"
    _gz=$PF_P3/emmc-user.img.gz
    rm -f "$_gz" "$_gz.partial"
    if pf_fault pass2 kill; then
        : > "$_gz.partial"
        exit 137
    fi
    if pf_fault pass2 full; then
        pf_die E-07.01 "SD write error or card full" "the backup could not be written to the SD card"
    fi
    if pf_fault gzip enospc; then
        false
    fi
    if pf_fault pass2 ioerr; then
        pf_die E-05.01 "eMMC read error" "a read of the eMMC failed during pass 2"
    fi
    if pf_fault pass2 corrupt; then
        pf_streamstat -s "$PF_WORK/pass2.stat" -o "$PF_WORK/pass2.raw" < "$PF_EMMC_DEV"
        printf 'X' | dd of="$PF_WORK/pass2.raw" bs=1 seek=0 conv=notrunc 2>/dev/null
        gzip -c "$PF_WORK/pass2.raw" > "$_gz"
        pf_read_stat "$PF_WORK/pass2.stat"
        PF_PASS2_SHA=$PF_STAT_SHA
        export PF_PASS2_SHA
        return 0
    fi
    pf_streamstat -s "$PF_WORK/pass2.stat" < "$PF_EMMC_DEV" | gzip > "$_gz"
    pf_read_stat "$PF_WORK/pass2.stat"
    PF_PASS2_SHA=$PF_STAT_SHA
    export PF_PASS2_SHA
    if pf_readable_backup_src "$PF_BOOT0_DEV"; then
        gzip -c "$PF_BOOT0_DEV" > "$PF_P3/boot0.bin.gz"
    fi
    if pf_readable_backup_src "$PF_BOOT1_DEV"; then
        gzip -c "$PF_BOOT1_DEV" > "$PF_P3/boot1.bin.gz"
    fi
    if [ -n "${PF_EXT_CSD:-}" ] && [ -f "$PF_EXT_CSD" ]; then
        cp "$PF_EXT_CSD" "$PF_P3/ext_csd.bin"
    elif [ -e /sys/kernel/debug/mmc2/*/ext_csd ]; then
        cat /sys/kernel/debug/mmc2/*/ext_csd > "$PF_P3/ext_csd.bin" 2>/dev/null || true
    fi
}

pf_backup() {
    mkdir -p "$PF_P3" "$PF_WORK"
    if [ -f "$PF_P3/emmc-user.img.gz.partial" ]; then
        rm -f "$PF_P3/emmc-user.img.gz.partial" "$PF_P3/emmc-user.img.gz"
    fi
    if ! pf_emmc_stock_layout; then
        pf_die E-02.01 "eMMC is not the expected stock layout" \
            "the eMMC has no MBR signature or no eGON.BT0 header"
    fi
    pf_backup_pass1
    pf_space_after_pass1
    pf_backup_pass2
}
