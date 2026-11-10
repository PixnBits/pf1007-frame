#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "pubkey.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/platform_util.h"

struct pf_upd_key {
    mbedtls_pk_context pk;
    int usable;
    int placeholder;
};

static int has_marker(const unsigned char *b, size_t n) {
    const char *m = PF_UPD_KEY_PLACEHOLDER;
    size_t ml = sizeof PF_UPD_KEY_PLACEHOLDER - 1;
    size_t i;
    if (n < ml) return 0;
    for (i = 0; i + ml <= n; i++) {
        if (memcmp(b + i, m, ml) == 0) return 1;
    }
    return 0;
}

int pf_upd_key_load(const char *path, pf_upd_key **out) {
    unsigned char buf[4097];
    pf_upd_key *k;
    struct stat st;
    size_t got = 0;
    int fd;
    if (out) *out = NULL;
    if (!out || !path || !path[0]) return PF_UPD_NOKEY;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return errno == ENOENT ? PF_UPD_NOFILE : PF_UPD_NOKEY;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (uint64_t)st.st_size > 4096) {
        close(fd);
        return PF_UPD_NOKEY;
    }
    while (got < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + got, (size_t)st.st_size - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            mbedtls_platform_zeroize(buf, sizeof buf);
            return PF_UPD_NOKEY;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)st.st_size) {
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    buf[got] = 0;
    k = (pf_upd_key *)calloc(1, sizeof *k);
    if (!k) {
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    mbedtls_pk_init(&k->pk);
    if (has_marker(buf, got)) {
        k->placeholder = 1;
        k->usable = 0;
        mbedtls_platform_zeroize(buf, sizeof buf);
        *out = k;
        return PF_UPD_OK;
    }
    if (mbedtls_pk_parse_public_key(&k->pk, buf, got + 1) != 0) {
        mbedtls_pk_free(&k->pk);
        free(k);
        mbedtls_platform_zeroize(buf, sizeof buf);
        return PF_UPD_NOKEY;
    }
    mbedtls_platform_zeroize(buf, sizeof buf);
    k->usable = 1;
    *out = k;
    return PF_UPD_OK;
}

int pf_upd_key_usable(const pf_upd_key *k) {
    return k && k->usable && !k->placeholder;
}

int pf_upd_key_placeholder(const pf_upd_key *k) {
    return k && k->placeholder;
}

void pf_upd_key_free(pf_upd_key *k) {
    if (!k) return;
    mbedtls_pk_free(&k->pk);
    free(k);
}

int pf_upd_sig_ok(const pf_upd_key *key, const unsigned char hash[32], const void *sig,
                  size_t sig_len) {
    int rc = -1;
    if (!pf_upd_key_usable(key) || !hash || !sig || sig_len == 0 || sig_len > PF_UPD_SIG_MAX)
        return 0;
    /* mutation-anchor: upd-sig-verify */
    rc = mbedtls_pk_verify((mbedtls_pk_context *)&key->pk, MBEDTLS_MD_SHA256, hash, 32,
                           (const unsigned char *)sig, sig_len);
    /* mutation-anchor: upd-sig-verify-end */
    return rc == 0;
}
