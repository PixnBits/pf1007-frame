#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "source_photos.h"

#include "config.h"
#include "share_link.h"
#include "share_secret.h"
#include "show.h"
#include "store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Crash order: durable tombstone (fsync file and directory), atomic index
   rewrite, drop the open show, unlink exclusive regular files, fsync,
   remove the tombstone, fsync again. A valid tombstone still present on
   init finishes the full source drop. The first tombstone line is
   PFSP, version 1, the source id, and the source generation. A file
   that does not match is logged, renamed to tombstone.rejected, and is
   not used to delete photos. */

#define INDEX_MAX (1u << 20)
#define NAME_CAP 16384

struct name_slot {
    char name[241];
};

static struct pf_show *g_show;
static void (*g_recover_fn)(const char *id);

#ifdef PF_TEST
static int g_stop;
static int g_name_cap = NAME_CAP;

void pf_source_photos_test_stop(int phase) { g_stop = phase; }

void pf_source_photos_test_cap(int n) {
    g_name_cap = (n > 0 && n <= NAME_CAP) ? n : NAME_CAP;
}

static int paused(int phase, int allow) { return allow && g_stop == phase; }

static int name_limit(void) { return g_name_cap; }
#else
static int paused(int phase, int allow) {
    (void)phase;
    (void)allow;
    return 0;
}

static int name_limit(void) { return NAME_CAP; }
#endif

void pf_source_photos_bind_show(struct pf_show *sh) { g_show = sh; }

static int id_ok_n(const char *s, size_t n) {
    size_t i;
    if (!s || n < 1 || n > 63) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return 0;
    }
    return 1;
}

static int id_ok(const char *s) {
    if (!s) return 0;
    return id_ok_n(s, strlen(s));
}

static int component_ok_n(const char *s, size_t n) {
    size_t i;
    if (!s || n < 1 || n > 240) return 0;
    if (n == 1 && s[0] == '.') return 0;
    if (n == 2 && s[0] == '.' && s[1] == '.') return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' || c == '\\' || c < 0x20 || c == 0x7f) return 0;
    }
    return 1;
}

static int component_ok(const char *s) {
    if (!s) return 0;
    return component_ok_n(s, strlen(s));
}

struct root_note {
    char id[64];
    char name[241];
};

static struct root_note g_root_notes[128];
static int g_root_n;

void pf_source_photos_note_root(const char *id, const char *name) {
    if (!id_ok(id) || !component_ok(name) || g_root_n >= 128) return;
    snprintf(g_root_notes[g_root_n].id, sizeof g_root_notes[0].id, "%s", id);
    snprintf(g_root_notes[g_root_n].name, sizeof g_root_notes[0].name, "%s", name);
    g_root_n++;
}

static int fsync_fd(int fd) {
    int rc;
    do {
        rc = fsync(fd);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

static int name_push(struct name_slot *names, int *n, const char *s, size_t len) {
    int i;
    if (!component_ok_n(s, len)) return 0;
    for (i = 0; i < *n; i++) {
        if (strlen(names[i].name) == len && memcmp(names[i].name, s, len) == 0) return 0;
    }
    if (*n >= name_limit()) return -2;
    memcpy(names[*n].name, s, len);
    names[*n].name[len] = 0;
    (*n)++;
    return 0;
}

/* 0 unlinked a regular file. 1 refused. 2 already absent. -1 error. */
static int unlink_owned(int dfd, const char *name) {
    /* OWNED_UNLINK */
    struct stat st;
    if (!component_ok(name)) return 1;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) return 2;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) return 1; /* REFUSE_SYMLINK */
    if (unlinkat(dfd, name, 0) != 0) {
        if (errno == ENOENT) return 2;
        return -1;
    }
    return 0;
}

