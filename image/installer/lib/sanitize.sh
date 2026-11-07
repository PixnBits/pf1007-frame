# shellcheck shell=sh
# Drop or mask secrets on every PFREPORT line.
# Masking is not the privacy boundary. Callers that copy kernel text use
# pf_dmesg_emit, which allowlists driver lines and drops sensitive context
# before this mask runs. Bytes are normalized before that selection so a
# shell read cannot discard NUL or other unsafe bytes first.

# mutation-anchor: diag-byte-norm
# Printable ASCII and LF only. Tab becomes space. CR rejects a record.
# Overlong UTF-8 of an ASCII byte becomes that byte. Any other unsafe
# byte drops the current record. This is a byte filter: do not read the
# raw stream into a shell variable first.
pf_norm_stream() {
    LC_ALL=C od -An -tu1 -v | LC_ALL=C awk '
function band(a, b,    r, bit) {
    r = 0
    bit = 1
    while (a > 0 || b > 0) {
        if ((a % 2) == 1 && (b % 2) == 1) r += bit
        a = int(a / 2)
        b = int(b / 2)
        bit *= 2
        if (bit > 16777216) break
    }
    return r
}
function lsh(a, n,    i) {
    for (i = 0; i < n; i++) a *= 2
    return a
}
function nextb(    v) {
    if (hold_set) { hold_set = 0; return hold }
    if (pos > n) return -1
    v = b[pos]
    pos++
    return v
}
function unget(v) { hold = v; hold_set = 1 }
function is_cont(v) { return v >= 128 && v < 192 }
function emit() {
    if (rejected == 0 && length(buf) > 0) printf "%s\n", buf
    buf = ""
    rejected = 0
}
function decode(lead,    need, i, c, cp) {
    if (lead < 192 || lead > 247) return -1
    if (lead < 224) need = 1
    else if (lead < 240) need = 2
    else need = 3
    if (need == 1) cp = band(lead, 31)
    else if (need == 2) cp = band(lead, 15)
    else cp = band(lead, 7)
    for (i = 0; i < need; i++) {
        c = nextb()
        if (c < 0) return -2
        if (!is_cont(c)) { unget(c); return -1 }
        cp = lsh(cp, 6) + band(c, 63)
    }
    return cp
}
function walk(    v, cp) {
    pos = 1
    hold_set = 0
    buf = ""
    rejected = 0
    while ((v = nextb()) >= 0) {
        if (v == 13) { rejected = 1; buf = ""; continue }
        if (v == 10 || v == 13) {
            if (v == 13) {
                cp = nextb()
                if (cp != 10 && cp >= 0) unget(cp)
            }
            emit()
            continue
        }
        if (rejected) continue
        if (v == 9) { buf = buf " "; continue }
        if (v < 32 || v == 127) { rejected = 1; buf = ""; continue }
        if (v < 128) { buf = buf sprintf("%c", v); continue }
        cp = decode(v)
        if (cp == 10 || cp == 13) { rejected = 1; buf = ""; continue }
        if (cp < 0) {
            rejected = 1
            buf = ""
            if (cp == -2) break
            continue
        }
        if (cp == 10 || cp == 13) {
            if (cp == 13) {
                v = nextb()
                if (v != 10 && v >= 0) unget(v)
            }
            emit()
            continue
        }
        if (cp == 9) { buf = buf " "; continue }
        if (cp >= 128 || cp < 32 || cp == 127) {
            rejected = 1
            buf = ""
            continue
        }
        buf = buf sprintf("%c", cp)
    }
    emit()
}
{
    for (i = 1; i <= NF; i++) {
        n++
        b[n] = $i + 0
    }
}
END { walk() }
'
}
# mutation-anchor: diag-byte-norm-end

# mutation-anchor: diag-quote-mask
# key="..." and key='...' including backslash escapes. An unterminated
# value, a trailing escape, or a quote glued to the closer masks the rest.
pf_mask_quoted() {
    LC_ALL=C awk '
function is_keychar(c) {
    return index("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-", c) > 0
}
function squote() { return sprintf("%c", 39) }
function dquote() { return sprintf("%c", 34) }
function mask_line(s,    i, n, out, j, k, key, q, ch, closed, bad) {
    n = length(s)
    i = 1
    out = ""
    while (i <= n) {
        if (is_keychar(substr(s, i, 1)) == 0) {
            out = out substr(s, i, 1)
            i++
            continue
        }
        j = i
        while (j <= n && is_keychar(substr(s, j, 1))) j++
        k = j
        while (k <= n && substr(s, k, 1) == " ") k++
        if (k > n || (substr(s, k, 1) != "=" && substr(s, k, 1) != ":")) {
            out = out substr(s, i, 1)
            i++
            continue
        }
        k++
        while (k <= n && substr(s, k, 1) == " ") k++
        if (k > n || (substr(s, k, 1) != dquote() && substr(s, k, 1) != squote())) {
            out = out substr(s, i, 1)
            i++
            continue
        }
        key = substr(s, i, j - i)
        q = substr(s, k, 1)
        k++
        closed = 0
        bad = 0
        while (k <= n) {
            ch = substr(s, k, 1)
            if (ch == "\\") {
                if (k + 1 > n) { bad = 1; break }
                k += 2
                continue
            }
            if (ch == q) { closed = 1; k++; break }
            k++
        }
        if (closed == 0 || bad == 1) {
            out = out key "=[quoted]"
            return out
        }
        out = out key "=[quoted]"
        i = k
        if (i <= n && substr(s, i, 1) != " ") {
            out = out "[quoted]"
            return out
        }
    }
    return out
}
{ print mask_line($0) }
'
}
# mutation-anchor: diag-quote-mask-end

