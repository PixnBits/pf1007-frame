# shellcheck shell=sh

# mutation-anchor: pass-hash
pf_verify_backup() {
    PF_FN=pf_verify_backup
    export PF_FN
    # A stale environment value must not become the manifest hash.
    unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME
    _gz=$PF_P3/emmc-user.img.gz
    if [ ! -f "$_gz" ]; then
        pf_die E-06.01 "backup passes differ" "the compressed backup is missing"
    fi
    # Hash the gzip bytes while they are read for the decompress check.
    # streamstat copies the hashed bytes to stdout when -o is omitted.
    # -o - would create a file named "-" and would not feed gzip.
    # mutation-anchor: verify-single-read
    pf_streamstat -s "$PF_WORK/gz.stat" < "$_gz" \
        | gzip -dc \
        | pf_streamstat -s "$PF_WORK/zcat.stat" -o /dev/null
    # mutation-anchor: verify-single-read-end
    pf_read_stat "$PF_WORK/zcat.stat"
    PF_ZCAT_SHA=$PF_STAT_SHA
    if [ -z "${PF_PASS1_SHA:-}" ] || [ -z "${PF_PASS2_SHA:-}" ]; then
        pf_die E-06.01 "backup passes differ" "a pass hash is missing"
    fi
    if [ "$PF_PASS1_SHA" != "$PF_PASS2_SHA" ] || [ "$PF_PASS1_SHA" != "$PF_ZCAT_SHA" ]; then
        pf_die E-06.01 "backup passes differ" \
            "the two eMMC reads and the decompressed backup do not match"
    fi
    pf_log "verify pass1=pass2=zcat $PF_PASS1_SHA"
    pf_take_gz_hash "$_gz"
}
# mutation-anchor: pass-hash-end

# Export PF_GZ_SHA and PF_GZ_BYTES only when gz.stat describes this file.
# Otherwise leave them unset so the manifest falls back to sha256sum.
# Never invent a hash. Call only after pass1, pass2, and zcat compared equal.
pf_take_gz_hash() {
    _tgh=$1
    unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME
    [ -f "$PF_WORK/gz.stat" ] || return 0
    pf_read_stat "$PF_WORK/gz.stat"
    pf_manifest_sha_ok "$PF_STAT_SHA" || return 0
    _tgh_sz=$(wc -c < "$_tgh" | tr -d ' ')
    [ "$PF_STAT_BYTES" = "$_tgh_sz" ] || return 0
    PF_GZ_SHA=$PF_STAT_SHA
    PF_GZ_BYTES=$PF_STAT_BYTES
    export PF_GZ_SHA PF_GZ_BYTES
    PF_GZ_HASHED_MTIME=$(stat -c %Y "$_tgh" 2>/dev/null || true)
    case "$PF_GZ_HASHED_MTIME" in
        ''|*[!0-9]*) unset PF_GZ_HASHED_MTIME ;;
        *) export PF_GZ_HASHED_MTIME ;;
    esac
}