static int read_at(int dfd, const char *name, char **out, size_t *out_len) {
    struct stat st;
    int fd = -1;
    char *buf = NULL;
    size_t off = 0;
    *out = NULL;
    *out_len = 0;
    if (!component_ok(name)) return -1;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) return 0;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) return -1;
    if (st.st_size < 0 || (unsigned long long)st.st_size > INDEX_MAX) return -1;
    fd = openat(dfd, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    buf = (char *)malloc((size_t)st.st_size + 1);
    if (!buf) {
        close(fd);
        return -1;
    }
    while (off < (size_t)st.st_size) {
        ssize_t r = read(fd, buf + off, (size_t)st.st_size - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            free(buf);
            close(fd);
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    close(fd);
    buf[off] = 0;
    *out = buf;
    *out_len = off;
    return 0;
}

static int load_index(int sources_fd, char **buf, size_t *len) {
    if (read_at(sources_fd, "index", buf, len) != 0) return -1;
    if (!*buf) {
        *buf = (char *)calloc(1, 1);
        *len = 0;
        if (!*buf) return -1;
    }
    return 0;
}

static int write_replace(int dfd, const char *final_name, const char *tmp_name, const void *data,
                         size_t len) {
    struct stat st;
    int fd = -1;
    size_t off = 0;
    int rc = -1;
    const char *doomed = tmp_name;
    if (!component_ok(final_name) || !component_ok(tmp_name)) return -1;
    if (fstatat(dfd, final_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) return -1;
    } else if (errno != ENOENT) {
        return -1;
    }
    if (fstatat(dfd, tmp_name, &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) return -1;
        if (unlinkat(dfd, tmp_name, 0) != 0) return -1;
    } else if (errno != ENOENT) {
        return -1;
    }
    fd = openat(dfd, tmp_name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    while (off < len) {
        ssize_t w = write(fd, (const char *)data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            goto out;
        }
        off += (size_t)w;
    }
    if (fsync_fd(fd) != 0) goto out;
    if (close(fd) != 0) {
        fd = -1;
        goto out;
    }
    fd = -1;
    if (renameat(dfd, tmp_name, dfd, final_name) != 0) goto out;
    doomed = NULL;
    if (fsync_fd(dfd) != 0) goto out;
    rc = 0;
out:
    if (fd >= 0) close(fd);
    if (doomed && rc != 0) unlinkat(dfd, doomed, 0);
    return rc;
}

static int rec_fields(const char *buf, size_t start, size_t rec_end, int has_nl, const char **idp,
                      size_t *idn, const char **nmp, size_t *nn) {
    size_t tab = (size_t)-1;
    size_t j;
    if (!has_nl) return 0; /* LINE_COMPLETE */
    for (j = start; j < rec_end; j++) {
        if (buf[j] == '\0') return 0;
        if (buf[j] == '\t') {
            if (tab != (size_t)-1) return 0;
            tab = j;
        }
    }
    if (tab == (size_t)-1) return 0;
    *idp = buf + start;
    *idn = tab - start;
    *nmp = buf + tab + 1;
    *nn = rec_end - (tab + 1);
    if (!id_ok_n(*idp, *idn) || !component_ok_n(*nmp, *nn)) return 0;
    return 1;
}

static int rec_own_prefix(const char *buf, size_t start, size_t rec_end, const char *id) {
    size_t idn;
    if (!id) return 0;
    idn = strlen(id);
    if (rec_end < start || rec_end - start < idn) return 0;
    if (memcmp(buf + start, id, idn) != 0) return 0;
    if (rec_end - start == idn) return 1;
    return buf[start + idn] == '\t';
}

static void log_index_line_once(int *logged) {
    if (logged && !*logged) {
        fprintf(stderr, "pf1007: source index line skipped\n");
        *logged = 1;
    }
}

static int split_index(const char *buf, size_t len, const char *id, char **keep, size_t *keep_len,
                       struct name_slot *names, int *nnames) {
    char *out;
    size_t used = 0;
    size_t i = 0;
    size_t idn = strlen(id);
    int logged = 0;
    out = (char *)malloc(len + 1);
    if (!out) return -1;
    while (i < len) {
        size_t start = i;
        size_t rec_end, line_end;
        int has_nl = 0;
        int drop = 0;
        const char *rid = NULL;
        const char *rnm = NULL;
        size_t ridn = 0, rnn = 0;
        while (i < len && buf[i] != '\n') i++;
        rec_end = i;
        line_end = i;
        if (i < len && buf[i] == '\n') {
            has_nl = 1;
            line_end = i + 1;
            i++;
        }
        if (!has_nl && rec_own_prefix(buf, start, rec_end, id)) { /* LINE_COMPLETE */
            log_index_line_once(&logged);
            free(out);
            return -1;
        }
        if (!rec_fields(buf, start, rec_end, has_nl, &rid, &ridn, &rnm, &rnn)) {
            log_index_line_once(&logged);
            if (has_nl && rec_own_prefix(buf, start, rec_end, id)) drop = 1;
        } else if (ridn == idn && memcmp(rid, id, idn) == 0) {
            drop = 1;
            if (name_push(names, nnames, rnm, rnn) < 0) {
                free(out);
                return -2;
            }
        }
        if (!drop) {
            size_t n = line_end - start;
            if (used + n > INDEX_MAX) {
                free(out);
                return -1;
            }
            memcpy(out + used, buf + start, n);
            used += n;
        }
    }
    *keep = out;
    *keep_len = used;
    return 0;
}

/* 1 names applied. -1 malformed, and names pushed from this file are not
   meaningful. -2 the name table is full. */
static int take_tomb_names(const char *buf, size_t len, const char *id, struct name_slot *names,
                           int *nnames, int *gen_out) {
    size_t i = 0;
    int line_no = 0;
    char expect[80];
    int ew;
    if (gen_out) *gen_out = 0;
    if (!buf || !len || !id) return -1;
    ew = snprintf(expect, sizeof expect, "PFSP\t1\t%s", id);
    if (ew < 0 || (size_t)ew >= sizeof expect) return -1;
    while (i < len) {
        size_t start = i;
        int saw_nul = 0;
        while (i < len && buf[i] != '\n') {
            if (buf[i] == '\0') saw_nul = 1;
            i++;
        }
        if (saw_nul) return -1;
        if (line_no == 0) {
            size_t rec = i - start;
            if (rec < (size_t)ew || memcmp(buf + start, expect, (size_t)ew) != 0) return -1;
            if (rec == (size_t)ew) {
                if (gen_out) *gen_out = 0;
            } else if (buf[start + (size_t)ew] == '\t') {
                int gen = 0;
                size_t k;
                if (rec == (size_t)ew + 1) return -1;
                for (k = (size_t)ew + 1; k < rec; k++) {
                    char c = buf[start + k];
                    if (c < '0' || c > '9') return -1;
                    if (gen > (INT_MAX - (c - '0')) / 10) return -1;
                    gen = gen * 10 + (c - '0');
                }
                if (gen_out) *gen_out = gen;
            } else {
                return -1;
            }
        } else if (i > start) {
            int np;
            if (!component_ok_n(buf + start, i - start)) return -1;
            np = name_push(names, nnames, buf + start, i - start);
            if (np < 0) return -2;
        }
        line_no++;
        if (i < len && buf[i] == '\n') i++;
    }
    if (line_no < 1) return -1;
    return 1;
}

static int tomb_names_checked(const char *buf, size_t len, const char *id, struct name_slot *names,
                              int *nnames) {
    int tomb_gen = 0;
    int tr = take_tomb_names(buf, len, id, names, nnames, &tomb_gen);
    if (tr != 1) return tr;
    {
        be_source_t row;
        if (pf_store_source_find(id, &row) == 0 && tomb_gen != row.generation) { /* GEN_CHECK */
            return -1;
        }
    }
    return 1;
}

static int name_held(const char *buf, size_t len, const char *name) {
    size_t i = 0;
    size_t nn;
    if (!buf || !name) return 0;
    nn = strlen(name);
    while (i < len) {
        size_t start = i;
        size_t rec_end;
        int has_nl = 0;
        const char *rid = NULL;
        const char *rnm = NULL;
        size_t ridn = 0, rnn = 0;
        while (i < len && buf[i] != '\n') i++;
        rec_end = i;
        if (i < len && buf[i] == '\n') {
            has_nl = 1;
            i++;
        }
        if (!rec_fields(buf, start, rec_end, has_nl, &rid, &ridn, &rnm, &rnn)) continue;
        if (rnn == nn && memcmp(rnm, name, nn) == 0) return 1;
    }
    return 0;
}

static int pair_named(const char *buf, size_t len, const char *id, const char *name) {
    size_t i = 0;
    size_t idn;
    size_t nn;
    if (!buf || !id || !name) return 0;
    idn = strlen(id);
    nn = strlen(name);
    while (i < len) {
        size_t start = i;
        size_t rec_end;
        int has_nl = 0;
        const char *rid = NULL;
        const char *rnm = NULL;
        size_t ridn = 0, rnn = 0;
        while (i < len && buf[i] != '\n') i++;
        rec_end = i;
        if (i < len && buf[i] == '\n') {
            has_nl = 1;
            i++;
        }
        if (!rec_fields(buf, start, rec_end, has_nl, &rid, &ridn, &rnm, &rnn)) continue;
        /* ID_NAME_KEY */
        if (ridn == idn && rnn == nn && memcmp(rid, id, idn) == 0 && memcmp(rnm, name, nn) == 0)
            return 1;
    }
    return 0;
}

static int ends_with(const char *s, const char *suf) {
    size_t n, m;
    if (!s || !suf) return 0;
    n = strlen(s);
    m = strlen(suf);
    return n >= m && memcmp(s + n - m, suf, m) == 0;
}

static void wipe_mem(void *p, size_t n) {
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

/* 1 copied, 0 absent, -1 present but it does not fit. */
static int conf_value(const char *buf, const char *key, char *out, size_t n) {
    size_t klen;
    const char *p;
    if (!buf || !key || !out || n == 0) return -1;
    out[0] = 0;
    klen = strlen(key);
    p = buf;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > klen && memcmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = len - (klen + 1);
            if (vlen && p[klen + vlen] == '\r') vlen--;
            if (vlen >= n) return -1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = 0;
            return 1;
        }
        if (!nl) break;
        p = nl + 1;
    }
    return 0;
}

static int sy_share_code_ok(const char *s) {
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 6 || n > 64) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            return 0;
    }
    return 1;
}

