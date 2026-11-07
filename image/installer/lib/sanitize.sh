# shellcheck shell=sh
# Drop or mask secrets on every PFREPORT line.
# Masking is not the privacy boundary. Callers that copy kernel text use
# pf_dmesg_emit, which allowlists driver lines and drops sensitive context
# before this mask runs.

# mutation-anchor: sanitizer-patterns
pf_sanitize_line() {
    _sl=$1
    _sl=$(printf '%s\n' "$_sl" | sed -r -e 's/([[:alnum:]_.-]+)[[:space:]]*[=:][[:space:]]*"[^"]*"/\1=[quoted]/g' -e "s/([[:alnum:]_.-]+)[[:space:]]*[=:][[:space:]]*'[^']*'/\\1=[quoted]/g")
    # MAC with colon, dash, or dot separators. Same separator is not required.
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        's/(^|[^0-9A-Fa-f])([0-9A-Fa-f]{2}[:.-]){5}[0-9A-Fa-f]{2}([^0-9A-Fa-f]|$)/\1[mac]\3/g')
    # Dotted IPv4, then compressed or full IPv6. MAC is already gone.
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        's/(^|[^0-9])([0-9]{1,3}\.){3}[0-9]{1,3}([^0-9]|$)/\1[addr]\3/g')
    # Compressed IPv6, then four-or-more groups. A clock HH:MM:SS has two colons
    # and must stay so trace stamps are not masked.
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        -e 's/(^|[^0-9A-Fa-f:])([0-9A-Fa-f]{0,4}:){1,7}:([0-9A-Fa-f]{0,4}:){0,7}[0-9A-Fa-f]{0,4}([^0-9A-Fa-f:]|$)/\1[addr]\4/g' \
        -e 's/(^|[^0-9A-Fa-f:])([0-9A-Fa-f]{1,4}:){3,7}[0-9A-Fa-f]{1,4}([^0-9A-Fa-f:]|$)/\1[addr]\3/g')
    # 32-hex CID / serial blob
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        's/(^|[^0-9A-Fa-f])[0-9A-Fa-f]{32}([^0-9A-Fa-f]|$)/\1[id]\2/g')
    # serial keys and MMC identity fields, any case, optional space or quotes
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        's/([Rr][Oo]\.[Ss][Ee][Rr][Ii][Aa][Ll][Nn][Oo]|[Ss][Ee][Rr][Ii][Aa][Ll][Nn][Oo]|[Ss][Ee][Rr][Ii][Aa][Ll]|[Cc][Ii][Dd]|[Mm][Aa][Nn][Ff][Ii][Dd]|[Oo][Ee][Mm][Ii][Dd])[[:space:]]*[=:][[:space:]]*[^[:space:]]+/\1=[id]/g')
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        's/([Aa][Dd][Dd][Rr][Ee][Ss][Ss])[[:space:]]*[=:][[:space:]]*[^[:space:]]+/\1=[addr]/g')
    # secret key=value, key:value, or key = "value"
    _sl=$(printf '%s\n' "$_sl" | sed -r \
        's/([Pp][Aa][Ss][Ss][Ww][Oo][Rr][Dd]|[Pp][Aa][Ss][Ss][Pp][Hh][Rr][Aa][Ss][Ee]|[Pp][Aa][Ss][Ss][Ww][Dd]|[Pp][Ss][Kk]|[Tt][Oo][Kk][Ee][Nn]|[Ss][Ss][Ii][Dd]|[Ss][Hh][Aa][Rr][Ee])[[:space:]]*[=:][[:space:]]*[^[:space:]]+/\1=[secret]/g')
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

# Message body after a devkmsg, facility, or printk prefix.
pf_dmesg_body() {
    printf '%s\n' "$1" | sed -r \
        -e 's/\r$//' \
        -e 's/^[0-9]+,[0-9]+,[0-9]+,[^;]*;//' \
        -e 's/^(kern|user|daemon|syslog)[[:space:]]*:[[:space:]]*//' \
        -e 's/^(<[0-9]+>)+[[:space:]]*//' \
        -e 's/^(\[[[:space:]]*[0-9]+\.[0-9]+\][[:space:]]*)+//'
}

# Drop a line that is command-line, credential, address, or identity context.
# This is conservative and incomplete on purpose. The allowlist below is the
# gate. A kept line is still masked.
pf_dmesg_line_sensitive() {
    printf '%s\n' "$1" | grep -q -i -E \
        'command[[:space:]]*line|(^|[^A-Za-z])(cmdline|bootargs)([^A-Za-z]|$)|(^|[^A-Za-z])(password|passphrase|passwd|psk|token|ssid|credential)([^A-Za-z]|$)|(^|[^A-Za-z])(ro\.serialno|serialno|serial|cid|manfid|oemid|address)[[:space:]]*[=:]|[0-9A-Fa-f]{2}([:.-][0-9A-Fa-f]{2}){5}|(^|[^0-9])([0-9]{1,3}\.){3}[0-9]{1,3}([^0-9]|$)|([0-9A-Fa-f]{0,4}:){1,7}:([0-9A-Fa-f]{0,4}:){0,7}[0-9A-Fa-f]{0,4}|([0-9A-Fa-f]{1,4}:){3,7}[0-9A-Fa-f]{1,4}'
}

# Driver identity at the start of the message, not a substring.
pf_dmesg_line_allowed() {
    _body=$(pf_dmesg_body "$1")
    if pf_dmesg_line_sensitive "$1" || pf_dmesg_line_sensitive "$_body"; then
        return 1
    fi
    printf '%s\n' "$_body" | grep -q -i -E \
        '^(mmc[0-9]+|mmcblk[0-9]+|sunxi-mmc|silead([_-][a-z0-9]+)*|pf1007([_-][a-z0-9]+)*)(:|[[:space:]])'
}

# 16384 input bytes, 160 lines scanned, 240 bytes per line, 32 lines kept.
# head -c stops the read so a huge ring is not pulled into the shell.
pf_dmesg_filter() {
    _scan=0
    _keep=0
    while IFS= read -r _line || [ -n "$_line" ]; do
        _scan=$((_scan + 1))
        if [ "$_scan" -gt 160 ]; then
            break
        fi
        if [ "${#_line}" -gt 240 ]; then
            _line=$(printf '%s' "$_line" | head -c 240)
        fi
        if pf_dmesg_line_allowed "$_line"; then
            pf_sanitize_line "$_line"
            _keep=$((_keep + 1))
            if [ "$_keep" -ge 32 ]; then
                break
            fi
        fi
    done
}

# mutation-anchor: dmesg-select
pf_dmesg_select() {
    head -c 16384 | pf_dmesg_filter
}

# PF_DMESG is a file seam for tests. Production reads dmesg through the
# same selector. Test mode with no file emits nothing and does not call dmesg.
pf_dmesg_emit() {
    if [ -n "${PF_DMESG:-}" ] && [ -f "$PF_DMESG" ]; then
        pf_dmesg_select < "$PF_DMESG"
        return 0
    fi
    if command -v pf_is_test >/dev/null 2>&1 && pf_is_test; then
        return 0
    fi
    if command -v dmesg >/dev/null 2>&1; then
        dmesg 2>/dev/null | pf_dmesg_select || true
    fi
    return 0
}
# mutation-anchor: dmesg-select-end
