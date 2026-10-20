#define _POSIX_C_SOURCE 200809L
#include "config.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_dir[512];
static int g_ready;
static int g_fail;
static int g_unreadable;

static void ensure_dir(void) {
    const char *env;
    if (g_ready) return;
    env = getenv("PF_CONFIG_DIR");
    if (!env || !env[0]) env = "/config";
    snprintf(g_dir, sizeof g_dir, "%s", env);
    g_ready = 1;
}

void pf_config_set_dir(const char *dir) {
    char tmp[512];
    if (!dir || !dir[0]) return;
    /* dir may be g_dir. snprintf does not allow that overlap. */
    snprintf(tmp, sizeof tmp, "%s", dir);
    snprintf(g_dir, sizeof g_dir, "%s", tmp);
    g_ready = 1;
}

const char *pf_config_dir(void) {
    ensure_dir();
    return g_dir;
}

void pf_config_debug_fail(int enable) {
    g_fail = enable ? 1 : 0;
}

void pf_config_debug_unreadable(int enable) { g_unreadable = enable ? 1 : 0; }

int pf_config_readable(void) {
    DIR *d;
    if (g_unreadable) return 0;
    ensure_dir();
    d = opendir(g_dir);
    if (d) {
        closedir(d);
        return 1;
    }
    if (errno == ENOENT) return 1;
    return 0;
}

static int mkdir_one(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0 || errno == EEXIST) return 0;
    return -1;
}

/* Create every parent of full, not including the final component. */
static int mkdir_parents(const char *full) {
    char tmp[768];
    size_t n;
    size_t i;
    snprintf(tmp, sizeof tmp, "%s", full);
    n = strlen(tmp);
    for (i = 1; i < n; i++) {
        if (tmp[i] != '/') continue;
        tmp[i] = 0;
        {
            const char *base = strrchr(tmp, '/');
            mode_t mode = 0755;
            base = base ? base + 1 : tmp;
            if (strcmp(base, "secrets") == 0) mode = 0700;
            if (mkdir_one(tmp, mode) != 0) return -1;
        }
        tmp[i] = '/';
    }
    return 0;
}

int pf_config_write(const char *relpath, const void *data, size_t len, int secret) {
    char full[768];
    char tmp[800];
    char parent[768];
    const char *slash;
    int fd = -1;
    int dfd = -1;
    size_t off = 0;
    mode_t mode = secret ? 0600 : 0644;
    int rc = -1;

    if (!relpath || !relpath[0] || (!data && len)) return -1;
    ensure_dir();
    snprintf(full, sizeof full, "%s/%s", g_dir, relpath);
    if (mkdir_parents(full) != 0) return -1;

    slash = strrchr(full, '/');
    if (!slash) return -1;
    memcpy(parent, full, (size_t)(slash - full));
    parent[slash - full] = 0;

    snprintf(tmp, sizeof tmp, "%s/.%s.tmp.%d", parent, slash + 1, (int)getpid());
    /* A crashed writer may have left this name. Pick another if so. */
    fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, mode);
    if (fd < 0) {
        snprintf(tmp, sizeof tmp, "%s/.%s.tmp.%d.%d", parent, slash + 1, (int)getpid(), (int)len);
        fd = open(tmp, O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC, mode);
        if (fd < 0) return -1;
    }

    while (off < len) {
        ssize_t w = write(fd, (const char *)data + off, len - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            goto out;
        }
        off += (size_t)w;
    }
    if (fsync(fd) != 0) goto out;
    if (close(fd) != 0) {
        fd = -1;
        goto out;
    }
    fd = -1;

    if (g_fail) goto out;

    if (rename(tmp, full) != 0) goto out;
    /* rename consumed the temp name. */
    tmp[0] = 0;

    dfd = open(parent, O_RDONLY | O_DIRECTORY);
    if (dfd < 0) goto out;
    if (fsync(dfd) != 0) goto out;
    rc = 0;

out:
    if (fd >= 0) close(fd);
    if (dfd >= 0) close(dfd);
    if (tmp[0] && rc != 0) unlink(tmp);
    return rc;
}

static int read_fd(int fd, char *buf, size_t cap, size_t *out_len) {
    size_t off = 0;
    while (off + 1 < cap) {
        ssize_t r = read(fd, buf + off, cap - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    buf[off] = 0;
    if (out_len) *out_len = off;
    return 0;
}

int pf_config_read(const char *relpath, char *buf, size_t cap, size_t *out_len) {
    char full[768];
    int fd;
    int rc;
    if (!relpath || !buf || cap == 0) return -1;
    ensure_dir();
    snprintf(full, sizeof full, "%s/%s", g_dir, relpath);
    fd = open(full, O_RDONLY);
    if (fd < 0) return -1;
    rc = read_fd(fd, buf, cap, out_len);
    close(fd);
    return rc;
}

int pf_config_read_private(const char *relpath, char *buf, size_t cap, size_t *out_len) {
    char full[768];
    struct stat st;
    int fd;
    int rc;
    if (!relpath || !buf || cap == 0) return -1;
    ensure_dir();
    snprintf(full, sizeof full, "%s/%s", g_dir, relpath);
    fd = open(full, O_RDONLY);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return -1;
    }
    if (!S_ISREG(st.st_mode) || (st.st_mode & 077) != 0 || st.st_uid != geteuid()) {
        close(fd);
        return -2;
    }
    rc = read_fd(fd, buf, cap, out_len);
    close(fd);
    return rc;
}

int pf_config_remove(const char *relpath) {
    char full[768];
    if (!relpath) return -1;
    ensure_dir();
    snprintf(full, sizeof full, "%s/%s", g_dir, relpath);
    if (unlink(full) != 0 && errno != ENOENT) return -1;
    return 0;
}

const char *pf_photo_dir_default(void) { return "/data/photos"; }

static void trim_line(char *s) {
    char *end;
    size_t n;
    if (!s) return;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        n = strlen(s + 1);
        memmove(s, s + 1, n + 1);
    }
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) {
        *--end = 0;
    }
}

int pf_config_resolve_photo_dir(const char *cli, char *out, size_t n) {
    char buf[512];
    size_t len = 0;
    if (!out || n < 2) return -1;
    if (cli && cli[0]) {
        snprintf(out, n, "%s", cli);
        return 0;
    }
    buf[0] = 0;
    if (pf_config_read("photo_dir", buf, sizeof buf, &len) == 0) {
        trim_line(buf);
        if (buf[0]) {
            snprintf(out, n, "%s", buf);
            return 0;
        }
    }
    snprintf(out, n, "%s", pf_photo_dir_default());
    return 0;
}