# mutation-anchor: sanitizer-patterns
pf_sanitize_line() {
    _slraw=$1
    printf '%s\n' "$_slraw" | pf_norm_stream | while IFS= read -r _sl || [ -n "$_sl" ]; do
        _sl=$(printf '%s\n' "$_sl" | pf_mask_quoted)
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
        # Dmesg only. Resolve traces name the whitelisted host on purpose.
        if [ "${PF_DIAG_ADDR:-}" = 1 ]; then
            # mutation-anchor: diag-addr-mask
            _sl=$(printf '%s\n' "$_sl" | sed -r \
                -e 's/[0-9A-Fa-f]{5,8}\.mmc/[addr].mmc/g' \
                -e 's/(mmc[0-9]+:)[0-9A-Fa-f]{4,8}/\1[id]/g' \
                -e 's/(address[[:space:]]+)[0-9A-Fa-f]{3,8}/\1[id]/g')
            # mutation-anchor: diag-addr-mask-end
        fi
        printf '%s\n' "$_sl"
    done
}
# mutation-anchor: sanitizer-patterns-end

pf_sanitize_file() {
    _in=$1
    _out=$2
    : > "$_out"
    if [ ! -f "$_in" ]; then
        return 0
    fi
    # Normalize before read. A shell read drops NUL and would hide the byte.
    pf_norm_stream < "$_in" | while IFS= read -r _line || [ -n "$_line" ]; do
        pf_sanitize_line "$_line" >> "$_out"
    done
}

# Message body after a devkmsg, facility, or printk prefix.
pf_dmesg_body() {
    printf '%s\n' "$1" | sed -r \
        -e 's/\r$//' \
        -e 's/^[[:space:]]+//' \
        -e 's/^[0-9]+,[0-9]+,[0-9]+,[^;]*;//' \
        -e 's/^(kern|user|daemon|syslog)[[:space:]]*:[[:space:]]*//' \
        -e 's/^(<[0-9]+>)+[[:space:]]*//' \
        -e 's/^(\[[[:space:]]*[0-9]+\.[0-9]+\][[:space:]]*)+//' \
        -e 's/^[[:space:]]+//'
}

# Same driver prefix the allowlist keeps. Used so unrelated lines do not
# spend the candidate budget.
pf_dmesg_has_driver_prefix() {
    _body=$(pf_dmesg_body "$1")
    printf '%s\n' "$_body" | grep -q -i -E \
        '^(mmc[0-9]+|mmcblk[0-9]+|sunxi-mmc|silead([_-][a-z0-9]+)*|pf1007([_-][a-z0-9]+)*)(:|[[:space:]])'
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
    pf_dmesg_has_driver_prefix "$1"
}

# Records are already normalized. 160 driver-prefix candidates, 240 bytes
# per normalized line, 32 lines kept. Unrelated lines do not spend the
# 160. The raw 16384-byte cap is in pf_dmesg_select.
# mutation-anchor: diag-scan-budget
pf_dmesg_filter() {
    _scan=0
    _keep=0
    while IFS= read -r _line || [ -n "$_line" ]; do
        if ! pf_dmesg_has_driver_prefix "$_line"; then
            continue
        fi
        _scan=$((_scan + 1))
        if [ "$_scan" -gt 160 ]; then
            break
        fi
        if [ "${#_line}" -gt 240 ]; then
            _line=$(printf '%s' "$_line" | head -c 240)
        fi
        if pf_dmesg_line_allowed "$_line"; then
            PF_DIAG_ADDR=1 pf_sanitize_line "$_line"
            _keep=$((_keep + 1))
            if [ "$_keep" -ge 32 ]; then
                break
            fi
        fi
    done
}
# mutation-anchor: diag-scan-budget-end

# mutation-anchor: dmesg-select
pf_dmesg_select() {
    # Cap the raw read, then normalize before anchors, sensitive rules, and
    # the per-line bound inside pf_dmesg_filter.
    head -c 16384 | pf_norm_stream | pf_dmesg_filter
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
