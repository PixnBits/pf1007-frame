#include "manifest.h"

#include "pubkey.h"

#include <stdio.h>
#include <string.h>

#include "mbedtls/sha256.h"

#ifdef PF_TEST
static void (*g_time_hook)(void);

static void pf_upd_time_read(void) {
    if (g_time_hook) g_time_hook();
}

void pf_update_test_time_hook(void (*fn)(void)) {
    g_time_hook = fn;
}
#endif

static const char *k_logical[3] = {
    "zImage",
    "sun8i-a33-pf1007-emmc.dtb",
    "uInitrd"
};

static int parse_u64(const char *s, size_t n, uint64_t *out, uint64_t max) {
    uint64_t v = 0;
    size_t i;
    if (!s || n == 0 || !out) return -1;
    if (s[0] == '0' && n != 1) return -1;
    for (i = 0; i < n; i++) {
        unsigned d;
        if (s[i] < '0' || s[i] > '9') return -1;
        d = (unsigned)(s[i] - '0');
        if (v > max / 10ull || (v == max / 10ull && (uint64_t)d > max % 10ull)) return -1;
        v = v * 10ull + d;
    }
    *out = v;
    return 0;
}

static int version_ok(const char *s, size_t n) {
    size_t i;
    if (n < 1 || n > 32) return 0;
    if (s[0] < '0' || s[0] > '9' || s[n - 1] < '0' || s[n - 1] > '9') return 0;
    for (i = 0; i < n; i++) {
        if (s[i] == '.') {
            if (i + 1 < n && s[i + 1] == '.') return 0;
            continue;
        }
        if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

static int token_ok(const char *s, size_t n) {
    size_t i;
    if (n < 1 || n > 32) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-'))
            return 0;
    }
    return 1;
}

static int hex_byte(const char *s, unsigned char *out) {
    int hi, lo;
    char c0 = s[0], c1 = s[1];
    if (c0 >= '0' && c0 <= '9') hi = c0 - '0';
    else if (c0 >= 'a' && c0 <= 'f') hi = c0 - 'a' + 10;
    else if (c0 >= 'A' && c0 <= 'F') hi = c0 - 'A' + 10;
    else return -1;
    if (c1 >= '0' && c1 <= '9') lo = c1 - '0';
    else if (c1 >= 'a' && c1 <= 'f') lo = c1 - 'a' + 10;
    else if (c1 >= 'A' && c1 <= 'F') lo = c1 - 'A' + 10;
    else return -1;
    *out = (unsigned char)((hi << 4) | lo);
    return 0;
}

static int take_key(const char *s, size_t n, const char *key, const char **val, size_t *vn) {
    size_t k = strlen(key);
    if (n <= k + 1 || memcmp(s, key, k) != 0 || s[k] != '=') return -1;
    *val = s + k + 1;
    *vn = n - (k + 1);
    return 0;
}

static int copy_span(char *dst, size_t dstn, const char *s, size_t n) {
    if (n + 1 > dstn) return -1;
    memcpy(dst, s, n);
    dst[n] = 0;
    return 0;
}

static int parse_file_line(const char *s, size_t n, uint32_t build, int index, pf_upd_file *f) {
    const char *logical = k_logical[index];
    size_t ln = strlen(logical);
    char asset[80];
    const char *p;
    size_t left, i;
    int an;
    uint64_t sz = 0;
    if (n < 5 + ln + 1 + 64 + 1 + 1 + 1) return -1;
    if (memcmp(s, "file ", 5) != 0) return -1;
    p = s + 5;
    left = n - 5;
    if (left < ln + 1 || memcmp(p, logical, ln) != 0 || p[ln] != ' ') return -1;
    p += ln + 1;
    left -= ln + 1;
    if (left < 65 || p[64] != ' ') return -1;
    for (i = 0; i < 32; i++) {
        if (hex_byte(p + i * 2, &f->sha256[i]) != 0) return -1;
    }
    p += 65;
    left -= 65;
    i = 0;
    while (i < left && p[i] != ' ') i++;
    if (i == 0 || i >= left || p[i] != ' ') return -1;
    if (parse_u64(p, i, &sz, PF_UPD_FILE_MAX) != 0 || sz < 1) return -1;
    p += i + 1;
    left -= i + 1;
    an = snprintf(asset, sizeof asset, "pf1007-b%u-%s", build, logical);
    if (an < 0 || (size_t)an >= sizeof asset) return -1;
    if (left != (size_t)an || memcmp(p, asset, (size_t)an) != 0) return -1;
    memcpy(f->name, logical, ln + 1);
    memcpy(f->asset, asset, (size_t)an + 1);
    f->size = sz;
    return 0;
}

enum {
    W_UPD,
    W_BOARD,
    W_VER,
    W_BUILD,
    W_ISSUED,
    W_OPT,
    W_MIN,
    W_TAG,
    W_KS,
    W_F0,
    W_F1,
    W_F2,
    W_END
};

static int parse_manifest(const char *s, size_t n, pf_upd_manifest *m) {
    size_t i = 0;
    int state = W_UPD;
    uint64_t total = 0;
    if (!s || n == 0 || n > PF_UPD_MANIFEST_MAX || s[n - 1] != '\n') return -1;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c != '\n' && (c < 0x20 || c > 0x7e)) return -1;
    }
    memset(m, 0, sizeof *m);
    i = 0;
    while (i < n) {
        size_t start = i, len;
        const char *line, *val;
        size_t vn;
        while (i < n && s[i] != '\n') i++;
        if (i >= n || s[i] != '\n') return -1;
        line = s + start;
        len = i - start;
        i++;
        if (len == 0 || state == W_END) return -1;
        if (state == W_UPD) {
            if (take_key(line, len, "pf1007-update", &val, &vn) != 0 || vn != 1 || val[0] != '1')
                return -1;
            state = W_BOARD;
        } else if (state == W_BOARD) {
            if (take_key(line, len, "board", &val, &vn) != 0 || !token_ok(val, vn) ||
                copy_span(m->board, sizeof m->board, val, vn) != 0)
                return -1;
            state = W_VER;
        } else if (state == W_VER) {
            if (take_key(line, len, "version", &val, &vn) != 0 || !version_ok(val, vn) ||
                copy_span(m->version, sizeof m->version, val, vn) != 0)
                return -1;
            state = W_BUILD;
        } else if (state == W_BUILD) {
            uint64_t v = 0;
            if (take_key(line, len, "build", &val, &vn) != 0 ||
                /* mutation-anchor: build-ceiling */
                parse_u64(val, vn, &v, 4294967294ull) != 0 || v < 1)
                /* mutation-anchor: build-ceiling-end */
                return -1;
            m->build = (uint32_t)v;
            state = W_ISSUED;
        } else if (state == W_ISSUED) {
            uint64_t v = 0;
            if (take_key(line, len, "issued_at", &val, &vn) != 0 ||
                parse_u64(val, vn, &v, PF_UPD_ISSUED_MAX) != 0 || v < 1)
                return -1;
            m->issued_at = v;
            state = W_OPT;
        } else if (state == W_OPT) {
            uint64_t v = 0;
            if (take_key(line, len, "sde", &val, &vn) == 0) {
                if (parse_u64(val, vn, &v, UINT64_MAX) != 0) return -1;
                m->sde = v;
                m->have_sde = 1;
                state = W_MIN;
            } else if (take_key(line, len, "min_from", &val, &vn) == 0) {
                if (parse_u64(val, vn, &v, 0xffffffffull) != 0) return -1;
                m->min_from = (uint32_t)v;
                state = W_TAG;
            } else {
                return -1;
            }
        } else if (state == W_MIN) {
            uint64_t v = 0;
            if (take_key(line, len, "min_from", &val, &vn) != 0 ||
                parse_u64(val, vn, &v, 0xffffffffull) != 0)
                return -1;
            m->min_from = (uint32_t)v;
            state = W_TAG;
        } else if (state == W_TAG) {
            if (take_key(line, len, "tag", &val, &vn) != 0 || vn < 2 || vn > 33 || val[0] != 'v' ||
                !version_ok(val + 1, vn - 1) || copy_span(m->tag, sizeof m->tag, val, vn) != 0)
                return -1;
            state = W_KS;
        } else if (state == W_KS && take_key(line, len, "keyset", &val, &vn) == 0) {
            uint64_t v = 0;
            if (parse_u64(val, vn, &v, 4294967294u) != 0 || v < 1) return -1;
            m->keyset = (uint32_t)v;
            m->have_keyset = 1;
            state = W_F0;
        } else if (state == W_KS || state == W_F0 || state == W_F1 || state == W_F2) {
            int idx = (state == W_KS) ? 0 : state - W_F0;
            if (parse_file_line(line, len, m->build, idx, &m->file[idx]) != 0) return -1;
            if (total + m->file[idx].size < total || total + m->file[idx].size > PF_UPD_TOTAL_MAX)
                return -1;
            total += m->file[idx].size;
            state = (state == W_KS) ? W_F1 : (state == W_F2) ? W_END : state + 1;
        } else {
            return -1;
        }
    }
    return state == W_END ? 0 : -1;
}

