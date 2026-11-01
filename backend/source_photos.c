#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "source_photos.h"

#include "config.h"
#include "show.h"
#include "store.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Crash order: durable tombstone (fsync file and directory), atomic index
   rewrite, drop the open show, unlink exclusive regular files, fsync,
   remove the tombstone, fsync again. A tombstone still present on init
   finishes from the index rewrite. */

#define INDEX_MAX (1u << 20)
#define NAME_CAP 4096

struct name_slot {
    char name[241];
};

static struct pf_show *g_show;

#ifdef PF_TEST
static int g_stop;

void pf_source_photos_test_stop(int phase) { g_stop = phase; }

static int paused(int phase, int allow) { return allow && g_stop == phase; }
#else
static int paused(int phase, int allow) {
    (void)phase;
    (void)allow;
    return 0;
}
#endif

void pf_source_photos_bind_show(struct pf_show *sh) { g_show = sh; }

static int id_ok(const char *s) {
    size_t i, n;
    if (!s) return 0;
    n = strlen(s);
    if (n < 1 || n > 63) return 0;
    for (i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return 0;
    }
    return 1;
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
    if (*n >= NAME_CAP) return -1;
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

static int split_index(const char *buf, size_t len, const char *id, char **keep, size_t *keep_len,
                       struct name_slot *names, int *nnames) {
    char *out;
    size_t used = 0;
    size_t i = 0;
    size_t idn = strlen(id);
    out = (char *)malloc(len + 1);
    if (!out) return -1;
    while (i < len) {
        size_t start = i;
        size_t nul_at = (size_t)-1;
        size_t tab_at = (size_t)-1;
        size_t rec_end, line_end, j;
        int drop = 0;
        while (i < len && buf[i] != '\n') {
            if (buf[i] == '\0' && nul_at == (size_t)-1) nul_at = i;
            i++;
        }
        rec_end = i;
        line_end = i;
        if (i < len && buf[i] == '\n') {
            line_end = i + 1;
            i++;
        }
        for (j = start; j < rec_end; j++) {
            if (buf[j] == '\0') break;
            if (buf[j] == '\t') {
                tab_at = j;
                break;
            }
        }
        if (tab_at != (size_t)-1 && tab_at - start == idn && memcmp(buf + start, id, idn) == 0) {
            drop = 1;
            if (nul_at == (size_t)-1) {
                const char *nm = buf + tab_at + 1;
                size_t nlen = rec_end - (tab_at + 1);
                if (name_push(names, nnames, nm, nlen) < 0) {
                    free(out);
                    return -1;
                }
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

static int take_tomb_names(const char *buf, size_t len, struct name_slot *names, int *nnames) {
    size_t i = 0;
    if (!buf || !len) return 0;
    while (i < len) {
        size_t start = i;
        while (i < len && buf[i] != '\n' && buf[i] != '\0') i++;
        if (i < len && buf[i] == '\0') {
            while (i < len && buf[i] != '\n') i++;
            if (i < len && buf[i] == '\n') i++;
            continue;
        }
        if (name_push(names, nnames, buf + start, i - start) < 0) return -1;
        if (i < len && buf[i] == '\n') i++;
    }
    return 0;
}

static int index_names(const char *buf, size_t len, const char *name) {
    size_t i = 0;
    size_t nn;
    if (!buf || !name) return 0;
    nn = strlen(name);
    while (i < len) {
        size_t start = i;
        size_t tab = (size_t)-1;
        size_t j;
        while (i < len && buf[i] != '\n') i++;
        for (j = start; j < i; j++) {
            if (buf[j] == '\0') {
                tab = (size_t)-1;
                break;
            }
            if (buf[j] == '\t' && tab == (size_t)-1) tab = j;
        }
        if (tab != (size_t)-1) {
            const char *nm = buf + tab + 1;
            size_t nlen = i - (tab + 1);
            if (nlen == nn && memcmp(nm, name, nn) == 0 && component_ok_n(nm, nlen)) return 1;
        }
        if (i < len && buf[i] == '\n') i++;
    }
    return 0;
}

static int referenced(int sources_fd, const char *name) {
    char *buf = NULL;
    size_t len = 0;
    int hit = 0;
    if (load_index(sources_fd, &buf, &len) != 0) return -1;
    hit = index_names(buf, len, name);
    free(buf);
    return hit;
}

static int ends_with(const char *s, const char *suf) {
    size_t n, m;
    if (!s || !suf) return 0;
    n = strlen(s);
    m = strlen(suf);
    return n >= m && memcmp(s + n - m, suf, m) == 0;
}

static void drop_show(const char *photo, const char *id, const struct name_slot *names, int nnames,
                      int sources_fd) {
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
        if (referenced(sources_fd, names[i].name)) continue;
        w = snprintf(storage[nlands], 512, "%s/sources/%s/%s", photo, id, names[i].name);
        if (w < 0 || w >= 512) continue;
        lands[nlands] = storage[nlands];
        nlands++;
    }
    pf_show_drop_lands(g_show, lands, nlands); /* SHOW_DROP */
    free(lands);
    free(storage);
}

static int tomb_text(const struct name_slot *names, int nnames, char **out, size_t *out_len) {
    size_t cap = (size_t)nnames * 242u + 1u;
    char *buf;
    size_t used = 0;
    int i;
    buf = (char *)malloc(cap);
    if (!buf) return -1;
    for (i = 0; i < nnames; i++) {
        int w = snprintf(buf + used, cap - used, "%s\n", names[i].name);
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

static int finish_id(const char *photo, int sources_fd, const char *id, int allow_stop) {
    int src_fd = -1;
    int rc = -1;
    int have_tomb = 0;
    int nnames = 0;
    int i;
    int stopped = 0;
    char *index_buf = NULL;
    size_t index_len = 0;
    char *keep = NULL;
    size_t keep_len = 0;
    char *tbuf = NULL;
    size_t tlen = 0;
    char *body = NULL;
    size_t body_len = 0;
    struct name_slot *names;
    struct stat st;

    names = (struct name_slot *)calloc(NAME_CAP, sizeof *names);
    if (!names) return -1;
    if (!component_ok(id)) goto done;
    src_fd = openat(sources_fd, id, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (src_fd < 0) {
        if (errno != ENOENT) goto done;
        if (load_index(sources_fd, &index_buf, &index_len) != 0) goto done;
        if (split_index(index_buf, index_len, id, &keep, &keep_len, names, &nnames) != 0) goto done;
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
    if (split_index(index_buf, index_len, id, &keep, &keep_len, names, &nnames) != 0) goto done;
    if (have_tomb) {
        if (read_at(src_fd, "tombstone", &tbuf, &tlen) != 0) goto done;
        if (take_tomb_names(tbuf, tlen, names, &nnames) != 0) goto done;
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
        if (tomb_text(names, nnames, &body, &body_len) != 0) goto done;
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
    drop_show(photo, id, names, nnames, sources_fd);
    {
        char *check = NULL;
        size_t check_len = 0;
        if (load_index(sources_fd, &check, &check_len) != 0) {
            rc = 1;
            goto done;
        }
        free(check);
    }
    for (i = 0; i < nnames; i++) {
        int ur;
        if (strcmp(names[i].name, "tombstone") == 0 || strcmp(names[i].name, "tombstone.tmp") == 0)
            continue;
        {
            int ref = referenced(sources_fd, names[i].name);
            if (ref < 0) {
                rc = 1;
                goto done;
            }
            if (ref) continue; /* SHARED_REF */
        }
        ur = unlink_owned(src_fd, names[i].name);
        if (ur < 0) {
            rc = 1;
            goto done;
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
    free(body);
    free(tbuf);
    free(keep);
    free(index_buf);
    free(names);
    if (src_fd >= 0) close(src_fd);
    return rc;
}

static int open_photo(char *photo, size_t n, int *photo_fd, int *sources_fd) {
    *photo_fd = -1;
    *sources_fd = -1;
    if (pf_config_resolve_photo_dir(NULL, photo, n) != 0) return -1;
    *photo_fd = open(photo, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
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

int pf_source_photos_remove(const char *id) {
    char photo[512];
    int photo_fd = -1;
    int sources_fd = -1;
    int opened;
    int rc;
    if (!id_ok(id) || strcmp(id, "kept") == 0) return 0;
    opened = open_photo(photo, sizeof photo, &photo_fd, &sources_fd);
    if (opened <= 0) return opened;
    rc = finish_id(photo, sources_fd, id, 1);
    close(sources_fd);
    close(photo_fd);
    return rc;
}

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
        close(src);
        if (rc != 0 || !S_ISREG(st.st_mode)) continue;
        if (finish_id(photo, sources_fd, id, 0) == 0) pf_store_source_remove(id);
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

static int index_has_line(const char *buf, size_t len, const char *id, const char *name) {
    size_t i = 0;
    size_t idn = strlen(id);
    size_t nn = strlen(name);
    while (i < len) {
        size_t start = i;
        size_t rec;
        while (i < len && buf[i] != '\n') i++;
        rec = i - start;
        if (rec == idn + 1 + nn && memcmp(buf + start, id, idn) == 0 && buf[start + idn] == '\t' &&
            memcmp(buf + start + idn + 1, name, nn) == 0)
            return 1;
        if (i < len && buf[i] == '\n') i++;
    }
    return 0;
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
    photo_fd = open(photo_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (photo_fd < 0) goto out;
    sources_fd = ensure_subdir(photo_fd, "sources");
    if (sources_fd < 0) goto out;
    if (strcmp(id, "kept") != 0) {
        id_fd = ensure_subdir(sources_fd, id);
        if (id_fd < 0) goto out;
    }
    if (load_index(sources_fd, &buf, &len) != 0) goto out;
    if (index_has_line(buf, len, id, name)) {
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

int pf_source_photos_named(const char *photo_dir, const char *name) {
    int photo_fd = -1;
    int sources_fd = -1;
    char *buf = NULL;
    size_t len = 0;
    int hit = 0;
    if (!photo_dir || !photo_dir[0] || !component_ok(name)) return 0;
    photo_fd = open(photo_dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (photo_fd < 0) return 0;
    sources_fd = openat(photo_fd, "sources", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (sources_fd < 0) {
        close(photo_fd);
        return 0;
    }
    if (load_index(sources_fd, &buf, &len) == 0) hit = index_names(buf, len, name);
    free(buf);
    close(sources_fd);
    close(photo_fd);
    return hit;
}
