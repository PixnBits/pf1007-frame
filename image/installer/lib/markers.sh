# shellcheck shell=sh

pf_marker_dir() {
    printf '%s\n' "$(pf_firstboot_dir)"
}

pf_atomic_write() {
    _aw_path=$1
    _aw_tmp=$_aw_path.tmp
    mkdir -p "$(dirname "$_aw_path")"
    cat > "$_aw_tmp"
    if command -v fsync >/dev/null 2>&1; then
        fsync "$_aw_tmp" 2>/dev/null || true
    fi
    mv -f "$_aw_tmp" "$_aw_path"
    if command -v fsync >/dev/null 2>&1; then
        fsync "$(dirname "$_aw_path")" 2>/dev/null || true
    fi
}

# mutation-anchor: marker-sha
pf_marker_write() {
    _mw_name=$1
    _mw_dir=$(pf_marker_dir)
    mkdir -p "$_mw_dir"
    pf_atomic_write "$_mw_dir/$_mw_name"
}

pf_marker_sha_file() {
    sha256sum "$1" | awk '{ print $1 }'
}

pf_marker_verify_backup() {
    _md=$(pf_marker_dir)
    _mk=$_md/backup.done
    [ -f "$_mk" ] || return 1
    _want=$(tr -d ' \n' < "$_mk")
    _man=${PF_P3:?}/MANIFEST.txt
    [ -f "$_man" ] || return 1
    _got=$(pf_marker_sha_file "$_man")
    [ "$_want" = "$_got" ] || return 1
    # One-field metadata. sha256sum of the gzip is skipped only when this
    # mtime still matches, the size matches, rehash is not forced, and
    # verify.fail is absent. Any other case hashes the file again.
    _gz_mt=$(awk -F= '$1=="gz_hashed_mtime" { print $2; exit }' "$_man")
    _gz_rehash=0
    _gz_seen=0
    while read -r _h _sz _fn; do
        # No filename: metadata such as raw_sha256=, raw_bytes=, or
        # gz_hashed_mtime=, not a file.
        [ -n "$_fn" ] || continue
        [ -f "$PF_P3/$_fn" ] || return 1
        _fsz=$(wc -c < "$PF_P3/$_fn" | tr -d ' ')
        # mutation-anchor: gz-size-check
        [ "$_fsz" = "$_sz" ] || return 1
        # mutation-anchor: gz-size-check-end
        if [ "$_fn" = emmc-user.img.gz ]; then
            _gz_seen=1
            _gz_fast=0
            case "$_gz_mt" in
                ''|*[!0-9]*) ;;
                *)
                    _gz_now=$(stat -c %Y "$PF_P3/$_fn" 2>/dev/null || true)
                    # mutation-anchor: gz-mtime-check
                    if [ "$_gz_now" = "$_gz_mt" ]; then
                        _gz_fast=1
                    fi
                    # mutation-anchor: gz-mtime-check-end
                    ;;
            esac
            # mutation-anchor: gz-force-rehash
            if [ "${PF_FORCE_REHASH:-}" = 1 ]; then
                _gz_fast=0
            fi
            # mutation-anchor: gz-force-rehash-end
            # mutation-anchor: gz-verify-fail
            if [ -f "$_md/verify.fail" ]; then
                _gz_fast=0
            fi
            # mutation-anchor: gz-verify-fail-end
            if [ "$_gz_fast" != 1 ]; then
                _gz_rehash=1
                _gh=$(sha256sum "$PF_P3/$_fn" | awk '{ print $1 }')
                [ "$_gh" = "$_h" ] || return 1
            fi
        fi
    done < "$_man"
    if [ "$_gz_seen" = 1 ]; then
        if [ "$_gz_rehash" = 1 ]; then
            pf_log "backup.done verified (rehashed)"
        else
            pf_log "backup.done verified (recorded hash, mtime unchanged)"
        fi
    fi
    return 0
}

pf_marker_verify_firmware() {
    _md=$(pf_marker_dir)
    _mk=$_md/firmware.done
    [ -f "$_mk" ] || return 1
    _fw=${PF_FIRMWARE_DEST:?}
    [ -d "$_fw" ] || return 1
    while read -r _h _fn; do
        [ -n "$_fn" ] || continue
        [ -f "$_fw/$_fn" ] || return 1
        _got=$(sha256sum "$_fw/$_fn" | awk '{ print $1 }')
        [ "$_got" = "$_h" ] || return 1
    done < "$_mk"
    return 0
}
# mutation-anchor: marker-sha-end

pf_marker_clear_step() {
    _cs=$1
    _md=$(pf_marker_dir)
    case "$_cs" in
        backup)
            rm -f "$_md/backup.done" "$PF_P3/emmc-user.img.gz" "$PF_P3/MANIFEST.txt" \
                "$PF_P3/boot0.bin.gz" "$PF_P3/boot1.bin.gz" "$PF_P3/ext_csd.bin" \
                "$PF_P3/emmc-user.img.gz.partial" 2>/dev/null || true
            ;;
        firmware)
            rm -f "$_md/firmware.done"
            rm -rf "${PF_FIRMWARE_DEST:-/nonexistent}"
            if [ -n "${PF_FIRMWARE_DEST:-}" ]; then
                mkdir -p "$PF_FIRMWARE_DEST"
            elif [ -n "${PF_P1:-}" ]; then
                mkdir -p "$PF_P1/firmware"
            fi
            ;;
    esac
}