static int decide(const pf_upd_manifest *m, const pf_upd_decide *dec) {
    char expect[36];
    uint32_t base;
    int n;
#ifdef PF_TEST
    /* mutation-anchor: issued-at-no-clock */
    if (0) pf_upd_time_read();
    /* mutation-anchor: issued-at-no-clock-end */
#endif
    /* mutation-anchor: board-checked */
    if (strcmp(m->board, PF_UPD_MODEL) != 0) return PF_UPD_BOARD;
    /* mutation-anchor: board-checked-end */
    n = snprintf(expect, sizeof expect, "v%s", m->version);
    if (n < 0 || (size_t)n >= sizeof expect || strcmp(m->tag, expect) != 0) return PF_UPD_TAG;
    if (dec->running_build < 1) return PF_UPD_UNNUMBERED;
    /* mutation-anchor: upd-build-newer */
    if (m->build <= dec->running_build) return PF_UPD_OLD;
    /* mutation-anchor: upd-build-newer-end */
    /* mutation-anchor: upd-floor */
    if (m->build <= dec->floor) return PF_UPD_FLOOR;
    /* mutation-anchor: upd-floor-end */
    base = dec->running_build > dec->floor ? dec->running_build : dec->floor;
    /* mutation-anchor: jump-cap */
    if (m->build > base && m->build - base > (uint32_t)PF_UPD_BUILD_JUMP_MAX) return PF_UPD_JUMP;
    /* mutation-anchor: jump-cap-end */
    if (dec->bad_build != 0 && m->build == dec->bad_build) return PF_UPD_BAD;
    /* mutation-anchor: upd-min-from */
    if (m->min_from > dec->running_build) return PF_UPD_MINFROM;
    /* mutation-anchor: upd-min-from-end */
    /* mutation-anchor: issued-at-monotonic */
    if (dec->issued_at != 0 && m->issued_at < dec->issued_at) return PF_UPD_STALE;
    /* mutation-anchor: issued-at-monotonic-end */
    /* mutation-anchor: issued-jump-cap */
    if (dec->issued_at == 0) {
        if (m->issued_at > PF_UPD_ISSUED_CEILING) return PF_UPD_ISSUED;
    } else if (m->issued_at > dec->issued_at &&
               m->issued_at - dec->issued_at > PF_UPD_ISSUED_JUMP_MAX) {
        return PF_UPD_ISSUED;
    }
    /* mutation-anchor: issued-jump-cap-end */
    return PF_UPD_OK;
}