# True when PF_GZ_SHA is 64 lowercase hex and PF_GZ_BYTES is this file's size.
pf_gz_recorded_ok() {
    _gz_ok_path=$PF_P3/emmc-user.img.gz
    [ -f "$_gz_ok_path" ] || return 1
    pf_manifest_sha_ok "${PF_GZ_SHA:-}" || return 1
    # mutation-anchor: gz-bytes-validate
    _gz_ok_sz=$(wc -c < "$_gz_ok_path" | tr -d ' ')
    [ "${PF_GZ_BYTES:-}" = "$_gz_ok_sz" ] || return 1
    # mutation-anchor: gz-bytes-validate-end
    return 0
}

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
# are one pair: both arguments valid, or neither line. gz_hashed_mtime= is
# the mtime of the gzip at the moment its hash was taken. A line with no
# filename is skipped by pf_marker_verify_backup. The recorded gzip hash is
# used only when this process just verified it and the byte count still
# matches the file.
pf_manifest_lines() {
    _ml_sha=$1
    _ml_bytes=$2
    _ml_gz=$PF_P3/emmc-user.img.gz
    _ml_mtime=
    _ml_ext_sha=
    _ml_b0_sha=
    _ml_b0_n=
    _ml_name=
    if pf_gz_recorded_ok; then
        # mutation-anchor: gz-manifest-var
        _ml_h=${PF_GZ_SHA:-}
        _ml_s=${PF_GZ_BYTES:-}
        # mutation-anchor: gz-manifest-var-end
        _ml_mtime=${PF_GZ_HASHED_MTIME:-}
        case "$_ml_mtime" in
            ''|*[!0-9]*)
                _ml_mtime=$(stat -c %Y "$_ml_gz" 2>/dev/null || true)
                ;;
        esac
    else
        _ml_h=$(sha256sum "$_ml_gz" | awk '{ print $1 }')
        _ml_s=$(wc -c < "$_ml_gz" | tr -d ' ')
        _ml_mtime=$(stat -c %Y "$_ml_gz" 2>/dev/null || true)
    fi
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
        if [ ! -L "$PF_P3/ext_csd.bin" ]; then
            _ml_ext_sha=$_ml_h
        fi
    fi
    if [ -f "$PF_P3/boot0.bin.gz" ] && [ ! -L "$PF_P3/boot0.bin.gz" ]; then
        _ml_raw=$PF_P3/.boot0.raw.tmp
        rm -f "$_ml_raw"
        if gzip -dc "$PF_P3/boot0.bin.gz" > "$_ml_raw"; then
            _ml_b0_n=$(wc -c < "$_ml_raw" | tr -d ' ')
            _ml_b0_sha=$(sha256sum "$_ml_raw" | awk '{ print $1 }')
        fi
        rm -f "$_ml_raw"
    fi
    if [ -n "${PF_EMMC_NAME:-}" ] && command -v pf_sys >/dev/null 2>&1; then
        if ! command -v pf_is_test >/dev/null 2>&1 || ! pf_is_test || [ -n "${PF_SYSFS:-}" ]; then
            _ml_nf=$(pf_sys)/block/$PF_EMMC_NAME/device/name
            if [ -f "$_ml_nf" ] && [ ! -L "$_ml_nf" ]; then
                _ml_name=$(tr -d '\n\r' < "$_ml_nf") || _ml_name=
            fi
        fi
    fi
    case "$_ml_name" in
        ''|*[!A-Za-z0-9._-]*) _ml_name= ;;
    esac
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
    if [ -n "$_ml_ext_sha" ]; then
        printf 'ext_csd_sha256=%s\n' "$_ml_ext_sha"
    fi
    case "$_ml_b0_n" in
        ''|*[!0-9]*|0) _ml_b0_sha= ;;
    esac
    if [ -n "$_ml_b0_sha" ] && [ -n "$_ml_b0_n" ]; then
        printf 'boot0_raw_sha256=%s\n' "$_ml_b0_sha"
        printf 'boot0_raw_bytes=%s\n' "$_ml_b0_n"
    fi
    if [ -n "$_ml_name" ]; then
        printf 'emmc_name=%s\n' "$_ml_name"
    fi
    case "$_ml_mtime" in
        ''|*[!0-9]*) ;;
        *) printf 'gz_hashed_mtime=%s\n' "$_ml_mtime" ;;
    esac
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

# Record a refusal code for the consent screen. The log line stays the
# same string the older tests match. Returns 0 so set -e does not abort.
pf_verify_set() {
    PF_VERIFY_CODE=$1
    export PF_VERIFY_CODE
    pf_log "$2"
}

pf_verify_cleanup() {
    _vc=${PF_WORK:-}
    [ -n "$_vc" ] || return 0
    rm -f "$_vc/gz.stat" "$_vc/zcat.stat" "$_vc/gz.rc" \
        "$_vc/gz1.stat" "$_vc/gz1.p" "$_vc/gz.p" "$_vc/zcat.p"
}

