# shellcheck shell=sh
# Drop or mask secrets on every PFREPORT line.

# mutation-anchor: sanitizer-patterns
pf_sanitize_line() {
    _sl=$1
    # MAC-like
    _sl=$(printf '%s\n' "$_sl" | sed -r 's/([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}/[mac]/g')
    # 32-hex CID / serial
    _sl=$(printf '%s\n' "$_sl" | sed -r 's/[0-9A-Fa-f]{32}/[id]/g')
    # serial keys and MMC identity fields
    _sl=$(printf '%s\n' "$_sl" | sed -r 's/(ro\.serialno|serial|cid|manfid|oemid)[=:][[:space:]]*[^[:space:]]+/\1=[id]/g')
    # secret key=value
    _sl=$(printf '%s\n' "$_sl" | sed -r 's/(psk|password|passphrase|share|token)=[^[:space:]]+/\1=[secret]/g')
    # UDISK photo names
    _sl=$(printf '%s\n' "$_sl" | sed -r 's#(UDISK|udisk)/[^[:space:]]+#[media]#g')
    printf '%s\n' "$_sl"
}
# mutation-anchor: sanitizer-patterns-end

pf_sanitize_file() {
    _in=$1
    _out=$2
    : > "$_out"
    if [ ! -f "$_in" ]; then
        return 0
    fi
    while IFS= read -r _line || [ -n "$_line" ]; do
        pf_sanitize_line "$_line" >> "$_out"
    done < "$_in"
}