/* 0 and id set when secrets/synology.conf names one Synology source.
   share_url wins. Otherwise both qc_id and sharing_id are required. */
static int sy_configured_id(char *id, size_t n) {
    char buf[512];
    char url[257];
    char qc[64];
    char share[65];
    pf_share_link_t link;
    int ur, qr, sr;
    int rc;
    if (!id || n < 2) return -1;
    id[0] = 0;
    rc = pf_share_secret_read("secrets/synology.conf", buf, sizeof buf, NULL);
    if (rc != 0) return -1;
    ur = conf_value(buf, "share_url", url, sizeof url);
    if (ur < 0) {
        wipe_mem(buf, sizeof buf);
        return -1;
    }
    if (ur == 1) {
        int ok = pf_share_link_normalize(url, &link) == PF_LINK_OK && id_ok(link.qc_id) &&
                 strlen(link.qc_id) < n;
        if (ok) memcpy(id, link.qc_id, strlen(link.qc_id) + 1);
        wipe_mem(&link, sizeof link);
        wipe_mem(url, sizeof url);
        wipe_mem(buf, sizeof buf);
        return ok ? 0 : -1;
    }
    qr = conf_value(buf, "qc_id", qc, sizeof qc);
    sr = conf_value(buf, "sharing_id", share, sizeof share);
    wipe_mem(buf, sizeof buf);
    if (qr == 1 && sr == 1 && id_ok(qc) && sy_share_code_ok(share) && strlen(qc) < n)
        memcpy(id, qc, strlen(qc) + 1);
    wipe_mem(qc, sizeof qc);
    wipe_mem(share, sizeof share);
    return id[0] ? 0 : -1;
}

