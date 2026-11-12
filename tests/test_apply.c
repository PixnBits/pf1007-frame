#define _GNU_SOURCE
#include "src/net/clock.h"
#include "tools/update/apply.h"
#include "src/update/pubkey.h"
#include "src/update/state.h"
#include "tests/tmp_sweep.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mbedtls/base64.h"
#include "mbedtls/ecp.h"
#include "mbedtls/md.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "tests/upd_low_s.h"

static int *g_n;
static int *g_fail;
static void apply_fail_hang(int sig);

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static const char *k_leaf[3] = {
    "zImage", "sun8i-a33-pf1007-emmc.dtb", "uInitrd"
};

static int rng_cb(void *ud, unsigned char *buf, size_t n) {
    (void)ud;
    return pf_random(buf, n);
}

static int make_p256(mbedtls_pk_context *pk) {
    const mbedtls_pk_info_t *info;
    mbedtls_ecp_keypair *ec;
    int rc;
    mbedtls_pk_init(pk);
    info = mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY);
    if (!info) return -1;
    rc = mbedtls_pk_setup(pk, info);
    if (rc != 0) return rc;
    ec = mbedtls_pk_ec(*pk);
    if (!ec) return -1;
    return mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, ec, rng_cb, NULL);
}

static int write_file(const char *path, const void *data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < n) {
        ssize_t w = write(fd, (const char *)data + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    return close(fd) == 0 ? 0 : -1;
}

static int read_file(const char *path, unsigned char *dst, size_t cap, size_t *n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < cap) {
        ssize_t r = read(fd, dst + off, cap - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    if (n) *n = off;
    return 0;
}

static int ensure_dir(const char *path) {
    if (mkdir(path, 0700) == 0 || errno == EEXIST) return 0;
    return -1;
}

static int join2(char *dst, size_t n, const char *a, const char *b) {
    int k = snprintf(dst, n, "%s/%s", a, b);
    return (k < 0 || (size_t)k >= n) ? -1 : 0;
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

static int sha_buf(const void *p, size_t n, unsigned char out[32]) {
    return mbedtls_sha256((const unsigned char *)p, n, out, 0);
}

static int sign_slot(mbedtls_pk_context *sk, char slot, const void *msg, size_t n,
                     unsigned char *sig, size_t *sig_len) {
    unsigned char hash[32];
    int rc;
    if (pf_upd_hash_update(slot, msg, n, hash) != 0) return -1;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int write_pem(mbedtls_pk_context *pk, const char *path) {
    unsigned char pem[512];
    if (mbedtls_pk_write_pubkey_pem(pk, pem, sizeof pem) != 0) return -1;
    return write_file(path, pem, strlen((char *)pem));
}

struct fake_env {
    char path[512];
    int cut;
    int calls;
    int flips;
};

static int env_write(struct fake_env *e, const char *slot, const char *count, const char *up) {
    char body[128], tmp[540];
    int k, fd;
    k = snprintf(body, sizeof body, "boot_slot %s\nbootcount %s\nupgrade_available %s\n", slot, count,
                 up);
    if (k < 0 || (size_t)k >= sizeof body) return -1;
    k = snprintf(tmp, sizeof tmp, "%s.tmp", e->path);
    if (k < 0 || (size_t)k >= sizeof tmp) return -1;
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    if (write(fd, body, (size_t)strlen(body)) != (ssize_t)strlen(body)) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    if (fsync(fd) != 0) {
        close(fd);
        unlink(tmp);
        return -1;
    }
    close(fd);
    /* A cut leaves the previous file. The temp is dropped. */
    if (e->cut) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, e->path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static int env_parse(const struct fake_env *e, char *slot, size_t sn, char *count, size_t cn, char *up,
                     size_t un) {
    char buf[128];
    size_t n = 0;
    if (read_file(e->path, (unsigned char *)buf, sizeof buf - 1, &n) != 0) return -1;
    buf[n] = 0;
    if (sscanf(buf, "boot_slot %31s\nbootcount %31s\nupgrade_available %31s\n", slot, count, up) != 3)
        return -1;
    if (strlen(slot) + 1 > sn || strlen(count) + 1 > cn || strlen(up) + 1 > un) return -1;
    return 0;
}

static int env_get(void *ctx, const char *name, char *buf, size_t n) {
    struct fake_env *e = ctx;
    char slot[32], count[32], up[32];
    const char *v;
    if (env_parse(e, slot, sizeof slot, count, sizeof count, up, sizeof up) != 0) return -1;
    if (strcmp(name, "boot_slot") == 0) v = slot;
    else if (strcmp(name, "bootcount") == 0) v = count;
    else if (strcmp(name, "upgrade_available") == 0) v = up;
    else return -1;
    if (strlen(v) + 1 > n) return -1;
    memcpy(buf, v, strlen(v) + 1);
    return 0;
}

static int env_set3(void *ctx, const char *slot, const char *count, const char *up) {
    struct fake_env *e = ctx;
    e->calls++;
    if (env_write(e, slot, count, up) != 0) return -1;
    e->flips++;
    return 0;
}

static int env_init(struct fake_env *e, const char *path, char slot) {
    char s[2] = {slot, 0};
    memset(e, 0, sizeof *e);
    snprintf(e->path, sizeof e->path, "%s", path);
    return env_write(e, s, "0", "0");
}

struct ent {
    char rel[192];
    int is_link;
    unsigned char dig[32];
    char tgt[192];
};

struct bag {
    struct ent e[40];
    int n;
    int bad;
    const char *skip;
    const char *root;
};

static int sha_path(const char *path, unsigned char out[32]) {
    unsigned char buf[4096];
    size_t n = 0;
    if (read_file(path, buf, sizeof buf, &n) != 0) return -1;
    return sha_buf(buf, n, out);
}

static void walk(struct bag *b, const char *rel) {
    char full[512];
    DIR *d;
    struct dirent *de;
    if (rel[0]) {
        if (join2(full, sizeof full, b->root, rel) != 0) {
            b->bad = 1;
            return;
        }
    } else {
        snprintf(full, sizeof full, "%s", b->root);
    }
    d = opendir(full);
    if (!d) {
        b->bad = 1;
        return;
    }
    while ((de = readdir(d)) != NULL) {
        char child[192], child_full[512];
        struct stat st;
        struct ent *e;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (rel[0]) {
            if (snprintf(child, sizeof child, "%s/%s", rel, de->d_name) >= (int)sizeof child) {
                b->bad = 1;
                break;
            }
        } else if (snprintf(child, sizeof child, "%s", de->d_name) >= (int)sizeof child) {
            b->bad = 1;
            break;
        }
        if (b->skip && (strcmp(child, b->skip) == 0 ||
                        (strncmp(child, b->skip, strlen(b->skip)) == 0 && child[strlen(b->skip)] == '/')))
            continue;
        if (join2(child_full, sizeof child_full, b->root, child) != 0 || lstat(child_full, &st) != 0) {
            b->bad = 1;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            walk(b, child);
            continue;
        }
        if (b->n >= 40) {
            b->bad = 1;
            break;
        }
        e = &b->e[b->n++];
        memset(e, 0, sizeof *e);
        snprintf(e->rel, sizeof e->rel, "%s", child);
        if (S_ISLNK(st.st_mode)) {
            ssize_t k = readlink(child_full, e->tgt, sizeof e->tgt - 1);
            if (k < 0) {
                b->bad = 1;
                break;
            }
            e->tgt[k] = 0;
            e->is_link = 1;
            continue;
        }
        if (!S_ISREG(st.st_mode) || sha_path(child_full, e->dig) != 0) {
            b->bad = 1;
            break;
        }
    }
    closedir(d);
}

static int cmp_ent(const void *a, const void *b) {
    return strcmp(((const struct ent *)a)->rel, ((const struct ent *)b)->rel);
}

static int tree_hash(const char *root, const char *skip, unsigned char out[32]) {
    struct bag b;
    mbedtls_sha256_context ctx;
    int i, rc = -1;
    memset(&b, 0, sizeof b);
    b.root = root;
    b.skip = skip;
    walk(&b, "");
    if (b.bad) return -1;
    qsort(b.e, (size_t)b.n, sizeof b.e[0], cmp_ent);
    mbedtls_sha256_init(&ctx);
    if (mbedtls_sha256_starts(&ctx, 0) != 0) goto done;
    for (i = 0; i < b.n; i++) {
        if (mbedtls_sha256_update(&ctx, (const unsigned char *)b.e[i].rel, strlen(b.e[i].rel) + 1) != 0)
            goto done;
        if (b.e[i].is_link) {
            if (mbedtls_sha256_update(&ctx, (const unsigned char *)"L", 1) != 0) goto done;
            if (mbedtls_sha256_update(&ctx, (const unsigned char *)b.e[i].tgt, strlen(b.e[i].tgt) + 1) != 0)
                goto done;
        } else {
            if (mbedtls_sha256_update(&ctx, (const unsigned char *)"F", 1) != 0) goto done;
            if (mbedtls_sha256_update(&ctx, b.e[i].dig, 32) != 0) goto done;
        }
    }
    if (mbedtls_sha256_finish(&ctx, out) != 0) goto done;
    rc = 0;
done:
    mbedtls_sha256_free(&ctx);
    return rc;
}

struct world {
    char base[512];
    char p1[512];
    char update[512];
    char staged[512];
    char floor[512];
    char drop[512];
    struct fake_env env;
    unsigned char man[2048];
    size_t man_n;
    unsigned char sig[128];
    size_t sig_n;
    unsigned char man_sha[32];
    unsigned char pay[3][64];
    size_t pay_n[3];
    char active;
    uint32_t build;
};

static int put_named(const char *dir, const char *name, const void *data, size_t n) {
    char path[512];
    if (join2(path, sizeof path, dir, name) != 0) return -1;
    return write_file(path, data, n);
}

static int setup_world(struct world *w, const char *root, const char *name, char active,
                       mbedtls_pk_context *sk, uint32_t build, uint32_t min_from) {
    const char *pay[3] = {"new-zImage-payload", "new-dtb-payload!!", "new-uInitrd-pay"};
    const char *act[3] = {"active-zImage-old", "active-dtb-old!!!!", "active-uInitrd-o"};
    const char *old[3] = {"target-old-z", "target-old-d", "target-old-u"};
    unsigned char digs[3][32];
    char hex[3][65], sums[512], slotdir[512], comp[66];
    size_t sn = 0;
    int i, k;
    memset(w, 0, sizeof *w);
    w->active = active;
    w->build = build;
    if (snprintf(w->base, sizeof w->base, "%s/%s", root, name) >= (int)sizeof w->base) return -1;
    if (ensure_dir(w->base) != 0) return -1;
    if (join2(w->p1, sizeof w->p1, w->base, "p1") != 0) return -1;
    if (join2(w->update, sizeof w->update, w->base, "upd") != 0) return -1;
    if (join2(w->staged, sizeof w->staged, w->update, "staged") != 0) return -1;
    if (join2(w->floor, sizeof w->floor, w->base, "floor") != 0) return -1;
    if (join2(w->drop, sizeof w->drop, w->base, "drop") != 0) return -1;
    if (ensure_dir(w->p1) != 0 || ensure_dir(w->update) != 0 || ensure_dir(w->staged) != 0 ||
        ensure_dir(w->floor) != 0)
        return -1;
    if (join2(slotdir, sizeof slotdir, w->p1, "firmware") != 0 || ensure_dir(slotdir) != 0) return -1;
    if (put_named(w->p1, "boot.scr", "boot", 4) != 0) return -1;
    if (put_named(w->p1, "VERSION", "1\n", 2) != 0) return -1;
    if (put_named(slotdir, "readme", "fw", 2) != 0) return -1;
    for (i = 0; i < 2; i++) {
        char which = (i == 0) ? 'a' : 'b';
        const char **src = (which == active) ? act : old;
        snprintf(slotdir, sizeof slotdir, "%s/slot-%c", w->p1, which);
        if (ensure_dir(slotdir) != 0) return -1;
        for (k = 0; k < 3; k++) {
            if (put_named(slotdir, k_leaf[k], src[k], strlen(src[k])) != 0) return -1;
        }
    }
    snprintf(slotdir, sizeof slotdir, "%s/slot-%c", w->p1, active);
    sn = 0;
    for (i = 0; i < 3; i++) {
        char path[512];
        if (join2(path, sizeof path, slotdir, k_leaf[i]) != 0) return -1;
        if (sha_path(path, digs[i]) != 0) return -1;
        hex32(digs[i], hex[i]);
        k = snprintf(sums + sn, sizeof sums - sn, "%s  %s\n", hex[i], k_leaf[i]);
        if (k < 0 || (size_t)k >= sizeof sums - sn) return -1;
        sn += (size_t)k;
    }
    if (put_named(slotdir, "SHA256SUMS", sums, sn) != 0) return -1;
    memset(comp, '0', 64);
    comp[64] = '\n';
    if (put_named(slotdir, "COMPLETE", comp, 65) != 0) return -1;
    for (i = 0; i < 3; i++) {
        w->pay_n[i] = strlen(pay[i]);
        memcpy(w->pay[i], pay[i], w->pay_n[i]);
        if (sha_buf(w->pay[i], w->pay_n[i], digs[i]) != 0) return -1;
        hex32(digs[i], hex[i]);
        if (put_named(w->staged, k_leaf[i], w->pay[i], w->pay_n[i]) != 0) return -1;
    }
    k = snprintf((char *)w->man, sizeof w->man,
                 "pf1007-update=1\nboard=pf1007\nversion=1.2.3\nbuild=%u\nissued_at=1700000000\n"
                 "min_from=%u\ntag=v1.2.3\n"
                 "file zImage %s %llu pf1007-b%u-zImage\n"
                 "file sun8i-a33-pf1007-emmc.dtb %s %llu pf1007-b%u-sun8i-a33-pf1007-emmc.dtb\n"
                 "file uInitrd %s %llu pf1007-b%u-uInitrd\n",
                 build, min_from, hex[0], (unsigned long long)w->pay_n[0], build, hex[1],
                 (unsigned long long)w->pay_n[1], build, hex[2], (unsigned long long)w->pay_n[2], build);
    if (k < 0 || (size_t)k >= sizeof w->man) return -1;
    w->man_n = (size_t)k;
    if (sha_buf(w->man, w->man_n, w->man_sha) != 0) return -1;
    if (sign_slot(sk, (active == 'a') ? 'b' : 'a', w->man, w->man_n, w->sig, &w->sig_n) != 0)
        return -1;
    if (put_named(w->staged, "update-manifest.txt", w->man, w->man_n) != 0) return -1;
    if (put_named(w->staged, "update-manifest.sig", w->sig, w->sig_n) != 0) return -1;
    if (put_named(w->staged, "READY", "1\n", 2) != 0) return -1;
    if (put_named(w->staged, "INSTALL", "1\n", 2) != 0) return -1;
    if (write_file(w->drop, "", 0) != 0) return -1;
    {
        char envp[512];
        if (join2(envp, sizeof envp, w->base, "env") != 0) return -1;
        if (env_init(&w->env, envp, active) != 0) return -1;
    }
    return 0;
}

static void fill_cfg(pf_upd_apply_cfg *c, struct world *w, const char *pem, uint32_t running) {
    memset(c, 0, sizeof *c);
    c->p1_dir = w->p1;
    c->staged_dir = w->staged;
    c->floor_dir = w->floor;
    c->pubkey_path = pem;
    c->running_build = running;
    c->running_build_set = 1;
    c->slot = w->active;
    c->drop_caches_path = w->drop;
    c->env.get = env_get;
    c->env.set3 = env_set3;
    c->env.ctx = &w->env;
}

static int file_is(const char *path, const void *data, size_t n) {
    unsigned char buf[128];
    size_t got = 0;
    if (read_file(path, buf, sizeof buf, &got) != 0) return 0;
    return got == n && memcmp(buf, data, n) == 0;
}

static void expect_pending_at(const struct world *w, const char *path) {
    char body[16];
    int kn = snprintf(body, sizeof body, "%u\n", w->build);
    CHECK(kn > 0 && kn < (int)sizeof body);
    CHECK(file_is(path, body, (size_t)kn));
}

static int result_is(const struct world *w, const char *text) {
    char path[512];
    unsigned char buf[32];
    size_t n = 0;
    if (join2(path, sizeof path, w->update, "apply.result") != 0) return 0;
    if (read_file(path, buf, sizeof buf, &n) != 0) return 0;
    return n == strlen(text) && memcmp(buf, text, n) == 0;
}

static void expect_final(struct world *w, char target) {
    char path[512], comp[66], slotdir[512];
    int i;
    snprintf(slotdir, sizeof slotdir, "%s/slot-%c", w->p1, target);
    for (i = 0; i < 3; i++) {
        CHECK(join2(path, sizeof path, slotdir, k_leaf[i]) == 0);
        CHECK(file_is(path, w->pay[i], w->pay_n[i]));
    }
    hex32(w->man_sha, comp);
    comp[64] = '\n';
    CHECK(join2(path, sizeof path, slotdir, "COMPLETE") == 0);
    CHECK(file_is(path, comp, 65));
    CHECK(access(w->staged, F_OK) != 0);
    CHECK(w->env.flips == 1);
    {
        char slot[32], count[32], up[32];
        char want[2] = {target, 0};
        CHECK(env_parse(&w->env, slot, sizeof slot, count, sizeof count, up, sizeof up) == 0);
        CHECK(strcmp(slot, want) == 0);
        CHECK(strcmp(count, "0") == 0);
        CHECK(strcmp(up, "1") == 0);
    }
    CHECK(result_is(w, "OK\n"));
    {
        char pend[512], ptmp[640];
        int pk = snprintf(pend, sizeof pend, "%s/pending_build", w->floor);
        CHECK(pk > 0 && pk < (int)sizeof pend);
        expect_pending_at(w, pend);
        CHECK(snprintf(ptmp, sizeof ptmp, "%s/.pending_build.tmp", w->floor) < (int)sizeof ptmp);
        CHECK(access(ptmp, F_OK) != 0);
    }
}

static int env_unchanged(struct world *w, const unsigned char *before, size_t n) {
    unsigned char now[128];
    size_t got = 0;
    if (read_file(w->env.path, now, sizeof now, &got) != 0) return 0;
    return got == n && memcmp(now, before, n) == 0;
}

struct stepf {
    int step;
};

static int fault_step(void *ctx, int step) {
    struct stepf *f = ctx;
    return step == f->step;
}

struct rbf {
    char path[512];
};

static int fault_readback(void *ctx, int step) {
    struct rbf *r = ctx;
    unsigned char b = 0;
    int fd;
    if (step != 100) return 0;
    fd = open(r->path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    if (read(fd, &b, 1) == 1) {
        b ^= 0x01;
        if (lseek(fd, 0, SEEK_SET) == 0) {
            ssize_t w = write(fd, &b, 1);
            (void)w;
        }
    }
    close(fd);
    return 0;
}

static int tiny_space(void *ctx, uint64_t *free_bytes) {
    (void)ctx;
    *free_bytes = 100;
    return 0;
}

static void test_good(const char *root, mbedtls_pk_context *sk, const char *pem) {
    char which;
    for (which = 'a'; which <= 'b'; which++) {
        struct world w;
        pf_upd_apply_cfg cfg;
        char name[8];
        unsigned char outside[32], after[32];
        char skip[16];
        char target = (which == 'a') ? 'b' : 'a';
        snprintf(name, sizeof name, "good-%c", which);
        CHECK(setup_world(&w, root, name, which, sk, 7, 1) == 0);
        snprintf(skip, sizeof skip, "slot-%c", target);
        CHECK(tree_hash(w.p1, skip, outside) == 0);
        fill_cfg(&cfg, &w, pem, 1);
        CHECK(pf_upd_apply(&cfg) == PF_UPA_OK);
        expect_final(&w, target);
        CHECK(tree_hash(w.p1, skip, after) == 0);
        CHECK(memcmp(outside, after, 32) == 0);
        {
            char ip[512], iss[512];
            CHECK(snprintf(ip, sizeof ip, "%s/pending_issued_at", w.floor) < (int)sizeof ip);
            CHECK(file_is(ip, "1700000000\n", 11));
            CHECK(snprintf(iss, sizeof iss, "%s/update.issued_at", w.floor) < (int)sizeof iss);
            CHECK(access(iss, F_OK) != 0);
        }
    }
}

static void test_kills(const char *root, mbedtls_pk_context *sk, const char *pem) {
    int step;
    for (step = 0; step <= 9; step++) {
        struct world w;
        pf_upd_apply_cfg cfg;
        struct stepf f;
        char name[16];
        unsigned char outside[32], after[32], env0[128];
        size_t en = 0;
        char skip[] = "slot-b";
        int rc;
        snprintf(name, sizeof name, "kill-%d", step);
        CHECK(setup_world(&w, root, name, 'a', sk, 7, 1) == 0);
        CHECK(tree_hash(w.p1, skip, outside) == 0);
        CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
        f.step = step;
        fill_cfg(&cfg, &w, pem, 1);
        cfg.fault = fault_step;
        cfg.fault_ctx = &f;
        rc = pf_upd_apply(&cfg);
        CHECK(rc == PF_UPA_KILLED);
        CHECK(tree_hash(w.p1, skip, after) == 0);
        CHECK(memcmp(outside, after, 32) == 0);
        if (step <= 8) CHECK(env_unchanged(&w, env0, en));
        if (step == 6) {
            char path[512];
            CHECK(join2(path, sizeof path, w.p1, "slot-b/SHA256SUMS") == 0);
            CHECK(access(path, F_OK) != 0);
            CHECK(join2(path, sizeof path, w.p1, "slot-b/COMPLETE") == 0);
            CHECK(access(path, F_OK) != 0);
        }
        if (step == 7) {
            char path[512];
            CHECK(join2(path, sizeof path, w.p1, "slot-b/SHA256SUMS") == 0);
            CHECK(access(path, F_OK) == 0);
            CHECK(join2(path, sizeof path, w.p1, "slot-b/COMPLETE") == 0);
            CHECK(access(path, F_OK) != 0);
        }
        if (step == 9) CHECK(w.env.flips == 1);
        else CHECK(w.env.flips == 0);
        {
            char pend[512], ptmp[640];
            int pk = snprintf(pend, sizeof pend, "%s/pending_build", w.floor);
            CHECK(pk > 0 && pk < (int)sizeof pend);
            if (step >= 8) {
                expect_pending_at(&w, pend);
                CHECK(snprintf(ptmp, sizeof ptmp, "%s/.pending_build.tmp", w.floor) < (int)sizeof ptmp);
                CHECK(access(ptmp, F_OK) != 0);
            } else {
                CHECK(access(pend, F_OK) != 0);
            }
        }
        cfg.fault = NULL;
        cfg.fault_ctx = NULL;
        CHECK(pf_upd_apply(&cfg) == PF_UPA_OK);
        expect_final(&w, 'b');
        CHECK(tree_hash(w.p1, skip, after) == 0);
        CHECK(memcmp(outside, after, 32) == 0);
    }
}

static void test_refuse(const char *root, mbedtls_pk_context *sk, mbedtls_pk_context *sk2,
                        const char *pem, const char *pem2, const char *place) {
    struct world w;
    pf_upd_apply_cfg cfg;
    unsigned char full[32], after[32], env0[128];
    size_t en = 0;
    char path[512];

    CHECK(setup_world(&w, root, "badsig", 'a', sk, 7, 1) == 0);
    w.sig[0] ^= 0x01;
    CHECK(put_named(w.staged, "update-manifest.sig", w.sig, w.sig_n) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(result_is(&w, "VERIFY\n"));
    CHECK(w.env.flips == 0);

    CHECK(setup_world(&w, root, "wrong", 'a', sk, 7, 1) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem2, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
    (void)sk2;

    CHECK(setup_world(&w, root, "place", 'a', sk, 7, 1) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, place, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "hash", 'a', sk, 7, 1) == 0);
    w.pay[0][0] ^= 0x02;
    CHECK(put_named(w.staged, "zImage", w.pay[0], w.pay_n[0]) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));

    CHECK(setup_world(&w, root, "sz", 'a', sk, 7, 1) == 0);
    CHECK(put_named(w.staged, "zImage", "short", 5) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "link", 'a', sk, 7, 1) == 0);
    CHECK(join2(path, sizeof path, w.staged, "zImage") == 0);
    CHECK(unlink(path) == 0);
    CHECK(symlink("uInitrd", path) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));

    CHECK(setup_world(&w, root, "active", 'a', sk, 7, 1) == 0);
    CHECK(join2(path, sizeof path, w.p1, "slot-a/COMPLETE") == 0);
    CHECK(unlink(path) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_ACTIVE);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));

    CHECK(setup_world(&w, root, "sums", 'a', sk, 7, 1) == 0);
    CHECK(join2(path, sizeof path, w.p1, "slot-a/SHA256SUMS") == 0);
    CHECK(unlink(path) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_ACTIVE);

    CHECK(setup_world(&w, root, "busy", 'a', sk, 7, 1) == 0);
    CHECK(env_write(&w.env, "a", "0", "1") == 0);
    w.env.flips = 0;
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_BUSY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(w.env.flips == 0);

    CHECK(setup_world(&w, root, "badslot", 'a', sk, 7, 1) == 0);
    CHECK(env_write(&w.env, "nope", "0", "0") == 0);
    w.env.flips = 0;
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_ENV);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "old", 'a', sk, 7, 1) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 7);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "floor", 'a', sk, 7, 1) == 0);
    CHECK(put_named(w.floor, "update.floor", "9\n", 2) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "min", 'a', sk, 7, 9) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "noslot", 'a', sk, 7, 1) == 0);
    {
        char cmd[512];
        CHECK(tree_hash(w.p1, NULL, full) == 0);
        CHECK(join2(cmd, sizeof cmd, w.base, "cmd") == 0);
        CHECK(write_file(cmd, "quiet\n", 6) == 0);
        fill_cfg(&cfg, &w, pem, 1);
        cfg.slot = 0;
        cfg.cmdline_path = cmd;
        CHECK(pf_upd_apply(&cfg) == PF_UPA_NOSLOT);
        CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    }
}

