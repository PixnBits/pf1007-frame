#include "src/update/manifest.h"
#include "src/update/pubkey.h"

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

static int parse_u64(const char *s, uint64_t *out) {
    uint64_t v = 0;
    const char *p;
    if (!s || !s[0] || !out) return -1;
    if (s[0] == '0' && s[1] != '\0') return -1;
    for (p = s; *p; p++) {
        unsigned d;
        if (*p < '0' || *p > '9') return -1;
        d = (unsigned)(*p - '0');
        if (v > PF_UPD_ISSUED_MAX / 10ull ||
            (v == PF_UPD_ISSUED_MAX / 10ull && (uint64_t)d > PF_UPD_ISSUED_MAX % 10ull))
            return -1;
        v = v * 10ull + d;
    }
    *out = v;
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

static int check_keyset(int argc, char **argv) {
    pf_upd_keyset *ks = NULL;
    unsigned char text[PF_UPD_KEYSET_MAX + 1];
    unsigned char sig[PF_UPD_SIG_MAX + 1];
    size_t tn = 0, sn = 0;
    int rc;
    int err;
    if (argc != 5) {
        fprintf(stderr, "usage: verify_main --keyset <pub.pem> <keyset.txt> <sig>\n");
        return 2;
    }
    rc = pf_upd_keyset_load(argv[2], &ks);
    if (rc != 0) {
        printf("%s\n", pf_upd_err_str(rc));
        return 1;
    }
    if (slurp(argv[3], text, PF_UPD_KEYSET_MAX, &tn) != 0 ||
        slurp(argv[4], sig, PF_UPD_SIG_MAX, &sn) != 0) {
        pf_upd_keyset_free(ks);
        printf("%s\n", pf_upd_err_str(PF_UPD_NOFILE));
        return 1;
    }
    err = pf_upd_keyset_object_ok(ks, text, tn, sig, sn, NULL);
    printf("%s\n", pf_upd_err_str(err));
    pf_upd_keyset_free(ks);
    return err == PF_UPD_OK ? 0 : 1;
}

int main(int argc, char **argv) {
    pf_upd_keyset *ks = NULL;
    pf_upd_decide dec;
    pf_upd_manifest manifest;
    unsigned char mbuf[PF_UPD_MANIFEST_MAX + 1];
    unsigned char sbuf[PF_UPD_SIG_MAX + 1];
    size_t mlen = 0;
    size_t slen = 0;
    int rc;
    int err;
    char slot;

    if (argc >= 2 && strcmp(argv[1], "--keyset") == 0) return check_keyset(argc, argv);
    if (argc != 8 && argc != 9) {
        fprintf(stderr, "usage: verify_main <pub.pem> <manifest> <sig> <slot> "
                        "<running> <floor> <bad> [issued_at]\n");
        return 2;
    }
    if (!argv[4] || argv[4][0] == 0 || argv[4][1] != 0 || (argv[4][0] != 'a' && argv[4][0] != 'b')) {
        fprintf(stderr, "slot must be a or b\n");
        return 2;
    }
    slot = argv[4][0];
    memset(&dec, 0, sizeof dec);
    if (parse_u32(argv[5], &dec.running_build) != 0 || parse_u32(argv[6], &dec.floor) != 0 ||
        parse_u32(argv[7], &dec.bad_build) != 0) {
        fprintf(stderr, "running, floor, and bad must be canonical decimals\n");
        return 2;
    }
    if (argc == 9 && parse_u64(argv[8], &dec.issued_at) != 0) {
        fprintf(stderr, "issued_at must be a canonical decimal\n");
        return 2;
    }
    rc = pf_upd_keyset_load(argv[1], &ks);
    if (rc != 0) {
        printf("%s\n", pf_upd_err_str(rc));
        return 1;
    }
    if (slurp(argv[2], mbuf, PF_UPD_MANIFEST_MAX, &mlen) != 0 ||
        slurp(argv[3], sbuf, PF_UPD_SIG_MAX, &slen) != 0) {
        pf_upd_keyset_free(ks);
        printf("%s\n", pf_upd_err_str(PF_UPD_NOFILE));
        return 1;
    }
    err = pf_upd_manifest_check_set(ks, mbuf, mlen, sbuf, slen, slot, &dec, &manifest);
    printf("%s\n", pf_upd_err_str(err));
    pf_upd_keyset_free(ks);
    return err == PF_UPD_OK ? 0 : 1;
}
