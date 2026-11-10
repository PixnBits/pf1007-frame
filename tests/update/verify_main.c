#include "src/update/manifest.h"
#include "src/update/pubkey.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Host check for tools/release/sign.sh. Prints pf_upd_err_str and exits 0
   only on PF_UPD_OK. */
static int parse_u32(const char *s, uint32_t *out) {
    unsigned long v = 0;
    const char *p;
    if (!s || !s[0] || !out) return -1;
    if (s[0] == '0' && s[1] != '\0') return -1;
    for (p = s; *p; p++) {
        if (*p < '0' || *p > '9') return -1;
        if (v > 4294967295ul / 10ul) return -1;
        v = v * 10ul + (unsigned long)(*p - '0');
        if (v > 4294967295ul) return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

/* Reads at most cap bytes. *len is cap + 1 when the file is longer, so the
   checker can refuse an oversized manifest or signature without a huge buffer. */
static int slurp(const char *path, unsigned char *buf, size_t cap, size_t *len) {
    FILE *fp;
    size_t n;
    int extra;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    n = fread(buf, 1, cap, fp);
    if (ferror(fp)) {
        fclose(fp);
        return -1;
    }
    extra = 0;
    if (n == cap) {
        int c = fgetc(fp);
        if (c != EOF) extra = 1;
    }
    if (fclose(fp) != 0) return -1;
    *len = extra ? cap + 1 : n;
    return 0;
}

int main(int argc, char **argv) {
    pf_upd_key *key = NULL;
    pf_upd_decide dec;
    pf_upd_manifest manifest;
    unsigned char mbuf[PF_UPD_MANIFEST_MAX + 1];
    unsigned char sbuf[PF_UPD_SIG_MAX + 1];
    size_t mlen = 0;
    size_t slen = 0;
    int rc;
    int err;

    if (argc != 7) {
        fprintf(stderr,
                "usage: verify_main <pub.pem> <manifest> <sig> <running> <floor> <bad>\n");
        return 2;
    }
    memset(&dec, 0, sizeof dec);
    if (parse_u32(argv[4], &dec.running_build) != 0 || parse_u32(argv[5], &dec.floor) != 0 ||
        parse_u32(argv[6], &dec.bad_build) != 0) {
        fprintf(stderr, "running, floor, and bad must be canonical decimals\n");
        return 2;
    }
    rc = pf_upd_key_load(argv[1], &key);
    if (rc != 0) {
        printf("%s\n", pf_upd_err_str(rc));
        return 1;
    }
    if (slurp(argv[2], mbuf, PF_UPD_MANIFEST_MAX, &mlen) != 0 ||
        slurp(argv[3], sbuf, PF_UPD_SIG_MAX, &slen) != 0) {
        pf_upd_key_free(key);
        printf("%s\n", pf_upd_err_str(PF_UPD_NOFILE));
        return 1;
    }
    err = pf_upd_manifest_check(key, mbuf, mlen, sbuf, slen, &dec, &manifest);
    printf("%s\n", pf_upd_err_str(err));
    pf_upd_key_free(key);
    return err == PF_UPD_OK ? 0 : 1;
}
