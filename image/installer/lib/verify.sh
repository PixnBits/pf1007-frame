# shellcheck shell=sh

# mutation-anchor: pass-hash
pf_verify_backup() {
    PF_FN=pf_verify_backup
    export PF_FN
    _gz=$PF_P3/emmc-user.img.gz
    if [ ! -f "$_gz" ]; then
        pf_die E-06 "backup passes differ" "the compressed backup is missing"
    fi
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

# 64 lowercase hex digits. Empty and any other alphabet fail.
pf_manifest_sha_ok() {
    _msha=$1
    case "$_msha" in
        *[!0-9a-f]*|'') return 1 ;;
    esac
    if [ "${#_msha}" -eq 64 ]; then
        return 0
    fi
    return 1
}

# Positive decimal. Empty, non-digits, and a leading zero fail.
pf_manifest_bytes_ok() {
    _mbytes=$1
    case "$_mbytes" in
        ''|*[!0-9]*|0*) return 1 ;;
    esac
    return 0
}

# File lines first, so line 1 stays the gzip hash. raw_sha256= and raw_bytes=
# follow only when the arguments are valid. A line with no filename is skipped
# by pf_marker_verify_backup.
pf_manifest_lines() {
    _ml_sha=$1
    _ml_bytes=$2
    _ml_h=$(sha256sum "$PF_P3/emmc-user.img.gz" | awk '{ print $1 }')
    _ml_s=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d ' ')
    printf '%s  %s  emmc-user.img.gz\n' "$_ml_h" "$_ml_s"
    if [ -f "$PF_P3/boot0.bin.gz" ]; then
        _ml_h=$(sha256sum "$PF_P3/boot0.bin.gz" | awk '{ print $1 }')
        _ml_s=$(wc -c < "$PF_P3/boot0.bin.gz" | tr -d ' ')
        printf '%s  %s  boot0.bin.gz\n' "$_ml_h" "$_ml_s"
    fi
    if [ -f "$PF_P3/boot1.bin.gz" ]; then
        _ml_h=$(sha256sum "$PF_P3/boot1.bin.gz" | awk '{ print $1 }')
        _ml_s=$(wc -c < "$PF_P3/boot1.bin.gz" | tr -d ' ')
        printf '%s  %s  boot1.bin.gz\n' "$_ml_h" "$_ml_s"
    fi
    if [ -f "$PF_P3/ext_csd.bin" ]; then
        _ml_h=$(sha256sum "$PF_P3/ext_csd.bin" | awk '{ print $1 }')
        _ml_s=$(wc -c < "$PF_P3/ext_csd.bin" | tr -d ' ')
        printf '%s  %s  ext_csd.bin\n' "$_ml_h" "$_ml_s"
    fi
    if pf_manifest_sha_ok "$_ml_sha"; then
        printf 'raw_sha256=%s\n' "$_ml_sha"
    fi
    if pf_manifest_bytes_ok "$_ml_bytes"; then
        printf 'raw_bytes=%s\n' "$_ml_bytes"
    fi
}

pf_write_manifest() {
    _man=$PF_P3/MANIFEST.txt
    # A valid pass-1 hash means this process just read the raw image, and
    # PF_EMMC_BYTES is that stream length. Otherwise keep raw_* already in
    # the manifest. A rewrite must not invent them from the gzip hash, and
    # must not replace a recorded stream length with the sysfs size.
    _wm_sha=${PF_PASS1_SHA:-}
    _wm_bytes=${PF_EMMC_BYTES:-}
    if ! pf_manifest_sha_ok "$_wm_sha"; then
        _wm_sha=
        _wm_bytes=
        if [ -f "$_man" ]; then
            _wm_sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$_man")
            _wm_bytes=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_man")
        fi
        if ! pf_manifest_sha_ok "$_wm_sha"; then
            _wm_sha=
        fi
        if ! pf_manifest_bytes_ok "$_wm_bytes"; then
            _wm_bytes=${PF_EMMC_BYTES:-}
        fi
    fi
    pf_manifest_lines "$_wm_sha" "$_wm_bytes" > "$_man"
    _ms=$(pf_marker_sha_file "$_man")
    printf '%s\n' "$_ms" | pf_marker_write backup.done
    pf_log "backup.done $_ms"
}