int pf_upd_manifest_parse(const void *manifest, size_t manifest_len, pf_upd_manifest *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!manifest || manifest_len == 0 || manifest_len > PF_UPD_MANIFEST_MAX) return -1;
    return parse_manifest((const char *)manifest, manifest_len, out);
}

int pf_upd_manifest_check_set(const pf_upd_keyset *ks, const void *manifest, size_t manifest_len,
                              const void *sig, size_t sig_len, char slot, const pf_upd_decide *dec,
                              pf_upd_manifest *out) {
    unsigned char hash[32];
    pf_upd_manifest parsed;
    if (out) memset(out, 0, sizeof *out);
    if (!out) return PF_UPD_PARSE;
    if (!ks || pf_upd_keyset_placeholder(ks) || !pf_upd_keyset_usable(ks)) return PF_UPD_NOKEY;
    if (!manifest || manifest_len == 0 || manifest_len > PF_UPD_MANIFEST_MAX) return PF_UPD_PARSE;
    if (!sig || sig_len == 0 || sig_len > PF_UPD_SIG_MAX) return PF_UPD_BADSIG;
    if (!dec) return PF_UPD_PARSE;
    if (slot != 'a' && slot != 'b') return PF_UPD_BADSIG;
    if (pf_upd_hash_update(slot, manifest, manifest_len, hash) != 0) return PF_UPD_BADSIG;
    if (!pf_upd_keyset_sig_ok(ks, hash, sig, sig_len)) return PF_UPD_BADSIG;
    if (pf_upd_manifest_parse(manifest, manifest_len, &parsed) != 0) return PF_UPD_PARSE;
    *out = parsed;
    return decide(&parsed, dec);
}

