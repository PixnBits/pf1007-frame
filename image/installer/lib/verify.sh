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

# Positive decimal at most 9223372036854775807.
# Empty, non-digits, a leading zero, more than 19 digits, and a larger
# 19-digit value fail. The 19-digit bound is a string compare: shell
# arithmetic is 32-bit on the device, and a numeric awk compare rounds.
pf_manifest_bytes_ok() {
    _mbytes=$1
    case "$_mbytes" in
        ''|*[!0-9]*|0*) return 1 ;;
    esac
    # mutation-anchor: manifest-bytes-len
    if [ "${#_mbytes}" -gt 19 ]; then
        return 1
    fi
    # mutation-anchor: manifest-bytes-len-end
    # mutation-anchor: manifest-bytes-max
    if [ "${#_mbytes}" -eq 19 ]; then
        if ! awk -v b="$_mbytes" 'BEGIN{ exit !((b "") <= "9223372036854775807") }'; then
            return 1
        fi
    fi
    # mutation-anchor: manifest-bytes-max-end
    return 0
}

# File lines first, so line 1 stays the gzip hash. raw_sha256 and raw_bytes
# are one pair: both arguments valid, or neither line. A line with no
# filename is skipped by pf_marker_verify_backup.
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
    # mutation-anchor: manifest-raw-pair
    _ml_emit=0
    if pf_manifest_sha_ok "$_ml_sha" && pf_manifest_bytes_ok "$_ml_bytes"; then
        _ml_emit=1
    fi
    # mutation-anchor: manifest-raw-pair-end
    if [ "$_ml_emit" -eq 1 ]; then
        printf 'raw_sha256=%s\n' "$_ml_sha"
    fi
    # mutation-anchor: manifest-no-lone-bytes
    if [ "$_ml_emit" -eq 1 ]; then
        printf 'raw_bytes=%s\n' "$_ml_bytes"
    fi
    # mutation-anchor: manifest-no-lone-bytes-end
}

pf_write_manifest() {
    _man=$PF_P3/MANIFEST.txt
    # raw_sha256 and raw_bytes are written only as a pair: a valid pass 1
    # in this process (PF_PASS1_SHA and PF_EMMC_BYTES both valid), or both
    # lines already valid in the manifest. Otherwise neither. Never fill a
    # missing side from the sysfs size.
    _wm_sha=
    _wm_bytes=
    if pf_manifest_sha_ok "${PF_PASS1_SHA:-}" && pf_manifest_bytes_ok "${PF_EMMC_BYTES:-}"; then
        _wm_sha=$PF_PASS1_SHA
        _wm_bytes=$PF_EMMC_BYTES
    elif [ -f "$_man" ]; then
        _wm_sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$_man")
        _wm_bytes=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_man")
        # mutation-anchor: manifest-sysfs-fallback
        if ! pf_manifest_sha_ok "$_wm_sha" || ! pf_manifest_bytes_ok "$_wm_bytes"; then
            _wm_sha=
            _wm_bytes=
        fi
        # mutation-anchor: manifest-sysfs-fallback-end
    fi
    pf_manifest_lines "$_wm_sha" "$_wm_bytes" > "$_man"
    _ms=$(pf_marker_sha_file "$_man")
    printf '%s\n' "$_ms" | pf_marker_write backup.done
    pf_log "backup.done $_ms"
}