static int sy_id_is_configured(const char *id) {
    char cfg[64];
    if (!id || !id[0]) return 0;
    if (sy_configured_id(cfg, sizeof cfg) != 0) return 0;
    /* SY_ROOT_ID */
    return strcmp(cfg, id) == 0;
}

static int source_gen(const char *id) {
    be_source_t row;
    if (!id || pf_store_source_find(id, &row) != 0) return 0;
    return row.generation;
}

static int mark_ok(int src_fd, const char *id) {
    char *buf = NULL;
    size_t len = 0;
    char expect[96];
    int w;
    int gen;
    struct stat st;
    if (src_fd < 0 || !id) return 0;
    if (fstatat(src_fd, "sy-root.mark", &st, AT_SYMLINK_NOFOLLOW) != 0) return 0;
    if (!S_ISREG(st.st_mode)) return 0;
    gen = source_gen(id);
    w = snprintf(expect, sizeof expect, "%s\t%d\n", id, gen);
    if (w < 0 || (size_t)w >= sizeof expect) return 0;
    if (read_at(src_fd, "sy-root.mark", &buf, &len) != 0 || !buf) return 0;
    {
        int ok = (len == (size_t)w && memcmp(buf, expect, (size_t)w) == 0); /* MARK_VERIFY */
        free(buf);
        return ok;
    }
}

static int sy_root_ok(int src_fd, const char *id) {
    if (sy_id_is_configured(id)) return 1;
    return mark_ok(src_fd, id);
}

static int root_owned(const char *id, const char *name, int sy_ok) {
    if (!name) return 0;
    if (strncmp(name, "sy-", 3) == 0) return sy_ok;
    if (!id) return 0;
    {
        int i;
        for (i = 0; i < g_root_n; i++) {
            if (strcmp(g_root_notes[i].id, id) == 0 && strcmp(g_root_notes[i].name, name) == 0)
                return 1;
        }
    }
    return 0;
}

static void drop_show(const char *photo, const char *id, const struct name_slot *names, int nnames,
                      const char *idx, size_t idx_len) {
    char (*storage)[512];
    const char **lands;
    int nlands = 0;
    int i;
    if (!g_show || !photo || !id) return;
    storage = (char (*)[512])calloc(256, 512);
    lands = (const char **)calloc(256, sizeof *lands);
    if (!storage || !lands) {
        free(storage);
        free(lands);
        return;
    }
    for (i = 0; i < nnames && nlands < 256; i++) {
        int w;
        if (!ends_with(names[i].name, ".land.jpg")) continue;
        if (pair_named(idx, idx_len, "kept", names[i].name)) continue;
        w = snprintf(storage[nlands], 512, "%s/sources/%s/%s", photo, id, names[i].name);
        if (w < 0 || w >= 512) continue;
        lands[nlands] = storage[nlands];
        nlands++;
    }
    pf_show_drop_lands(g_show, lands, nlands); /* SHOW_DROP */
    free(lands);
    free(storage);
}