static void test_space_and_cut(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    unsigned char full[32], after[32], env0[128];
    size_t en = 0;
    char path[512];
    CHECK(setup_world(&w, root, "space", 'a', sk, 7, 1) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    cfg.space_free = tiny_space;
    CHECK(pf_upd_apply(&cfg) == PF_UPA_SPACE);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(join2(path, sizeof path, w.update, "apply.attempts") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(snprintf(path, sizeof path, "%s/pending_build", w.floor) < (int)sizeof path);
    CHECK(access(path, F_OK) != 0);
    CHECK(result_is(&w, "SPACE\n"));

    CHECK(setup_world(&w, root, "cut", 'a', sk, 7, 1) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    w.env.cut = 1;
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_ENV);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(w.env.flips == 0);
    CHECK(w.env.calls == 1);
    CHECK(snprintf(path, sizeof path, "%s/pending_build", w.floor) < (int)sizeof path);
    expect_pending_at(&w, path);
}

static void test_pending_kept(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    struct stepf f;
    char side[512], custom[512], def[512], ptmp[640];
    unsigned char env0[128];
    size_t en = 0;
    CHECK(setup_world(&w, root, "pend", 'a', sk, 7, 1) == 0);
    CHECK(join2(side, sizeof side, w.base, "side") == 0);
    CHECK(ensure_dir(side) == 0);
    CHECK(snprintf(custom, sizeof custom, "%s/pending_build", side) < (int)sizeof custom);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    cfg.pending_path = custom;
    f.step = 8;
    cfg.fault = fault_step;
    cfg.fault_ctx = &f;
    CHECK(pf_upd_apply(&cfg) == PF_UPA_KILLED);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(w.env.flips == 0);
    expect_pending_at(&w, custom);
    CHECK(snprintf(def, sizeof def, "%s/pending_build", w.floor) < (int)sizeof def);
    CHECK(access(def, F_OK) != 0);
    CHECK(snprintf(ptmp, sizeof ptmp, "%s/.pending_build.tmp", side) < (int)sizeof ptmp);
    CHECK(access(ptmp, F_OK) != 0);
    cfg.fault = NULL;
    cfg.fault_ctx = NULL;
    CHECK(pf_upd_apply(&cfg) == PF_UPA_OK);
    CHECK(w.env.flips == 1);
    CHECK(access(w.staged, F_OK) != 0);
    expect_pending_at(&w, custom);
    CHECK(access(def, F_OK) != 0);
    CHECK(access(ptmp, F_OK) != 0);
}

static int attempts_is(const struct world *w, int count) {
    char path[512], hex[65], body[96];
    int kn;
    hex32(w->man_sha, hex);
    kn = snprintf(body, sizeof body, "%d %s\n", count, hex);
    if (kn < 0 || kn >= (int)sizeof body) return 0;
    if (join2(path, sizeof path, w->update, "apply.attempts") != 0) return 0;
    return file_is(path, body, (size_t)kn);
}

static int restage(struct world *w, mbedtls_pk_context *sk, uint32_t build) {
    unsigned char digs[3][32];
    char hex[3][65];
    int i, k;
    if (ensure_dir(w->staged) != 0) return -1;
    w->build = build;
    for (i = 0; i < 3; i++) {
        if (sha_buf(w->pay[i], w->pay_n[i], digs[i]) != 0) return -1;
        hex32(digs[i], hex[i]);
        if (put_named(w->staged, k_leaf[i], w->pay[i], w->pay_n[i]) != 0) return -1;
    }
    k = snprintf((char *)w->man, sizeof w->man,
                 "pf1007-update=1\nboard=pf1007\nversion=1.2.3\nbuild=%u\nissued_at=1700000000\n"
                 "min_from=1\ntag=v1.2.3\n"
                 "file zImage %s %llu pf1007-b%u-zImage\n"
                 "file sun8i-a33-pf1007-emmc.dtb %s %llu pf1007-b%u-sun8i-a33-pf1007-emmc.dtb\n"
                 "file uInitrd %s %llu pf1007-b%u-uInitrd\n",
                 build, hex[0], (unsigned long long)w->pay_n[0], build, hex[1],
                 (unsigned long long)w->pay_n[1], build, hex[2], (unsigned long long)w->pay_n[2],
                 build);
    if (k < 0 || (size_t)k >= sizeof w->man) return -1;
    w->man_n = (size_t)k;
    if (sha_buf(w->man, w->man_n, w->man_sha) != 0) return -1;
    if (sign_slot(sk, (w->active == 'a') ? 'b' : 'a', w->man, w->man_n, w->sig, &w->sig_n) != 0)
        return -1;
    if (put_named(w->staged, "update-manifest.txt", w->man, w->man_n) != 0) return -1;
    if (put_named(w->staged, "update-manifest.sig", w->sig, w->sig_n) != 0) return -1;
    if (put_named(w->staged, "READY", "1\n", 2) != 0) return -1;
    if (put_named(w->staged, "INSTALL", "1\n", 2) != 0) return -1;
    return 0;
}

/* Same effect as the commit script removing apply.attempts: the next
   manifest starts at zero. The slot just written becomes the active one. */
static int commit_sim(struct world *w, char now_active) {
    char path[512];
    char slot[2];
    if (join2(path, sizeof path, w->update, "apply.attempts") != 0) return -1;
    if (unlink(path) != 0 && errno != ENOENT) return -1;
    w->active = now_active;
    w->env.flips = 0;
    w->env.calls = 0;
    slot[0] = now_active;
    slot[1] = 0;
    return env_write(&w->env, slot, "0", "0");
}

static void test_three_cycles(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    char active = 'a';
    uint32_t build;
    int cycle;
    CHECK(setup_world(&w, root, "cycles", active, sk, 7, 1) == 0);
    for (cycle = 0; cycle < 3; cycle++) {
        char target = (active == 'a') ? 'b' : 'a';
        build = 7u + (uint32_t)cycle;
        if (cycle > 0) CHECK(restage(&w, sk, build) == 0);
        fill_cfg(&cfg, &w, pem, 1);
        CHECK(pf_upd_apply(&cfg) == PF_UPA_OK);
        expect_final(&w, target);
        CHECK(commit_sim(&w, target) == 0);
        active = target;
    }
}

/* Two failures on one manifest reach the cap. A different manifest
   does not inherit that count. */
static void test_attempts_keyed(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    struct rbf rb;
    unsigned char before[32], after[32];
    CHECK(setup_world(&w, root, "keyed", 'a', sk, 7, 1) == 0);
    snprintf(rb.path, sizeof rb.path, "%s/slot-b/zImage.new", w.p1);
    fill_cfg(&cfg, &w, pem, 1);
    cfg.fault = fault_readback;
    cfg.fault_ctx = &rb;
    CHECK(pf_upd_apply(&cfg) == PF_UPA_READBACK);
    CHECK(attempts_is(&w, 1));
    CHECK(pf_upd_apply(&cfg) == PF_UPA_READBACK);
    CHECK(attempts_is(&w, 2));
    CHECK(w.env.flips == 0);
    /* tree_hash skips the named directory. Slot b is the one written. */
    CHECK(tree_hash(w.p1, "slot-b", before) == 0);
    cfg.fault = NULL;
    cfg.fault_ctx = NULL;
    CHECK(restage(&w, sk, 8) == 0);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_OK);
    expect_final(&w, 'b');
    CHECK(tree_hash(w.p1, "slot-b", after) == 0);
    CHECK(memcmp(before, after, 32) == 0);
}

static int sentinel_ok(const char *path) {
    return file_is(path, "KEEP\n", 5);
}

static void test_apply_symlinks(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    char sent[512], path[512], real[512];
    unsigned char full[32], after[32], env0[128];
    size_t en = 0;
    struct stat st;

    CHECK(setup_world(&w, root, "sym-result", 'a', sk, 7, 1) == 0);
    CHECK(join2(sent, sizeof sent, w.base, "sentinel") == 0);
    CHECK(write_file(sent, "KEEP\n", 5) == 0);
    CHECK(join2(path, sizeof path, w.update, "apply.result") == 0);
    CHECK(symlink(sent, path) == 0);
    w.sig[0] ^= 0x01;
    CHECK(put_named(w.staged, "update-manifest.sig", w.sig, w.sig_n) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(sentinel_ok(sent));
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

    CHECK(setup_world(&w, root, "sym-attempts", 'a', sk, 7, 1) == 0);
    CHECK(join2(sent, sizeof sent, w.base, "sentinel") == 0);
    CHECK(write_file(sent, "KEEP\n", 5) == 0);
    CHECK(join2(path, sizeof path, w.update, "apply.attempts") == 0);
    CHECK(symlink(sent, path) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_IO);
    CHECK(sentinel_ok(sent));
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(w.env.flips == 0);

    CHECK(setup_world(&w, root, "sym-tmp", 'a', sk, 7, 1) == 0);
    CHECK(join2(sent, sizeof sent, w.base, "sentinel") == 0);
    CHECK(write_file(sent, "KEEP\n", 5) == 0);
    CHECK(join2(path, sizeof path, w.update, ".apply.result.tmp") == 0);
    CHECK(symlink(sent, path) == 0);
    w.sig[0] ^= 0x01;
    CHECK(put_named(w.staged, "update-manifest.sig", w.sig, w.sig_n) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(sentinel_ok(sent));
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));

    CHECK(setup_world(&w, root, "sym-dir", 'a', sk, 7, 1) == 0);
    CHECK(join2(real, sizeof real, w.base, "upd-real") == 0);
    CHECK(rename(w.update, real) == 0);
    CHECK(symlink(real, w.update) == 0);
    CHECK(join2(sent, sizeof sent, real, "sentinel") == 0);
    CHECK(write_file(sent, "KEEP\n", 5) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_IO);
    CHECK(sentinel_ok(sent));
    CHECK(join2(path, sizeof path, real, "apply.result") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(join2(path, sizeof path, real, "apply.attempts") == 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
}

static void test_readback(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    struct rbf rb;
    char path[512];
    unsigned char active[32], after[32];
    CHECK(setup_world(&w, root, "rb", 'a', sk, 7, 1) == 0);
    CHECK(tree_hash(w.p1, "slot-b", active) == 0);
    snprintf(rb.path, sizeof rb.path, "%s/slot-b/zImage.new", w.p1);
    fill_cfg(&cfg, &w, pem, 1);
    cfg.fault = fault_readback;
    cfg.fault_ctx = &rb;
    CHECK(pf_upd_apply(&cfg) == PF_UPA_READBACK);
    CHECK(w.env.flips == 0);
    CHECK(snprintf(path, sizeof path, "%s/pending_build", w.floor) < (int)sizeof path);
    CHECK(access(path, F_OK) != 0);
    CHECK(tree_hash(w.p1, "slot-b", after) == 0 && memcmp(active, after, 32) == 0);
    CHECK(join2(path, sizeof path, w.update, "apply.attempts") == 0);
    CHECK(attempts_is(&w, 1));
    CHECK(pf_upd_apply(&cfg) == PF_UPA_READBACK);
    CHECK(attempts_is(&w, 2));
    CHECK(w.env.flips == 0);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_ATTEMPTS);
    CHECK(access(w.staged, F_OK) != 0);
    CHECK(result_is(&w, "ATTEMPTS\n"));
    CHECK(w.env.flips == 0);
}

static int spki_b64(mbedtls_pk_context *pk, char *dst, size_t cap) {
    unsigned char der[256];
    unsigned char b64[400];
    size_t olen = 0;
    int n = mbedtls_pk_write_pubkey_der(pk, der, sizeof der);
    if (n <= 0) return -1;
    if (mbedtls_base64_encode(b64, sizeof b64, &olen, der + sizeof der - n, (size_t)n) != 0)
        return -1;
    if (olen + 1 > cap) return -1;
    memcpy(dst, b64, olen);
    dst[olen] = 0;
    return 0;
}

static int sign_ks(mbedtls_pk_context *sk, const void *msg, size_t n, unsigned char *sig,
                   size_t *sig_len) {
    unsigned char hash[32];
    int rc = pf_upd_hash_keyset(msg, n, hash);
    if (rc != 0) return rc;
    rc = mbedtls_pk_sign(sk, MBEDTLS_MD_SHA256, hash, 32, sig, 128, sig_len, rng_cb, NULL);
    if (rc != 0) return rc;
    return pf_test_low_s(sk, sig, sig_len);
}

static int restage_ks(struct world *w, mbedtls_pk_context *sk, uint32_t build, uint32_t ksnum) {
    unsigned char digs[3][32];
    char hex[3][65];
    int i, k;
    char slot = (w->active == 'a') ? 'b' : 'a';
    if (ensure_dir(w->staged) != 0) return -1;
    w->build = build;
    for (i = 0; i < 3; i++) {
        if (sha_buf(w->pay[i], w->pay_n[i], digs[i]) != 0) return -1;
        hex32(digs[i], hex[i]);
        if (put_named(w->staged, k_leaf[i], w->pay[i], w->pay_n[i]) != 0) return -1;
    }
    k = snprintf((char *)w->man, sizeof w->man,
                 "pf1007-update=1\nboard=pf1007\nversion=1.2.3\nbuild=%u\nissued_at=1700000000\n"
                 "min_from=1\ntag=v1.2.3\nkeyset=%u\n"
                 "file zImage %s %llu pf1007-b%u-zImage\n"
                 "file sun8i-a33-pf1007-emmc.dtb %s %llu pf1007-b%u-sun8i-a33-pf1007-emmc.dtb\n"
                 "file uInitrd %s %llu pf1007-b%u-uInitrd\n",
                 build, ksnum, hex[0], (unsigned long long)w->pay_n[0], build, hex[1],
                 (unsigned long long)w->pay_n[1], build, hex[2], (unsigned long long)w->pay_n[2],
                 build);
    if (k < 0 || (size_t)k >= sizeof w->man) return -1;
    w->man_n = (size_t)k;
    if (sha_buf(w->man, w->man_n, w->man_sha) != 0) return -1;
    if (sign_slot(sk, slot, w->man, w->man_n, w->sig, &w->sig_n) != 0) return -1;
    if (put_named(w->staged, "update-manifest.txt", w->man, w->man_n) != 0) return -1;
    if (put_named(w->staged, "update-manifest.sig", w->sig, w->sig_n) != 0) return -1;
    if (put_named(w->staged, "READY", "1\n", 2) != 0) return -1;
    if (put_named(w->staged, "INSTALL", "1\n", 2) != 0) return -1;
    return 0;
}

static int stage_keyset(struct world *w, mbedtls_pk_context *signer, uint32_t num,
                        const char *k1, const char *k2) {
    char text[2048];
    unsigned char sig[128];
    size_t sig_n = 0;
    int k = snprintf(text, sizeof text, "pf1007-keyset-v1\nkeyset=%u\nkey1=%s\nkey2=%s\n", num, k1, k2);
    if (k < 0 || (size_t)k >= sizeof text) return -1;
    if (sign_ks(signer, text, (size_t)k, sig, &sig_n) != 0) return -1;
    if (put_named(w->staged, "update-keyset.txt", text, (size_t)k) != 0) return -1;
    if (put_named(w->staged, "update-keyset.sig", sig, sig_n) != 0) return -1;
    return 0;
}

static void test_keyset_apply(const char *root) {
    mbedtls_pk_context a, b, c, d;
    struct world w;
    pf_upd_apply_cfg cfg;
    pf_upd_keyset *eff = NULL;
    char pem[512], one[512], bC[400], bD[400], path[512];
    unsigned char full[32], after[32];
    int have = 0;
    mbedtls_pk_init(&a);
    mbedtls_pk_init(&b);
    mbedtls_pk_init(&c);
    mbedtls_pk_init(&d);
    have = 1;
    if (make_p256(&a) != 0 || make_p256(&b) != 0 || make_p256(&c) != 0 || make_p256(&d) != 0) {
        CHECK(0);
        goto done;
    }
    CHECK(spki_b64(&c, bC, sizeof bC) == 0);
    CHECK(spki_b64(&d, bD, sizeof bD) == 0);
    CHECK(snprintf(pem, sizeof pem, "%s/ks-two.pem", root) < (int)sizeof pem);
    CHECK(snprintf(one, sizeof one, "%s/ks-one.pem", root) < (int)sizeof one);
    {
        unsigned char p1[512], p2[512];
        char buf[1200];
        size_t n1, n2;
        CHECK(mbedtls_pk_write_pubkey_pem(&a, p1, sizeof p1) == 0);
        CHECK(mbedtls_pk_write_pubkey_pem(&b, p2, sizeof p2) == 0);
        n1 = strlen((char *)p1);
        n2 = strlen((char *)p2);
        memcpy(buf, p1, n1);
        memcpy(buf + n1, p2, n2);
        CHECK(write_file(pem, buf, n1 + n2) == 0);
        CHECK(write_file(one, p1, n1) == 0);
    }

    CHECK(setup_world(&w, root, "ks-ok", 'a', &c, 7, 1) == 0);
    CHECK(restage_ks(&w, &c, 7, 2) == 0);
    CHECK(stage_keyset(&w, &b, 2, bC, bD) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_OK);
    expect_final(&w, 'b');
    CHECK(pf_upd_keyset_load_effective(pem, w.floor, &eff) == PF_UPD_OK);
    CHECK(eff && pf_upd_keyset_number(eff) == 2);
    pf_upd_keyset_free(eff);
    eff = NULL;
    CHECK(snprintf(path, sizeof path, "%s/pending_issued_at", w.floor) < (int)sizeof path);
    CHECK(file_is(path, "1700000000\n", 11));
    CHECK(snprintf(path, sizeof path, "%s/update.issued_at", w.floor) < (int)sizeof path);
    CHECK(access(path, F_OK) != 0);

    CHECK(setup_world(&w, root, "ks-miss", 'a', &c, 7, 1) == 0);
    CHECK(restage_ks(&w, &c, 7, 2) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(result_is(&w, "VERIFY\n"));
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(snprintf(path, sizeof path, "%s/keyset", w.floor) < (int)sizeof path);
    CHECK(access(path, F_OK) != 0);

    CHECK(setup_world(&w, root, "ks-primary", 'a', &c, 7, 1) == 0);
    CHECK(restage_ks(&w, &c, 7, 2) == 0);
    CHECK(stage_keyset(&w, &a, 2, bC, bD) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(snprintf(path, sizeof path, "%s/keyset", w.floor) < (int)sizeof path);
    CHECK(access(path, F_OK) != 0);

    CHECK(setup_world(&w, root, "ks-one", 'a', &c, 7, 1) == 0);
    CHECK(restage_ks(&w, &c, 7, 1) == 0);
    CHECK(stage_keyset(&w, &a, 1, bC, bD) == 0);
    fill_cfg(&cfg, &w, one, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);

    CHECK(setup_world(&w, root, "ks-fifo", 'a', &c, 7, 1) == 0);
    CHECK(restage_ks(&w, &c, 7, 2) == 0);
    CHECK(snprintf(path, sizeof path, "%s/update-keyset.txt", w.staged) < (int)sizeof path);
    unlink(path);
    CHECK(mkfifo(path, 0644) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    signal(SIGALRM, apply_fail_hang);
    alarm(2);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    alarm(0);
    signal(SIGALRM, SIG_DFL);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    unlink(path);

    CHECK(setup_world(&w, root, "wrong-slot", 'a', &a, 7, 1) == 0);
    CHECK(sign_slot(&a, 'a', w.man, w.man_n, w.sig, &w.sig_n) == 0);
    CHECK(put_named(w.staged, "update-manifest.sig", w.sig, w.sig_n) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, one, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);

done:
    if (have) {
        mbedtls_pk_free(&a);
        mbedtls_pk_free(&b);
        mbedtls_pk_free(&c);
        mbedtls_pk_free(&d);
    }
}

static void apply_fail_hang(int sig) {
    (void)sig;
    fprintf(stderr, "FAIL apply hung on non-regular file\n");
    _exit(2);
}

static void test_apply_nonreg(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    char path[512];
    unsigned char full[32], after[32];
    const char *names[] = { "update-manifest.txt", "update-manifest.sig", NULL };
    int i;
    for (i = 0; names[i]; i++) {
        CHECK(setup_world(&w, root, names[i], 'a', sk, 7, 1) == 0);
        CHECK(join2(path, sizeof path, w.staged, names[i]) == 0);
        unlink(path);
        CHECK(mkfifo(path, 0644) == 0);
        CHECK(tree_hash(w.p1, NULL, full) == 0);
        fill_cfg(&cfg, &w, pem, 1);
        signal(SIGALRM, apply_fail_hang);
        alarm(2);
        CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
        alarm(0);
        signal(SIGALRM, SIG_DFL);
        CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
        unlink(path);
    }
    CHECK(setup_world(&w, root, "fifo-attempts", 'a', sk, 7, 1) == 0);
    CHECK(join2(path, sizeof path, w.update, "apply.attempts") == 0);
    CHECK(mkfifo(path, 0644) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    signal(SIGALRM, apply_fail_hang);
    alarm(2);
    {
        int rc = pf_upd_apply(&cfg);
        CHECK(rc == PF_UPA_IO || rc == PF_UPA_VERIFY);
    }
    alarm(0);
    signal(SIGALRM, SIG_DFL);
    unlink(path);
    CHECK(setup_world(&w, root, "issued-jump", 'a', sk, 7, 1) == 0);
    CHECK(join2(path, sizeof path, w.floor, "update.issued_at") == 0);
    CHECK(write_file(path, "1\n", 2) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    CHECK(pf_upd_apply(&cfg) == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
}

static int drop_staged_names(const char *dir) {
    static const char *names[] = {
        "zImage", "sun8i-a33-pf1007-emmc.dtb", "uInitrd", "READY", "INSTALL",
        "update-manifest.txt", "update-manifest.sig", "update-keyset.txt",
        "update-keyset.sig", NULL
    };
    char path[512];
    int i;
    for (i = 0; names[i]; i++) {
        if (join2(path, sizeof path, dir, names[i]) != 0) return -1;
        unlink(path);
    }
    return rmdir(dir) == 0 ? 0 : -1;
}

static void test_staged_not_symlink(const char *root, mbedtls_pk_context *sk, const char *pem) {
    struct world w;
    pf_upd_apply_cfg cfg;
    char real[512], path[512];
    unsigned char full[32], after[32], env0[128];
    size_t en = 0;
    int rc;

    CHECK(setup_world(&w, root, "staged-symlink", 'a', sk, 7, 1) == 0);
    CHECK(join2(real, sizeof real, w.base, "staged-real") == 0);
    CHECK(rename(w.staged, real) == 0);
    CHECK(symlink(real, w.staged) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    rc = pf_upd_apply(&cfg);
    if (rc != PF_UPA_IO && rc != PF_UPA_VERIFY) fprintf(stderr, "FAIL staged-not-symlink\n");
    CHECK(rc == PF_UPA_IO || rc == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(w.env.flips == 0);

    CHECK(setup_world(&w, root, "staged-file", 'a', sk, 7, 1) == 0);
    CHECK(drop_staged_names(w.staged) == 0);
    CHECK(write_file(w.staged, "not-a-dir\n", 10) == 0);
    CHECK(tree_hash(w.p1, NULL, full) == 0);
    CHECK(read_file(w.env.path, env0, sizeof env0, &en) == 0);
    fill_cfg(&cfg, &w, pem, 1);
    rc = pf_upd_apply(&cfg);
    if (rc != PF_UPA_IO && rc != PF_UPA_VERIFY) fprintf(stderr, "FAIL staged-not-symlink\n");
    CHECK(rc == PF_UPA_IO || rc == PF_UPA_VERIFY);
    CHECK(tree_hash(w.p1, NULL, after) == 0 && memcmp(full, after, 32) == 0);
    CHECK(env_unchanged(&w, env0, en));
    CHECK(w.env.flips == 0);
    CHECK(join2(path, sizeof path, w.p1, "slot-b/zImage") == 0);
    CHECK(file_is(path, "target-old-z", strlen("target-old-z")));
}

void test_apply(int *n, int *fail) {
    char root[384], pem[512], pem2[512], place[512];
    mbedtls_pk_context sk, sk2;
    int have1 = 0, have2 = 0;
    g_n = n;
    g_fail = fail;
    mbedtls_pk_init(&sk);
    mbedtls_pk_init(&sk2);
    have1 = have2 = 1;
    if (pf_tmp_template(root, sizeof root, "pf1007-apply-XXXXXX") != 0 || !mkdtemp(root)) {
        CHECK(0);
        goto out;
    }
    CHECK(make_p256(&sk) == 0);
    CHECK(make_p256(&sk2) == 0);
    snprintf(pem, sizeof pem, "%s/pub.pem", root);
    snprintf(pem2, sizeof pem2, "%s/other.pem", root);
    snprintf(place, sizeof place, "%s/place.pem", root);
    CHECK(write_pem(&sk, pem) == 0);
    CHECK(write_pem(&sk2, pem2) == 0);
    CHECK(write_file(place, PF_UPD_KEY_PLACEHOLDER "\n", sizeof PF_UPD_KEY_PLACEHOLDER) == 0);
    test_good(root, &sk, pem);
    test_kills(root, &sk, pem);
    test_pending_kept(root, &sk, pem);
    test_refuse(root, &sk, &sk2, pem, pem2, place);
    test_space_and_cut(root, &sk, pem);
    test_readback(root, &sk, pem);
    test_keyset_apply(root);
    test_three_cycles(root, &sk, pem);
    test_attempts_keyed(root, &sk, pem);
    test_apply_symlinks(root, &sk, pem);
    test_apply_nonreg(root, &sk, pem);
    test_staged_not_symlink(root, &sk, pem);
out:
    if (have1) mbedtls_pk_free(&sk);
    if (have2) mbedtls_pk_free(&sk2);
}