int pf_upd_manifest_check(const pf_upd_key *key, const void *manifest, size_t manifest_len,
                          const void *sig, size_t sig_len, char slot, const pf_upd_decide *dec,
                          pf_upd_manifest *out) {
    pf_upd_keyset *ks = NULL;
    int rc;
    if (pf_upd_keyset_borrow(key, &ks) != PF_UPD_OK) {
        if (out) memset(out, 0, sizeof *out);
        return PF_UPD_NOKEY;
    }
    rc = pf_upd_manifest_check_set(ks, manifest, manifest_len, sig, sig_len, slot, dec, out);
    pf_upd_keyset_free(ks);
    return rc;
}

int pf_upd_file_match(const pf_upd_manifest *m, int index, const unsigned char digest[32],
                      uint64_t nbytes) {
    int same = 0;
    if (!m || !digest || index < 0 || index > 2) return 0;
    /* mutation-anchor: upd-file-hash */
    same = nbytes == m->file[index].size && memcmp(digest, m->file[index].sha256, 32) == 0;
    /* mutation-anchor: upd-file-hash-end */
    return same;
}

const char *pf_upd_err_str(int err) {
    switch (err) {
    case PF_UPD_OK: return "OK";
    case PF_UPD_NOKEY: return "NOKEY";
    case PF_UPD_NOFILE: return "NOFILE";
    case PF_UPD_BADSIG: return "BADSIG";
    case PF_UPD_PARSE: return "PARSE";
    case PF_UPD_BOARD: return "BOARD";
    case PF_UPD_TAG: return "TAG";
    case PF_UPD_OLD: return "OLD";
    case PF_UPD_FLOOR: return "FLOOR";
    case PF_UPD_BAD: return "BAD";
    case PF_UPD_MINFROM: return "MINFROM";
    case PF_UPD_UNNUMBERED: return "UNNUMBERED";
    case PF_UPD_JUMP: return "JUMP";
    case PF_UPD_STALE: return "STALE";
    case PF_UPD_KEYSET: return "KEYSET";
    case PF_UPD_ISSUED: return "ISSUED";
    default: return "ERR";
    }
}