static int tomb_text(const char *id, int gen, const struct name_slot *names, int nnames, char **out,
                     size_t *out_len) {
    size_t cap = 96u + (size_t)nnames * 242u + 1u;
    char *buf;
    size_t used = 0;
    int i;
    int w;
    buf = (char *)malloc(cap);
    if (!buf) return -1;
    w = snprintf(buf, cap, "PFSP\t1\t%s\t%d\n", id, gen);
    if (w < 0 || (size_t)w >= cap) {
        free(buf);
        return -1;
    }
    used = (size_t)w;
    for (i = 0; i < nnames; i++) {
        w = snprintf(buf + used, cap - used, "%s\n", names[i].name);
        if (w < 0 || (size_t)w >= cap - used) {
            free(buf);
            return -1;
        }
        used += (size_t)w;
    }
    *out = buf;
    *out_len = used;
    return 0;
}

static int unlink_tombstone(int src_fd) {
    struct stat st;
    if (fstatat(src_fd, "tombstone", &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) return 0;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) return -1;
    if (unlinkat(src_fd, "tombstone", 0) != 0 && errno != ENOENT) return -1;
    return 0;
}

static int quarantine_tomb(int src_fd) {
    struct stat st;
    if (fstatat(src_fd, "tombstone", &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) return 0;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) return -1;
    if (fstatat(src_fd, "tombstone.rejected", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) return -1;
        if (unlinkat(src_fd, "tombstone.rejected", 0) != 0 && errno != ENOENT) return -1;
    } else if (errno != ENOENT) {
        return -1;
    }
    if (renameat(src_fd, "tombstone", src_fd, "tombstone.rejected") != 0) return -1; /* TOMB_QUARANTINE */
    return fsync_fd(src_fd);
}

/* 0 gone or never there. -1 when the name is a directory or unlink fails.
   A symlink is removed as itself. */
static int drop_name(int dfd, const char *name) {
    struct stat st;
    if (fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) return 0;
        return -1;
    }
    if (S_ISDIR(st.st_mode)) return -1;
    if (unlinkat(dfd, name, 0) != 0 && errno != ENOENT) return -1;
    return 0;
}