# Forced check before any eMMC write. Always reads the gzip and always
# decompresses it. Does not consult markers or the later-boot skip.
# A background result is not this check.
pf_install_full_verify() {
    _fv_man=${PF_P3:?}/MANIFEST.txt
    _fv_gz=$PF_P3/emmc-user.img.gz
    _fv_work=${PF_WORK:?}
    pf_verify_cleanup
    if [ ! -f "$_fv_man" ]; then
        pf_verify_set E-22 "install full verify refused: MANIFEST.txt missing"
        return 1
    fi
    if [ ! -f "$_fv_gz" ]; then
        pf_verify_set E-22 "install full verify refused: emmc-user.img.gz missing"
        return 1
    fi
    _fv_gh=$(awk 'NR==1 { print $1; exit }' "$_fv_man")
    _fv_gs=$(awk 'NR==1 { print $2; exit }' "$_fv_man")
    _fv_fn=$(awk 'NR==1 { print $3; exit }' "$_fv_man")
    if [ "$_fv_fn" != emmc-user.img.gz ]; then
        pf_verify_set E-22 "install full verify refused: gzip manifest line"
        return 1
    fi
    _fv_sz=$(wc -c < "$_fv_gz" | tr -d ' ')
    if [ "$_fv_sz" != "$_fv_gs" ]; then
        pf_verify_set E-22 "install full verify refused: gzip size"
        return 1
    fi
    _fv_sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$_fv_man")
    _fv_bytes=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_fv_man")
    # mutation-anchor: full-verify-no-mtime
    :
    # mutation-anchor: full-verify-no-mtime-end
    printf '1\n' > "$_fv_work/chk.phase"
    _fv_ss1=0
    pf_streamstat -s "$_fv_work/gz1.stat" -p "$_fv_work/gz1.p" -o /dev/null < "$_fv_gz" \
        || _fv_ss1=$?
    if [ "$_fv_ss1" != 0 ]; then
        pf_verify_set E-21 "install full verify refused: gzip"
        pf_verify_cleanup
        return 1
    fi
    if [ ! -f "$_fv_work/gz1.stat" ]; then
        pf_verify_set E-22 "install full verify refused: stat"
        pf_verify_cleanup
        return 1
    fi
    pf_read_stat "$_fv_work/gz1.stat"
    _fv_gsha=$PF_STAT_SHA
    if ! pf_manifest_sha_ok "$_fv_gsha"; then
        pf_verify_set E-21 "install full verify refused: stat"
        pf_verify_cleanup
        return 1
    fi
    # mutation-anchor: full-verify-gz-hash
    if [ "$_fv_gsha" != "$_fv_gh" ]; then
        # mutation-anchor: verify-code-gzip
        pf_verify_set E-21 "install full verify refused: gzip hash"
        # mutation-anchor: verify-code-gzip-end
        pf_verify_cleanup
        return 1
    fi
    # mutation-anchor: full-verify-gz-hash-end
    # gzip's status is saved in the subshell. This shell has no pipefail,
    # so the pipeline status is the last streamstat. A failure of either
    # is a refusal, and the || keeps set -e from leaving the function first.
    printf '2\n' > "$_fv_work/chk.phase"
    _fv_pipe=0
    pf_streamstat -s "$_fv_work/gz.stat" -p "$_fv_work/gz.p" < "$_fv_gz" \
        | (
            set +e
            gzip -dc
            echo $? > "$_fv_work/gz.rc"
        ) \
        | pf_streamstat -s "$_fv_work/zcat.stat" -p "$_fv_work/zcat.p" -o /dev/null \
        || _fv_pipe=$?
    _fv_grc=
    if [ -f "$_fv_work/gz.rc" ]; then
        IFS= read -r _fv_grc < "$_fv_work/gz.rc" || _fv_grc=
    fi
    if [ "$_fv_grc" != 0 ] || [ "$_fv_pipe" != 0 ]; then
        pf_verify_set E-21 "install full verify refused: gzip"
        pf_verify_cleanup
        return 1
    fi
    if [ ! -f "$_fv_work/gz.stat" ] || [ ! -f "$_fv_work/zcat.stat" ]; then
        pf_verify_set E-22 "install full verify refused: stat"
        pf_verify_cleanup
        return 1
    fi
    pf_read_stat "$_fv_work/gz.stat"
    _fv_gstat_sha=$PF_STAT_SHA
    _fv_gstat_bytes=$PF_STAT_BYTES
    pf_read_stat "$_fv_work/zcat.stat"
    _fv_zsha=$PF_STAT_SHA
    _fv_zbytes=$PF_STAT_BYTES
    if ! pf_manifest_sha_ok "$_fv_gstat_sha" || ! pf_manifest_bytes_ok "$_fv_gstat_bytes" \
        || ! pf_manifest_sha_ok "$_fv_zsha" || ! pf_manifest_bytes_ok "$_fv_zbytes"; then
        pf_verify_set E-21 "install full verify refused: stat"
        pf_verify_cleanup
        return 1
    fi
    if [ "$_fv_gstat_sha" != "$_fv_gsha" ] || [ "$_fv_gstat_bytes" != "$_fv_sz" ]; then
        pf_verify_set E-21 "install full verify refused: gzip hash"
        pf_verify_cleanup
        return 1
    fi
    # mutation-anchor: full-verify-raw-hash
    if [ "$_fv_zsha" != "$_fv_sha" ]; then
        pf_verify_set E-21 "install full verify refused: raw hash"
        pf_verify_cleanup
        return 1
    fi
    # mutation-anchor: full-verify-raw-hash-end
    # mutation-anchor: full-verify-raw-bytes
    if [ "$_fv_zbytes" != "$_fv_bytes" ]; then
        pf_verify_set E-21 "install full verify refused: raw bytes"
        pf_verify_cleanup
        return 1
    fi
    # mutation-anchor: full-verify-raw-bytes-end
    pf_verify_cleanup
    return 0
}
