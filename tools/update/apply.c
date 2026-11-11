#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "apply.h"

#include "src/update/manifest.h"
#include "src/update/pubkey.h"
#include "src/update/state.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "mbedtls/sha256.h"

#ifdef PF_TARGET_FRAME
#define APPLY_FAULT(cfg, step) (((void)(cfg)), ((void)(step)), 0)
#else
#define APPLY_FAULT(cfg, step) ((cfg)->fault && (cfg)->fault((cfg)->fault_ctx, (step)))
#endif

static const char *k_names[3] = {
    "zImage",
    "sun8i-a33-pf1007-emmc.dtb",
    "uInitrd"
};

enum { SLACK = 8 * 1024 * 1024 };

static int join2(char *dst, size_t n, const char *a, const char *b) {
    int k;
    if (!a || !a[0] || !b || !b[0] || strchr(b, '/')) return -1;
    k = snprintf(dst, n, "%s/%s", a, b);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

static int parent_of(const char *path, char *out, size_t n) {
    const char *sl;
    size_t len;
    if (!path) return -1;
    sl = strrchr(path, '/');
    if (!sl || sl == path) return -1;
    len = (size_t)(sl - path);
    if (len + 1 > n) return -1;
    memcpy(out, path, len);
    out[len] = 0;
    return 0;
}

static int fsync_fd(int fd) { return fsync(fd) == 0 ? 0 : -1; }

static int fsync_dirfd(int dfd) { return fsync(dfd) == 0 ? 0 : -1; }

static int write_full(int fd, const void *data, size_t n) {
    const char *p = (const char *)data;
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, p + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

static int read_fd_all(int fd, unsigned char *buf, size_t cap, size_t *n) {
    size_t got = 0;
    while (got < cap) {
        ssize_t r = read(fd, buf + got, cap - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    if (got == cap) {
        unsigned char extra;
        ssize_t r = read(fd, &extra, 1);
        if (r > 0) return -1;
        if (r < 0 && errno != EINTR) return -1;
    }
    *n = got;
    return 0;
}

static int is_reg(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return 0;
    return S_ISREG(st.st_mode);
}

static int read_reg(const char *path, unsigned char *buf, size_t cap, size_t *n) {
    struct stat st;
    int fd;
    *n = 0;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        (uint64_t)st.st_size > (uint64_t)cap) {
        close(fd);
        return -1;
    }
    if (read_fd_all(fd, buf, (size_t)st.st_size, n) != 0 || *n != (size_t)st.st_size) {
        close(fd);
        return -1;
    }
    close(fd);
    return 0;
}

static void hex32(const unsigned char d[32], char out[65]) {
    static const char *h = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[i * 2] = h[d[i] >> 4];
        out[i * 2 + 1] = h[d[i] & 15];
    }
    out[64] = 0;
}

static int hex_byte(const char *p, unsigned char *o) {
    int i, v = 0;
    for (i = 0; i < 2; i++) {
        char c = p[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return -1;
        v = (v << 4) | d;
    }
    *o = (unsigned char)v;
    return 0;
}

static int sha_fd(int fd, unsigned char out[32], uint64_t *nbytes) {
    mbedtls_sha256_context ctx;
    unsigned char buf[8192];
    uint64_t n = 0;
    int rc = -1;
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) goto out;
    for (;;) {
        ssize_t r = read(fd, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR) continue;
            goto out;
        }
        if (r == 0) break;
        if (mbedtls_sha256_update(&ctx, buf, (size_t)r) != 0) goto out;
        n += (uint64_t)r;
    }
    if (mbedtls_sha256_finish(&ctx, out) != 0) goto out;
    if (nbytes) *nbytes = n;
    rc = 0;
out:
    mbedtls_sha256_free(&ctx);
    return rc;
}

static int sha_file(const char *path, unsigned char out[32], uint64_t *nbytes) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    int rc;
    if (fd < 0) return -1;
    rc = sha_fd(fd, out, nbytes);
    close(fd);
    return rc;
}

