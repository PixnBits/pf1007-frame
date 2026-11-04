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
    pf_progress pass1
    if pf_fault pass1 kill; then
        exit 137
    fi
    if pf_fault pass1 ioerr; then
        pf_die E-05 "eMMC read error" "a read of the eMMC failed during pass 1"
    fi
    pf_streamstat -s "$PF_WORK/pass1.stat" -o /dev/null < "$PF_EMMC_DEV"
    pf_read_stat "$PF_WORK/pass1.stat"
    PF_PASS1_SHA=$PF_STAT_SHA
    PF_NONZERO=$PF_STAT_NONZERO
    PF_EMMC_BYTES=$PF_STAT_BYTES
    export PF_PASS1_SHA PF_NONZERO PF_EMMC_BYTES
    pf_log "pass1 sha=$PF_PASS1_SHA nonzero=$PF_NONZERO bytes=$PF_EMMC_BYTES"
}

pf_gzip_one() {
    gzip -1 -c "$1" > "$2"
}

pf_backup_pass2() {
    pf_progress pass2
    mkdir -p "$PF_P3"
    _gz=$PF_P3/emmc-user.img.gz
    rm -f "$_gz" "$_gz.partial"
    if pf_fault pass2 kill; then
        : > "$_gz.partial"
        exit 137
    fi
    if pf_fault pass2 full; then
        pf_die E-07 "SD write error or card full" "the backup could not be written to the SD card"
    fi
    if pf_fault pass2 ioerr; then
        pf_die E-05 "eMMC read error" "a read of the eMMC failed during pass 2"
    fi
    if pf_fault pass2 corrupt; then
        pf_streamstat -s "$PF_WORK/pass2.stat" -o "$PF_WORK/pass2.raw" < "$PF_EMMC_DEV"
        printf 'X' | dd of="$PF_WORK/pass2.raw" bs=1 seek=0 conv=notrunc 2>/dev/null
        gzip -1 -c "$PF_WORK/pass2.raw" > "$_gz"
        pf_read_stat "$PF_WORK/pass2.stat"
        PF_PASS2_SHA=$PF_STAT_SHA
        export PF_PASS2_SHA
        return 0
    fi
    pf_streamstat -s "$PF_WORK/pass2.stat" < "$PF_EMMC_DEV" | gzip -1 > "$_gz"
    pf_read_stat "$PF_WORK/pass2.stat"
    PF_PASS2_SHA=$PF_STAT_SHA
    export PF_PASS2_SHA
    if [ -f "$PF_BOOT0_DEV" ]; then
        gzip -1 -c "$PF_BOOT0_DEV" > "$PF_P3/boot0.bin.gz"
    fi
    if [ -f "$PF_BOOT1_DEV" ]; then
        gzip -1 -c "$PF_BOOT1_DEV" > "$PF_P3/boot1.bin.gz"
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
        pf_die E-02 "eMMC is not the expected stock layout" \
            "the eMMC has no MBR signature or no eGON.BT0 header"
    fi
    pf_backup_pass1
    pf_space_after_pass1
    pf_backup_pass2
}
