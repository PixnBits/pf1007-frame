# shellcheck shell=sh

# mutation-anchor: pass-hash
pf_verify_backup() {
    _gz=$PF_P3/emmc-user.img.gz
    if [ ! -f "$_gz" ]; then
        pf_die E-06 "backup passes differ" "the compressed backup is missing"
    fi
    pf_streamstat -s "$PF_WORK/zcat.stat" -o /dev/null < "$_gz" 2>/dev/null || true
    # zcat then hash the raw stream
    gzip -dc "$_gz" | pf_streamstat -s "$PF_WORK/zcat.stat" -o /dev/null
    pf_read_stat "$PF_WORK/zcat.stat"
    PF_ZCAT_SHA=$PF_STAT_SHA
    if [ -z "${PF_PASS1_SHA:-}" ] || [ -z "${PF_PASS2_SHA:-}" ]; then
        pf_die E-06 "backup passes differ" "a pass hash is missing"
    fi
    if [ "$PF_PASS1_SHA" != "$PF_PASS2_SHA" ] || [ "$PF_PASS1_SHA" != "$PF_ZCAT_SHA" ]; then
        pf_die E-06 "backup passes differ" \
            "the two eMMC reads and the decompressed backup do not match"
    fi
    pf_log "verify pass1=pass2=zcat $PF_PASS1_SHA"
}
# mutation-anchor: pass-hash-end

pf_write_manifest() {
    _man=$PF_P3/MANIFEST.txt
    {
        _h=$(sha256sum "$PF_P3/emmc-user.img.gz" | awk '{ print $1 }')
        _s=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d ' ')
        printf '%s  %s  emmc-user.img.gz\n' "$_h" "$_s"
        if [ -f "$PF_P3/boot0.bin.gz" ]; then
            _h=$(sha256sum "$PF_P3/boot0.bin.gz" | awk '{ print $1 }')
            _s=$(wc -c < "$PF_P3/boot0.bin.gz" | tr -d ' ')
            printf '%s  %s  boot0.bin.gz\n' "$_h" "$_s"
        fi
        if [ -f "$PF_P3/boot1.bin.gz" ]; then
            _h=$(sha256sum "$PF_P3/boot1.bin.gz" | awk '{ print $1 }')
            _s=$(wc -c < "$PF_P3/boot1.bin.gz" | tr -d ' ')
            printf '%s  %s  boot1.bin.gz\n' "$_h" "$_s"
        fi
        if [ -f "$PF_P3/ext_csd.bin" ]; then
            _h=$(sha256sum "$PF_P3/ext_csd.bin" | awk '{ print $1 }')
            _s=$(wc -c < "$PF_P3/ext_csd.bin" | tr -d ' ')
            printf '%s  %s  ext_csd.bin\n' "$_h" "$_s"
        fi
    } > "$_man"
    _ms=$(pf_marker_sha_file "$_man")
    printf '%s\n' "$_ms" | pf_marker_write backup.done
    pf_log "backup.done $_ms"
}