static int copy_hash(int src, int dst, unsigned char dig[32], uint64_t *nbytes) {
    mbedtls_sha256_context ctx;
    unsigned char buf[8192];
    uint64_t n = 0;
    int rc = -1;
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) goto out;
    for (;;) {
        ssize_t r = read(src, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR) continue;
            goto out;
        }
        if (r == 0) break;
        if (mbedtls_sha256_update(&ctx, buf, (size_t)r) != 0) goto out;
        if (write_full(dst, buf, (size_t)r) != 0) goto out;
        n += (uint64_t)r;
    }
    if (mbedtls_sha256_finish(&ctx, dig) != 0) goto out;
    *nbytes = n;
    rc = 0;
out:
    mbedtls_sha256_free(&ctx);
    return rc;
}

static void drop_caches(const char *path) {
    int fd;
    ssize_t w;
    if (!path || !path[0]) path = "/proc/sys/vm/drop_caches";
    fd = open(path, O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return;
    w = write(fd, "3\n", 2);
    (void)w;
    close(fd);
}

static void unlink_at(int dfd, const char *name) {
    if (unlinkat(dfd, name, 0) != 0) return;
}

static int write_at(int dfd, const char *name, const void *data, size_t n) {
    int fd = openat(dfd, name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) return -1;
    if (write_full(fd, data, n) != 0 || fsync_fd(fd) != 0) {
        close(fd);
        return -1;
    }
    return close(fd) == 0 ? 0 : -1;
}

static void wipe_staged(const char *staged) {
    static const char *names[] = {
        "READY", "INSTALL", "update-manifest.txt", "update-manifest.sig",
        "update-keyset.txt", "update-keyset.sig",
        "zImage", "sun8i-a33-pf1007-emmc.dtb", "uInitrd", NULL
    };
    int dfd, i;
    dfd = open(staged, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) return;
    for (i = 0; names[i]; i++) unlinkat(dfd, names[i], 0);
    close(dfd);
    rmdir(staged);
}

static int write_result(const char *update_dir, int rc) {
    char line[32];
    int n;
    const char *name = pf_upd_apply_name(rc);
    if (!update_dir || !update_dir[0]) return -1;
    n = snprintf(line, sizeof line, "%s\n", name);
    if (n < 0 || (size_t)n >= sizeof line) return -1;
    return pf_upd_write_atomic(update_dir, "apply.result", line, (size_t)n);
}

static int parse_sums(const unsigned char *text, size_t n, unsigned char digs[3][32]) {
    size_t off = 0;
    int i, b;
    for (i = 0; i < 3; i++) {
        size_t namelen = strlen(k_names[i]);
        size_t line = 64 + 2 + namelen;
        if (off + line + 1 > n) return -1;
        for (b = 0; b < 32; b++) {
            if (hex_byte((const char *)text + off + b * 2, &digs[i][b]) != 0) return -1;
        }
        if (text[off + 64] != ' ' || text[off + 65] != ' ') return -1;
        if (memcmp(text + off + 66, k_names[i], namelen) != 0) return -1;
        if (text[off + line] != '\n') return -1;
        off += line + 1;
    }
    return off == n ? 0 : -1;
}

static int hex_line_ok(const unsigned char *buf, size_t n) {
    size_t i;
    if (n != 65 || buf[64] != '\n') return 0;
    for (i = 0; i < 64; i++) {
        char c = (char)buf[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static int slot_dir(char *dst, size_t n, const char *p1, char slot) {
    int k = snprintf(dst, n, "%s/slot-%c", p1, slot);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

static int active_ok(const char *dir) {
    unsigned char sums[512];
    unsigned char digs[3][32];
    unsigned char filedig[32];
    unsigned char comp[80];
    char path[512];
    size_t n = 0, cn = 0;
    uint64_t nbytes = 0;
    int i;
    if (join2(path, sizeof path, dir, "SHA256SUMS") != 0) return -1;
    if (read_reg(path, sums, sizeof sums, &n) != 0) return -1;
    if (parse_sums(sums, n, digs) != 0) return -1;
    for (i = 0; i < 3; i++) {
        if (join2(path, sizeof path, dir, k_names[i]) != 0) return -1;
        if (!is_reg(path) || sha_file(path, filedig, &nbytes) != 0) return -1;
        if (memcmp(filedig, digs[i], 32) != 0) return -1;
    }
    if (join2(path, sizeof path, dir, "COMPLETE") != 0) return -1;
    if (read_reg(path, comp, sizeof comp, &cn) != 0 || !hex_line_ok(comp, cn)) return -1;
    return 0;
}

static int bump_attempts(const char *update_dir, const char *floor_dir, const unsigned char sha[32]) {
    pf_upd_state_paths p;
    pf_upd_state st;
    memset(&p, 0, sizeof p);
    p.update_dir = update_dir;
    p.floor_dir = floor_dir;
    p.build_file = NULL;
    if (pf_upd_state_load(&p, &st) != 0) return -1;
    if (!st.have_attempts_sha || memcmp(st.attempts_sha, sha, 32) != 0) {
        st.apply_attempts = 0;
        memcpy(st.attempts_sha, sha, 32);
        st.have_attempts_sha = 1;
    }
    if (st.apply_attempts >= 1000000) return -1;
    st.apply_attempts++;
    return pf_upd_state_save(&p, &st);
}

static char read_cmdline_slot(const char *path) {
    char buf[512];
    char slot = 0;
    int fd, n = 0, i;
    if (!path || !path[0]) return 0;
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return 0;
    for (;;) {
        ssize_t r = read(fd, buf + n, sizeof buf - 1 - (size_t)n);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return 0;
        }
        if (r == 0) break;
        n += (int)r;
        if ((size_t)n >= sizeof buf - 1) break;
    }
    close(fd);
    buf[n] = 0;
    for (i = 0; i + 9 <= n; i++) {
        if ((i == 0 || buf[i - 1] == ' ' || buf[i - 1] == '\n' || buf[i - 1] == '\t') &&
            memcmp(buf + i, "pf_slot=", 8) == 0) {
            char c = buf[i + 8];
            char end = (i + 9 < n) ? buf[i + 9] : 0;
            if ((c == 'a' || c == 'b') && (end == 0 || end == ' ' || end == '\n' || end == '\t'))
                slot = c;
            break;
        }
    }
    return slot;
}

/* The rolled-back boot has no copy of the failed build number. Write it
   before the env flip. tmp + fsync + rename + directory fsync. */
static int pending_dest(const pf_upd_apply_cfg *cfg, char *out, size_t n) {
    size_t len;
    int k;
    if (cfg->pending_path && cfg->pending_path[0]) {
        len = strlen(cfg->pending_path);
        if (len + 1 > n) return -1;
        memcpy(out, cfg->pending_path, len + 1);
        return 0;
    }
    k = snprintf(out, n, "%s/pending_build", cfg->floor_dir);
    if (k < 0 || (size_t)k >= n) return -1;
    return 0;
}

static int write_pending(const char *path, uint32_t build) {
    char dir[512];
    char line[16];
    const char *base;
    int ln;
    ln = snprintf(line, sizeof line, "%u\n", build);
    if (ln < 0 || (size_t)ln >= sizeof line) return -1;
    if (parent_of(path, dir, sizeof dir) != 0) return -1;
    base = strrchr(path, '/');
    if (!base || !base[1] || strchr(base + 1, '/')) return -1;
    return pf_upd_write_atomic(dir, base + 1, line, (size_t)ln);
}

static int write_pending_issued(const pf_upd_apply_cfg *cfg, uint64_t issued) {
    char pend[512], dir[512], line[32];
    int ln;
    if (pending_dest(cfg, pend, sizeof pend) != 0) return -1;
    if (parent_of(pend, dir, sizeof dir) != 0) return -1;
    ln = snprintf(line, sizeof line, "%llu\n", (unsigned long long)issued);
    if (ln < 0 || (size_t)ln >= sizeof line) return -1;
    return pf_upd_write_atomic(dir, "pending_issued_at", line, (size_t)ln);
}

static int space_ok(const pf_upd_apply_cfg *cfg, const pf_upd_manifest *man) {
    uint64_t need = (uint64_t)SLACK;
    uint64_t freeb = 0;
    int i;
    for (i = 0; i < 3; i++) {
        if (need + man->file[i].size < need) return PF_UPA_SPACE;
        need += man->file[i].size;
    }
#ifndef PF_TARGET_FRAME
    if (cfg->space_free) {
        if (cfg->space_free(cfg->space_ctx, &freeb) != 0) return PF_UPA_IO;
        return freeb < need ? PF_UPA_SPACE : PF_UPA_OK;
    }
#else
    (void)cfg;
#endif
    {
        struct statvfs sv;
        if (statvfs(cfg->p1_dir, &sv) != 0 || sv.f_frsize == 0) return PF_UPA_IO;
        if ((uint64_t)sv.f_bavail > UINT64_MAX / (uint64_t)sv.f_frsize) return PF_UPA_IO;
        freeb = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
        return freeb < need ? PF_UPA_SPACE : PF_UPA_OK;
    }
}

const char *pf_upd_apply_name(int rc) {
    switch (rc) {
    case PF_UPA_OK: return "OK";
    case PF_UPA_USAGE: return "USAGE";
    case PF_UPA_NOTROOT: return "NOTROOT";
    case PF_UPA_VERIFY: return "VERIFY";
    case PF_UPA_ENV: return "ENV";
    case PF_UPA_ACTIVE: return "ACTIVE";
    case PF_UPA_SPACE: return "SPACE";
    case PF_UPA_IO: return "IO";
    case PF_UPA_ATTEMPTS: return "ATTEMPTS";
    case PF_UPA_READBACK: return "READBACK";
    case PF_UPA_BUSY: return "BUSY";
    case PF_UPA_KILLED: return "KILLED";
    case PF_UPA_NOSLOT: return "NOSLOT";
    default: return "IO";
    }
}

int pf_upd_apply(const pf_upd_apply_cfg *cfg) {
    char update_dir[512], active_path[512], target_path[512];
    char install[512], ready[512], man_path[512], sig_path[512], staged_file[512];
    unsigned char man_buf[PF_UPD_MANIFEST_MAX];
    unsigned char sig_buf[PF_UPD_SIG_MAX];
    unsigned char man_sha[32];
    unsigned char wrote[3][32];
    char slot_txt[8], up_txt[8], target_txt[2];
    pf_upd_state_paths sp;
    pf_upd_state st;
    pf_upd_decide dec;
    pf_upd_manifest man;
    pf_upd_keyset *ks = NULL;
    pf_upd_keyset *next = NULL;
    unsigned char ks_buf[PF_UPD_KEYSET_MAX];
    unsigned char ks_sig[PF_UPD_SIG_MAX];
    size_t man_n = 0, sig_n = 0, ks_n = 0, ks_sig_n = 0;
    int dfd = -1;
    int rc = PF_UPA_IO;
    int silent = 0;
    int attempts = 0;
    int i;
    char active, target, env_slot;

    if (!cfg || !cfg->p1_dir || !cfg->staged_dir || !cfg->floor_dir || !cfg->pubkey_path) {
        return PF_UPA_IO;
    }
    if (parent_of(cfg->staged_dir, update_dir, sizeof update_dir) != 0) return PF_UPA_IO;
    active = cfg->slot;
    if (active == 0) active = read_cmdline_slot(cfg->cmdline_path);
    if (APPLY_FAULT(cfg, 0)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    if (join2(install, sizeof install, cfg->staged_dir, "INSTALL") != 0 ||
        join2(ready, sizeof ready, cfg->staged_dir, "READY") != 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    if (!is_reg(install) || !is_reg(ready)) {
        silent = 1;
        rc = PF_UPA_OK;
        goto out;
    }
    if (active != 'a' && active != 'b') {
        rc = PF_UPA_NOSLOT;
        goto out;
    }
    target = (active == 'a') ? 'b' : 'a';

    if (APPLY_FAULT(cfg, 1)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    if (join2(man_path, sizeof man_path, cfg->staged_dir, "update-manifest.txt") != 0 ||
        join2(sig_path, sizeof sig_path, cfg->staged_dir, "update-manifest.sig") != 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    if (read_reg(man_path, man_buf, sizeof man_buf, &man_n) != 0 || man_n == 0) {
        rc = PF_UPA_VERIFY;
        goto out;
    }
    if (read_reg(sig_path, sig_buf, sizeof sig_buf, &sig_n) != 0 || sig_n == 0 || sig_n > PF_UPD_SIG_MAX) {
        rc = PF_UPA_VERIFY;
        goto out;
    }
    if (mbedtls_sha256(man_buf, man_n, man_sha, 0) != 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    rc = pf_upd_keyset_load_effective(cfg->pubkey_path, cfg->floor_dir, &ks);
    if (rc != PF_UPD_OK || !ks || !pf_upd_keyset_usable(ks)) {
        rc = PF_UPA_VERIFY;
        goto out;
    }
    memset(&sp, 0, sizeof sp);
    sp.update_dir = update_dir;
    sp.floor_dir = cfg->floor_dir;
    sp.build_file = cfg->running_build_set ? NULL : cfg->build_file;
    if (pf_upd_state_load(&sp, &st) != 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    /* mutation-anchor: attempts-keyed-by-manifest */
    if (!st.have_attempts_sha || memcmp(st.attempts_sha, man_sha, 32) != 0)
        attempts = 0;
    else
        attempts = st.apply_attempts;
    /* mutation-anchor: attempts-keyed-by-manifest-end */
    if (attempts >= 2) {
        wipe_staged(cfg->staged_dir);
        rc = PF_UPA_ATTEMPTS;
        goto out;
    }
    memset(&dec, 0, sizeof dec);
    dec.running_build = cfg->running_build_set ? cfg->running_build : st.running_build;
    dec.floor = st.floor;
    dec.bad_build = st.bad_build;
    dec.issued_at = st.issued_at;
    {
        pf_upd_manifest peek;
        const pf_upd_keyset *use = ks;
        int need = 0;
        memset(&peek, 0, sizeof peek);
        if (pf_upd_manifest_parse(man_buf, man_n, &peek) == 0 && peek.have_keyset &&
            peek.keyset > pf_upd_keyset_number(ks))
            need = 1;
        if (need) {
            char kp[512], spth[512];
            if (join2(kp, sizeof kp, cfg->staged_dir, "update-keyset.txt") != 0 ||
                join2(spth, sizeof spth, cfg->staged_dir, "update-keyset.sig") != 0) {
                rc = PF_UPA_IO;
                goto out;
            }
            if (read_reg(kp, ks_buf, sizeof ks_buf, &ks_n) != 0 || ks_n == 0 ||
                read_reg(spth, ks_sig, sizeof ks_sig, &ks_sig_n) != 0 || ks_sig_n == 0 ||
                ks_sig_n > PF_UPD_SIG_MAX) {
                rc = PF_UPA_VERIFY;
                goto out;
            }
            rc = pf_upd_keyset_object_ok(ks, ks_buf, ks_n, ks_sig, ks_sig_n, &next);
            if (rc != PF_UPD_OK || !next || pf_upd_keyset_number(next) != peek.keyset) {
                rc = PF_UPA_VERIFY;
                goto out;
            }
            use = next;
        }
        rc = pf_upd_manifest_check_set(use, man_buf, man_n, sig_buf, sig_n, target, &dec, &man);
        if (rc != PF_UPD_OK) {
            rc = PF_UPA_VERIFY;
            goto out;
        }
        if (next) {
            rc = pf_upd_keyset_store(cfg->pubkey_path, cfg->floor_dir, ks, ks_buf, ks_n, ks_sig,
                                     ks_sig_n);
            if (rc == PF_UPD_KEYSET || rc == PF_UPD_BADSIG || rc == PF_UPD_PARSE) {
                rc = PF_UPA_VERIFY;
                goto out;
            }
            if (rc != PF_UPD_OK) {
                rc = PF_UPA_IO;
                goto out;
            }
        }
    }
    for (i = 0; i < 3; i++) {
        unsigned char dig[32];
        uint64_t nbytes = 0;
        struct stat stf;
        if (join2(staged_file, sizeof staged_file, cfg->staged_dir, k_names[i]) != 0) {
            rc = PF_UPA_IO;
            goto out;
        }
        if (lstat(staged_file, &stf) != 0 || !S_ISREG(stf.st_mode)) {
            rc = PF_UPA_VERIFY;
            goto out;
        }
        if (sha_file(staged_file, dig, &nbytes) != 0 || !pf_upd_file_match(&man, i, dig, nbytes)) {
            rc = PF_UPA_VERIFY;
            goto out;
        }
    }

    if (APPLY_FAULT(cfg, 2)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    target = (active == 'a') ? 'b' : 'a';
    /* mutation-anchor: apply-target-not-active */
    if (target == active) {
        rc = PF_UPA_ENV;
        goto out;
    }
    /* mutation-anchor: apply-target-not-active-end */
    if (!cfg->env.get) {
        rc = PF_UPA_ENV;
        goto out;
    }
    if (cfg->env.get(cfg->env.ctx, "boot_slot", slot_txt, sizeof slot_txt) != 0 ||
        cfg->env.get(cfg->env.ctx, "upgrade_available", up_txt, sizeof up_txt) != 0) {
        rc = PF_UPA_ENV;
        goto out;
    }
    env_slot = (slot_txt[0] == 'a' || slot_txt[0] == 'b') && slot_txt[1] == 0 ? slot_txt[0] : 0;
    if (strcmp(up_txt, "1") == 0 && env_slot == target) {
        wipe_staged(cfg->staged_dir);
        rc = PF_UPA_OK;
        goto out;
    }
    if (strcmp(up_txt, "1") == 0) {
        rc = PF_UPA_BUSY;
        goto out;
    }
    if (env_slot != active) {
        rc = PF_UPA_ENV;
        goto out;
    }

    if (APPLY_FAULT(cfg, 3)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    if (slot_dir(active_path, sizeof active_path, cfg->p1_dir, active) != 0 ||
        active_ok(active_path) != 0) {
        rc = PF_UPA_ACTIVE;
        goto out;
    }

    if (APPLY_FAULT(cfg, 4)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    rc = space_ok(cfg, &man);
    if (rc != PF_UPA_OK) goto out;

    if (APPLY_FAULT(cfg, 5)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    if (bump_attempts(update_dir, cfg->floor_dir, man_sha) != 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    if (slot_dir(target_path, sizeof target_path, cfg->p1_dir, target) != 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    dfd = open(target_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) {
        rc = PF_UPA_IO;
        goto out;
    }
    unlink_at(dfd, "COMPLETE");
    unlink_at(dfd, "SHA256SUMS");
    for (i = 0; i < 3; i++) {
        int sfd = -1, nfd = -1;
        char neu[80];
        unsigned char dig[32], rb[32];
        uint64_t nbytes = 0, rb_n = 0;
        int bad = 0;
        int kn = snprintf(neu, sizeof neu, "%s.new", k_names[i]);
        if (kn < 0 || (size_t)kn >= sizeof neu) {
            rc = PF_UPA_IO;
            goto out;
        }
        unlink_at(dfd, k_names[i]);
        unlink_at(dfd, neu);
        if (join2(staged_file, sizeof staged_file, cfg->staged_dir, k_names[i]) != 0) {
            rc = PF_UPA_IO;
            goto out;
        }
        sfd = open(staged_file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (sfd < 0) {
            rc = PF_UPA_VERIFY;
            goto out;
        }
        nfd = openat(dfd, neu, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (nfd < 0 || copy_hash(sfd, nfd, dig, &nbytes) != 0 || fsync_fd(nfd) != 0) {
            if (sfd >= 0) close(sfd);
            if (nfd >= 0) close(nfd);
            rc = PF_UPA_IO;
            goto out;
        }
        close(sfd);
        close(nfd);
        if (!pf_upd_file_match(&man, i, dig, nbytes)) {
            rc = PF_UPA_VERIFY;
            goto out;
        }
        memcpy(wrote[i], dig, 32);
        drop_caches(cfg->drop_caches_path);
        if (APPLY_FAULT(cfg, 100 + i)) {
            rc = PF_UPA_KILLED;
            goto out;
        }
        nfd = openat(dfd, neu, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (nfd < 0 || sha_fd(nfd, rb, &rb_n) != 0) {
            if (nfd >= 0) close(nfd);
            rc = PF_UPA_IO;
            goto out;
        }
        close(nfd);
        /* mutation-anchor: apply-readback */
        if (rb_n != nbytes || memcmp(rb, dig, 32) != 0) bad = 1;
        /* mutation-anchor: apply-readback-end */
        if (bad) {
            rc = PF_UPA_READBACK;
            goto out;
        }
        if (renameat(dfd, neu, dfd, k_names[i]) != 0 || fsync_dirfd(dfd) != 0) {
            rc = PF_UPA_IO;
            goto out;
        }
    }

    if (APPLY_FAULT(cfg, 6)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    {
        char sums[512];
        size_t sn = 0;
        for (i = 0; i < 3; i++) {
            char hex[65];
            int kn;
            hex32(wrote[i], hex);
            kn = snprintf(sums + sn, sizeof sums - sn, "%s  %s\n", hex, k_names[i]);
            if (kn < 0 || (size_t)kn >= sizeof sums - sn) {
                rc = PF_UPA_IO;
                goto out;
            }
            sn += (size_t)kn;
        }
        if (write_at(dfd, "SHA256SUMS", sums, sn) != 0 || fsync_dirfd(dfd) != 0) {
            rc = PF_UPA_IO;
            goto out;
        }
    }

    if (APPLY_FAULT(cfg, 7)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    {
        char line[66];
        int wr;
        hex32(man_sha, line);
        line[64] = '\n';
        line[65] = 0;
        /* mutation-anchor: apply-complete-last */
        wr = write_at(dfd, "COMPLETE", line, 65);
        /* mutation-anchor: apply-complete-last-end */
        if (wr != 0 || fsync_dirfd(dfd) != 0) {
            rc = PF_UPA_IO;
            goto out;
        }
    }

    {
        char pend[512];
        if (pending_dest(cfg, pend, sizeof pend) != 0 ||
            write_pending(pend, man.build) != 0 ||
            write_pending_issued(cfg, man.issued_at) != 0) {
            rc = PF_UPA_IO;
            goto out;
        }
    }

    if (APPLY_FAULT(cfg, 8)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    target_txt[0] = target;
    target_txt[1] = 0;
    if (!cfg->env.set3) {
        rc = PF_UPA_ENV;
        goto out;
    }
    {
        int er;
        /* mutation-anchor: apply-env-flip-last */
        er = cfg->env.set3(cfg->env.ctx, target_txt, "0", "1");
        /* mutation-anchor: apply-env-flip-last-end */
        if (er != 0) {
            rc = PF_UPA_ENV;
            goto out;
        }
    }

    if (APPLY_FAULT(cfg, 9)) {
        rc = PF_UPA_KILLED;
        goto out;
    }
    /* pending_build is a sibling of staged/, not a member of it. */
    wipe_staged(cfg->staged_dir);
    sync();
    rc = PF_UPA_OK;

out:
    pf_upd_keyset_free(ks);
    pf_upd_keyset_free(next);
    if (dfd >= 0) close(dfd);
    if (!silent) write_result(update_dir, rc);
    return rc;
}
