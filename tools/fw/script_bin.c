#include "fw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Allwinner binary FEX. Offsets in the section and entry headers are
 * counts of 32-bit words from the start of the file. A string value has
 * pattern type 2 and a word count in the low 16 bits. The header is a
 * section count and three version words. It does not carry a byte length.
 */
#define SCRIPT_NAME 32
#define SCRIPT_CAP (1u << 20)

static int field_eq(const unsigned char *buf, size_t n, size_t off, const char *want)
{
    size_t wlen;
    size_t i;

    wlen = strlen(want);
    if (wlen == 0 || wlen >= SCRIPT_NAME) {
        return 0;
    }
    if (off > n || n - off < SCRIPT_NAME) {
        return -1;
    }
    for (i = 0; i < SCRIPT_NAME; i++) {
        if (buf[off + i] == 0) {
            break;
        }
    }
    if (i == SCRIPT_NAME) {
        return -1;
    }
    if (i != wlen || memcmp(buf + off, want, wlen) != 0) {
        return 0;
    }
    return 1;
}

int fw_script_lookup(const unsigned char *buf, size_t len,
    const char *section, const char *key, char *out, size_t cap, size_t *n)
{
    uint32_t sections;
    uint32_t si;

    if (n) {
        *n = 0;
    }
    if (len < 16 || fw_u32(buf, len, 0, &sections) != 0) {
        fprintf(stderr, "bad script header\n");
        return -1;
    }
    if (sections == 0 || sections > 256) {
        fprintf(stderr, "bad section count\n");
        return -1;
    }
    for (si = 0; si < sections; si++) {
        uint64_t sec_off;
        uint32_t length, word_off;
        int match;
        uint32_t ei;
        uint64_t ent;

        if (fw_mul_u64(si, 40, &sec_off) != 0 || fw_add_u64(sec_off, 16, &sec_off) != 0
            || sec_off > len || len - sec_off < 40) {
            fprintf(stderr, "section out of range\n");
            return -1;
        }
        match = field_eq(buf, len, (size_t)sec_off, section);
        if (match < 0) {
            fprintf(stderr, "bad section name\n");
            return -1;
        }
        if (fw_u32(buf, len, (size_t)sec_off + 32, &length) != 0
            || fw_u32(buf, len, (size_t)sec_off + 36, &word_off) != 0) {
            return -1;
        }
        if (length > 4096) {
            fprintf(stderr, "bad entry count\n");
            return -1;
        }
        if (fw_mul_u64(word_off, 4, &ent) != 0 || ent > len) {
            fprintf(stderr, "entry table out of range\n");
            return -1;
        }
        for (ei = 0; ei < length; ei++) {
            uint64_t eoff;
            uint32_t val_word, pattern, nwords;
            uint64_t val_off, nbytes;
            int key_match;
            size_t slen;

            if (fw_mul_u64(ei, 40, &eoff) != 0 || fw_add_u64(ent, eoff, &eoff) != 0
                || eoff > len || len - eoff < 40) {
                fprintf(stderr, "entry out of range\n");
                return -1;
            }
            if (!match) {
                continue;
            }
            key_match = field_eq(buf, len, (size_t)eoff, key);
            if (key_match < 0) {
                fprintf(stderr, "bad entry name\n");
                return -1;
            }
            if (!key_match) {
                continue;
            }
            if (fw_u32(buf, len, (size_t)eoff + 32, &val_word) != 0
                || fw_u32(buf, len, (size_t)eoff + 36, &pattern) != 0) {
                return -1;
            }
            if ((pattern >> 16) != 2) {
                fprintf(stderr, "value is not a string\n");
                return -1;
            }
            nwords = pattern & 0xffffu;
            if (nwords == 0 || nwords > 1024) {
                fprintf(stderr, "bad string length\n");
                return -1;
            }
            if (fw_mul_u64(val_word, 4, &val_off) != 0
                || fw_mul_u64(nwords, 4, &nbytes) != 0
                || fw_add_u64(val_off, nbytes, &nbytes) != 0
                || nbytes > len || val_off > len) {
                fprintf(stderr, "string out of range\n");
                return -1;
            }
            nbytes = nwords * 4ull;
            for (slen = 0; slen < nwords * 4ull; slen++) {
                if (buf[val_off + slen] == 0) {
                    break;
                }
            }
            if (slen == nwords * 4ull) {
                fprintf(stderr, "string is not terminated\n");
                return -1;
            }
            if (slen >= cap) {
                fprintf(stderr, "bad string length\n");
                return -1;
            }
            memcpy(out, buf + val_off, slen);
            out[slen] = '\0';
            if (n) {
                *n = slen;
            }
            return 0;
        }
    }
    fprintf(stderr, "key not found\n");
    return -1;
}

int fw_cmd_scriptbin(const char *path, const char *section, const char *key)
{
    unsigned char *buf = NULL;
    char value[4096];
    size_t len = 0;
    size_t n = 0;

    if (!section || !section[0] || !key || !key[0]) {
        fprintf(stderr, "missing section or key\n");
        return 1;
    }
    if (fw_slurp(path, &buf, &len, SCRIPT_CAP) != 0) {
        return 1;
    }
    if (fw_script_lookup(buf, len, section, key, value, sizeof value, &n) != 0) {
        free(buf);
        return 1;
    }
    free(buf);
    if (fwrite(value, 1, n, stdout) != n || fputc('\n', stdout) == EOF) {
        fprintf(stderr, "write failed\n");
        return 1;
    }
    return 0;
}