static int finish_id(const char *photo, int photo_fd, int sources_fd, const char *id,
                     int allow_stop) {
    int src_fd = -1;
    int rc = -1;
    int have_tomb = 0;
    int nnames = 0;
    int i;
    int stopped = 0;
    int sy_ok = 0;
    char *index_buf = NULL;
    size_t index_len = 0;
    char *keep = NULL;
    size_t keep_len = 0;
    char *tbuf = NULL;
    size_t tlen = 0;
    char *body = NULL;
    size_t body_len = 0;
    char *check = NULL;
    size_t check_len = 0;
    struct name_slot *names;
    struct stat st;

    names = (struct name_slot *)calloc(NAME_CAP, sizeof *names);
    if (!names) return -1;
    if (!component_ok(id)) goto done;
    src_fd = openat(sources_fd, id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (src_fd < 0) {
        int sr;
        if (errno != ENOENT) goto done;
        if (load_index(sources_fd, &index_buf, &index_len) != 0) goto done;
        sr = split_index(index_buf, index_len, id, &keep, &keep_len, names, &nnames);
        if (sr == -2) {
            rc = -2;
            goto done;
        }
        if (sr != 0) goto done;
        if (write_replace(sources_fd, "index", "index.tmp", keep, keep_len) != 0) goto done;
        rc = 0;
        goto done;
    }
    if (fstatat(src_fd, "tombstone", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) goto done;
        have_tomb = 1;
    } else if (errno != ENOENT) {
        goto done;
    }
    if (load_index(sources_fd, &index_buf, &index_len) != 0) goto done;
    {
        int sr = split_index(index_buf, index_len, id, &keep, &keep_len, names, &nnames);
        if (sr == -2) {
            rc = -2;
            goto done;
        }
        if (sr != 0) goto done;
    }
    if (have_tomb) {
        int n_index = nnames;
        int tr;
        if (read_at(src_fd, "tombstone", &tbuf, &tlen) != 0) goto done;
        tr = tomb_names_checked(tbuf, tlen, id, names, &nnames);
        if (tr == -2) {
            rc = -2;
            goto done;
        }
        if (tr != 1) {
            fprintf(stderr, "pf1007: source tombstone rejected\n");
            nnames = n_index;
            if (!allow_stop) {
                rc = -1;
                goto done;
            }
            if (quarantine_tomb(src_fd) != 0) {
                rc = -1;
                goto done;
            }
            have_tomb = 0;
        }
    }
    if (nnames == 0) {
        if (write_replace(sources_fd, "index", "index.tmp", keep, keep_len) != 0) {
            rc = have_tomb ? 1 : -1;
            goto done;
        }
        if (have_tomb) {
            if (unlink_tombstone(src_fd) != 0 || fsync_fd(src_fd) != 0) {
                rc = 1;
                goto done;
            }
        }
        rc = 0;
        goto done;
    }
    if (!have_tomb) {
        if (tomb_text(id, source_gen(id), names, nnames, &body, &body_len) != 0) goto done;
        if (write_replace(src_fd, "tombstone", "tombstone.tmp", body, body_len) != 0) goto done;
        have_tomb = 1;
    }
    if (paused(1, allow_stop)) {
        rc = 1;
        goto done;
    }
    if (write_replace(sources_fd, "index", "index.tmp", keep, keep_len) != 0) {
        rc = 1;
        goto done;
    }
    if (load_index(sources_fd, &check, &check_len) != 0) {
        rc = 1;
        goto done;
    }
    drop_show(photo, id, names, nnames, check, check_len);
    sy_ok = sy_root_ok(src_fd, id);
    for (i = 0; i < nnames; i++) {
        int ur = 2;
        int held;
        if (strcmp(names[i].name, "tombstone") == 0 || strcmp(names[i].name, "tombstone.tmp") == 0 ||
            strcmp(names[i].name, "sy-root.mark") == 0 || strcmp(names[i].name, "sy-root.mark.tmp") == 0)
            continue;
        held = name_held(check, check_len, names[i].name); /* SHARED_REF */
        if (!pair_named(check, check_len, "kept", names[i].name)) {
            ur = unlink_owned(src_fd, names[i].name);
            if (ur < 0) {
                rc = 1;
                goto done;
            }
        }
        /* SHARED_ROOT_ONLY */
        if (!held && root_owned(id, names[i].name, sy_ok)) { /* ROOT_OWNED */
            int root = unlink_owned(photo_fd, names[i].name);
            if (root < 0) {
                rc = 1;
                goto done;
            }
        }
        if (ur == 0 && paused(2, allow_stop)) {
            stopped = 1;
            break;
        }
    }
    if (stopped) {
        rc = 1;
        goto done;
    }
    if (fsync_fd(src_fd) != 0) {
        rc = 1;
        goto done;
    }
    if (unlink_tombstone(src_fd) != 0 || fsync_fd(src_fd) != 0) {
        rc = 1;
        goto done;
    }
    rc = 0;
done:
    if (rc == 0 && src_fd >= 0) {
        if (drop_name(src_fd, "sy-root.mark") != 0 || fsync_fd(src_fd) != 0) rc = 1;
    }
    if (rc == -2) fprintf(stderr, "pf1007: remove stopped, photo list is full\n");
    free(body);
    free(tbuf);
    free(keep);
    free(index_buf);
    free(check);
    free(names);
    if (src_fd >= 0) close(src_fd);
    return rc;
}

/* Every component is opened with O_NOFOLLOW|O_DIRECTORY, from / or the
   working directory. A symlink anywhere in the path fails closed. */
static int open_dir_walk(const char *path) {
    int fd;
    const char *p;
    if (!path || !path[0]) {
        errno = EINVAL;
        return -1;
    }
    if (path[0] == '/') {
        fd = open("/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        p = path + 1;
    } else {
        fd = open(".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        p = path;
    }
    if (fd < 0) return -1;
    while (*p) {
        char comp[256];
        size_t n = 0;
        int next;
        int err;
        while (*p == '/') p++;
        if (!*p) break;
        while (p[n] && p[n] != '/') {
            if (n + 1 >= sizeof comp) {
                close(fd);
                errno = ENAMETOOLONG;
                return -1;
            }
            comp[n] = p[n];
            n++;
        }
        comp[n] = 0;
        p += n;
        if (n == 1 && comp[0] == '.') continue;
        if (n == 2 && comp[0] == '.' && comp[1] == '.') {
            close(fd);
            errno = EPERM;
            return -1;
        }
        next = openat(fd, comp, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* NOFOLLOW_WALK */
        if (next < 0) {
            err = errno;
            close(fd);
            errno = err;
            return -1;
        }
        close(fd);
        fd = next;
    }
    return fd;
}

static int open_photo(char *photo, size_t n, int *photo_fd, int *sources_fd) {
    *photo_fd = -1;
    *sources_fd = -1;
    if (pf_config_resolve_photo_dir(NULL, photo, n) != 0) return -1;
    *photo_fd = open_dir_walk(photo);
    if (*photo_fd < 0) return errno == ENOENT ? 0 : -1;
    *sources_fd = openat(*photo_fd, "sources", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (*sources_fd < 0) {
        int err = errno;
        close(*photo_fd);
        *photo_fd = -1;
        return err == ENOENT ? 0 : -1;
    }
    return 1;
}

static int tomb_acceptable(int src_fd, const char *id);

int pf_source_photos_clear_tomb(const char *id) {
    char photo[512];
    int photo_fd = -1;
    int sources_fd = -1;
    int src_fd = -1;
    int opened;
    int rc = -1;
    struct stat st;
    if (!id_ok(id) || strcmp(id, "kept") == 0) return 0;
    opened = open_photo(photo, sizeof photo, &photo_fd, &sources_fd);
    if (opened == 0) return 0;
    if (opened < 0) return -1;
    src_fd = openat(sources_fd, id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (src_fd < 0) {
        rc = errno == ENOENT ? 0 : -1;
        goto out;
    }
    if (fstatat(src_fd, "tombstone", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        int acc;
        if (!S_ISREG(st.st_mode)) goto out;
        acc = tomb_acceptable(src_fd, id);
        if (acc == -2) goto out;
        if (acc == 1) {
            int fr = finish_id(photo, photo_fd, sources_fd, id, 0); /* TOMB_FINISH_ON_ADD */
            if (fr != 0) goto out;
        }
    } else if (errno != ENOENT) {
        goto out;
    }
    if (drop_name(src_fd, "tombstone") != 0 || drop_name(src_fd, "tombstone.tmp") != 0 ||
        drop_name(src_fd, "sy-root.mark") != 0 || drop_name(src_fd, "sy-root.mark.tmp") != 0 ||
        fsync_fd(src_fd) != 0)
        goto out;
    rc = 0;
out:
    if (src_fd >= 0) close(src_fd);
    if (sources_fd >= 0) close(sources_fd);
    if (photo_fd >= 0) close(photo_fd);
    return rc;
}

int pf_source_photos_arm_sy_root(const char *id) {
    char photo[512];
    int photo_fd = -1;
    int sources_fd = -1;
    int src_fd = -1;
    int opened;
    int rc = -1;
    struct stat st;
    if (!sy_id_is_configured(id)) return 0;
    if (!id_ok(id) || strcmp(id, "kept") == 0) return 0;
    opened = open_photo(photo, sizeof photo, &photo_fd, &sources_fd);
    if (opened == 0) return 0;
    if (opened < 0) return -1;
    src_fd = openat(sources_fd, id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (src_fd < 0) {
        rc = errno == ENOENT ? 0 : -1;
        goto out;
    }
    if (fstatat(src_fd, "sy-root.mark", &st, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(st.st_mode)) goto out;
    } else if (errno != ENOENT) {
        goto out;
    }
    {
        char body[96];
        int gen = source_gen(id);
        int w = snprintf(body, sizeof body, "%s\t%d\n", id, gen);
        if (w < 0 || (size_t)w >= sizeof body) goto out;
        if (write_replace(src_fd, "sy-root.mark", "sy-root.mark.tmp", body, (size_t)w) != 0)
            goto out;
    }
    rc = 0;
out:
    if (src_fd >= 0) close(src_fd);
    if (sources_fd >= 0) close(sources_fd);
    if (photo_fd >= 0) close(photo_fd);
    return rc;
}

int pf_source_photos_remove(const char *id) {
    char photo[512];
    int photo_fd = -1;
    int sources_fd = -1;
    int opened;
    int rc;
    if (!id_ok(id) || strcmp(id, "kept") == 0) return 0;
    opened = open_photo(photo, sizeof photo, &photo_fd, &sources_fd);
    if (opened <= 0) return opened;
    rc = finish_id(photo, photo_fd, sources_fd, id, 1);
    close(sources_fd);
    close(photo_fd);
    return rc;
}

static int tomb_acceptable(int src_fd, const char *id) {
    char *buf = NULL;
    size_t len = 0;
    struct name_slot *names;
    int nnames = 0;
    int tr;
    if (read_at(src_fd, "tombstone", &buf, &len) != 0) return -1;
    names = (struct name_slot *)calloc(NAME_CAP, sizeof *names);
    if (!names) {
        free(buf);
        return -1;
    }
    tr = tomb_names_checked(buf, len, id, names, &nnames);
    free(names);
    free(buf);
    return tr;
}

void pf_source_photos_set_recover(void (*fn)(const char *id)) { g_recover_fn = fn; }

void pf_source_photos_recover(void) {
    char photo[512];
    int photo_fd = -1;
    int sources_fd = -1;
    int dupfd;
    int opened;
    DIR *dir;
    struct dirent *de;
    opened = open_photo(photo, sizeof photo, &photo_fd, &sources_fd);
    if (opened <= 0) return;
    dupfd = dup(sources_fd);
    if (dupfd < 0) {
        close(sources_fd);
        close(photo_fd);
        return;
    }
    dir = fdopendir(dupfd);
    if (!dir) {
        close(dupfd);
        close(sources_fd);
        close(photo_fd);
        return;
    }
    while ((de = readdir(dir)) != NULL) {
        char id[64];
        size_t idn;
        int src;
        int rc;
        struct stat st;
        idn = strlen(de->d_name);
        if (idn > 63 || !id_ok(de->d_name) || strcmp(de->d_name, "kept") == 0) continue;
        memcpy(id, de->d_name, idn + 1);
        src = openat(sources_fd, id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (src < 0) continue;
        rc = fstatat(src, "tombstone", &st, AT_SYMLINK_NOFOLLOW);
        if (rc != 0 || !S_ISREG(st.st_mode)) {
            close(src);
            continue;
        }
        rc = tomb_acceptable(src, id);
        if (rc == -2) {
            fprintf(stderr, "pf1007: remove stopped, photo list is full\n");
            close(src);
            continue;
        }
        if (rc != 1) {
            fprintf(stderr, "pf1007: source tombstone rejected\n");
            (void)quarantine_tomb(src);
            close(src);
            continue;
        }
        close(src);
        fprintf(stderr, "pf1007: source recovery %s\n", id);
        if (g_recover_fn) {
            g_recover_fn(id);
            continue;
        }
        if (finish_id(photo, photo_fd, sources_fd, id, 0) == 0) pf_store_source_remove(id);
    }
    closedir(dir);
    close(sources_fd);
    close(photo_fd);
}

static int ensure_subdir(int parent, const char *name) {
    if (!component_ok(name)) return -1;
    if (mkdirat(parent, name, 0755) != 0 && errno != EEXIST) return -1;
    return openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
}

int pf_source_photos_add(const char *photo_dir, const char *id, const char *name) {
    int photo_fd = -1;
    int sources_fd = -1;
    int id_fd = -1;
    int rc = -1;
    char *buf = NULL;
    size_t len = 0;
    char *out = NULL;
    char line[320];
    int lw;
    int need_nl;
    size_t out_len;
    if (!photo_dir || !photo_dir[0] || !id_ok(id) || !component_ok(name)) return -1;
    photo_fd = open_dir_walk(photo_dir);
    if (photo_fd < 0) goto out;
    sources_fd = ensure_subdir(photo_fd, "sources");
    if (sources_fd < 0) goto out;
    if (strcmp(id, "kept") != 0) {
        id_fd = ensure_subdir(sources_fd, id);
        if (id_fd < 0) goto out;
    }
    if (load_index(sources_fd, &buf, &len) != 0) goto out;
    if (pair_named(buf, len, id, name)) {
        rc = 0;
        goto out;
    }
    lw = snprintf(line, sizeof line, "%s\t%s\n", id, name);
    if (lw < 0 || (size_t)lw >= sizeof line) goto out;
    need_nl = len > 0 && buf[len - 1] != '\n';
    out_len = len + (size_t)need_nl + (size_t)lw;
    if (out_len > INDEX_MAX) goto out;
    out = (char *)malloc(out_len + 1);
    if (!out) goto out;
    memcpy(out, buf, len);
    if (need_nl) out[len] = '\n';
    memcpy(out + len + (size_t)need_nl, line, (size_t)lw);
    if (write_replace(sources_fd, "index", "index.tmp", out, out_len) != 0) goto out;
    rc = 0;
out:
    free(out);
    free(buf);
    if (id_fd >= 0) close(id_fd);
    if (sources_fd >= 0) close(sources_fd);
    if (photo_fd >= 0) close(photo_fd);
    return rc;
}

int pf_source_photos_keep(const char *photo_dir, const char *name) {
    return pf_source_photos_add(photo_dir, "kept", name);
}

int pf_source_photos_keep_source(const char *id) {
    char photo[512];
    int photo_fd = -1;
    int sources_fd = -1;
    char *buf = NULL;
    size_t len = 0;
    char *keep = NULL;
    size_t keep_len = 0;
    struct name_slot *names = NULL;
    int nnames = 0;
    int opened;
    int i;
    int rc = -1;
    if (!id_ok(id) || strcmp(id, "kept") == 0) return 0;
    opened = open_photo(photo, sizeof photo, &photo_fd, &sources_fd);
    if (opened == 0) return 0;
    if (opened < 0) return -1;
    names = (struct name_slot *)calloc(NAME_CAP, sizeof *names);
    if (!names) goto out;
    if (load_index(sources_fd, &buf, &len) != 0) goto out;
    if (split_index(buf, len, id, &keep, &keep_len, names, &nnames) != 0) goto out;
    rc = 0;
    for (i = 0; i < nnames; i++) {
        if (pf_source_photos_keep(photo, names[i].name) != 0) {
            rc = -1;
            break;
        }
    }
out:
    free(names);
    free(keep);
    free(buf);
    if (sources_fd >= 0) close(sources_fd);
    if (photo_fd >= 0) close(photo_fd);
    return rc;
}

int pf_source_photos_named(const char *photo_dir, const char *name) {
    int photo_fd = -1;
    int sources_fd = -1;
    char *buf = NULL;
    size_t len = 0;
    int hit = 0;
    if (!photo_dir || !photo_dir[0] || !component_ok(name)) return 0;
    photo_fd = open_dir_walk(photo_dir);
    if (photo_fd < 0) return 0;
    sources_fd = openat(photo_fd, "sources", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sources_fd < 0) {
        close(photo_fd);
        return 0;
    }
    if (load_index(sources_fd, &buf, &len) == 0) hit = name_held(buf, len, name);
    free(buf);
    close(sources_fd);
    close(photo_fd);
    return hit;
}
