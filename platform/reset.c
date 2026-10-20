#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "reset.h"

#include "config.h"
#include "store.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int g_stop;
static int g_fail_config;
static int g_config_saved;
static char g_photo[512];

void pf_reset_test_stop(int stop) { g_stop = stop; }
void pf_reset_test_fail_config(int enable) { g_fail_config = enable ? 1 : 0; }
int pf_reset_config_saved(void) { return g_config_saved; }

void pf_reset_set_photo_dir(const char *dir) {
    if (!dir || !dir[0]) {
        g_photo[0] = 0;
        return;
    }
    snprintf(g_photo, sizeof g_photo, "%s", dir);
}

static int is_dot(const char *name) {
    return name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0));
}

static int write_marker(int erase, const char *phase) {
    char buf[128];
    int n = snprintf(buf, sizeof buf, "v=1\nerase_sources=%d\nphase=%s\n",
                     erase ? 1 : 0, phase);
    if (n < 0 || (size_t)n >= sizeof buf) return -1;
    return pf_config_write("ui/reset.pending", buf, (size_t)n, 0);
}

static int parse_u(const char *s, int *out) {
    int v = 0;
    if (!s || *s < '0' || *s > '9') return -1;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    if (*s != 0) return -1;
    *out = v;
    return 0;
}

static int read_marker(int *erase, char *phase, size_t n) {
    char buf[256];
    char *line;
    char *save = NULL;
    int ver = -1;
    if (!erase || !phase || n == 0) return -1;
    *erase = 0;
    phase[0] = 0;
    if (pf_config_read("ui/reset.pending", buf, sizeof buf, NULL) != 0) return -1;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strncmp(line, "v=", 2) == 0) {
            if (parse_u(line + 2, &ver) != 0) return -1;
        } else if (strncmp(line, "erase_sources=", 14) == 0) {
            int v = 0;
            if (parse_u(line + 14, &v) != 0) return -1;
            *erase = v ? 1 : 0;
        } else if (strncmp(line, "phase=", 6) == 0) {
            snprintf(phase, n, "%s", line + 6);
        }
        line = strtok_r(NULL, "\n", &save);
    }
    if (ver != 1 || phase[0] == 0) return -1;
    return 0;
}

static int write_config(int erase) {
    be_prefs_t prefs;
    const char *orient = "enabled=0\nfixed=R0\n";
    int rc;
    pf_store_prefs_defaults(&prefs);
    if (g_fail_config) pf_config_debug_fail(1);
    rc = pf_store_prefs_set(&prefs);
    pf_config_debug_fail(0);
    if (rc != 0) return -1;
    g_config_saved = 1;
    if (pf_config_write("orientation.txt", orient, strlen(orient), 0) != 0) return -1;
    if (erase) {
        if (pf_config_write("sources.txt", "", 0, 0) != 0) return -1;
    }
    return 0;
}

static int join_rel(char *out, size_t n, const char *rel, const char *name) {
    int w = snprintf(out, n, "%s/%s", rel, name);
    if (w < 0 || (size_t)w >= n) return -1;
    return 0;
}

/* pred NULL deletes every child. Otherwise pred returns 1 to delete that name.
   The directory itself stays. Secrets are unlinked, not overwritten. */
static int wipe_rel(const char *rel, int (*drop)(const char *name)) {
    char full[768];
    DIR *d;
    struct dirent *de;
    int n;
    n = snprintf(full, sizeof full, "%s/%s", pf_config_dir(), rel);
    if (n < 0 || (size_t)n >= sizeof full) return -1;
    d = opendir(full);
    if (!d) return errno == ENOENT ? 0 : -1;
    while ((de = readdir(d)) != NULL) {
        char child[768];
        char path[768];
        struct stat st;
        if (is_dot(de->d_name)) continue;
        if (drop && !drop(de->d_name)) continue;
        if (join_rel(child, sizeof child, rel, de->d_name) != 0) {
            closedir(d);
            return -1;
        }
        n = snprintf(path, sizeof path, "%s/%s", pf_config_dir(), child);
        if (n < 0 || (size_t)n >= sizeof path) {
            closedir(d);
            return -1;
        }
        if (lstat(path, &st) != 0) {
            if (errno == ENOENT) continue;
            closedir(d);
            return -1;
        }
        if (S_ISDIR(st.st_mode)) {
            if (wipe_rel(child, NULL) != 0) {
                closedir(d);
                return -1;
            }
            if (rmdir(path) != 0 && errno != ENOENT) {
                closedir(d);
                return -1;
            }
        } else if (unlink(path) != 0 && errno != ENOENT) {
            closedir(d);
            return -1;
        }
    }
    closedir(d);
    return 0;
}

static int drop_wifi_secret(const char *name) {
    if (!name) return 0;
    if (strcmp(name, "wifi.conf") == 0 || strcmp(name, "wifi") == 0) return 1;
    if (strncmp(name, "wifi-", 5) == 0) return 1;
    return 0;
}

static int unlink_files(int erase) {
    if (pf_config_remove("wifi.txt") != 0) return -1;
    if (erase) {
        if (wipe_rel("secrets", NULL) != 0) return -1;
        if (wipe_rel("cache", NULL) != 0) return -1;
        if (pf_config_remove("synology.state") != 0) return -1;
        return 0;
    }
    return wipe_rel("secrets", drop_wifi_secret);
}

static int path_allowed(const char *path) {
    size_t n;
    if (!path || path[0] != '/') return 0;
    if (strcmp(path, "/") == 0 || strcmp(path, "/dev") == 0) return 0;
    if (strncmp(path, "/dev/", 5) == 0) return 0;
    if (strstr(path, "/../") != NULL) return 0;
    n = strlen(path);
    if (n >= 3 && strcmp(path + n - 3, "/..") == 0) return 0;
    if (strcmp(path, pf_config_dir()) == 0) return 0;
    return 1;
}

/* 1 when a stop left entries behind. 0 when the directory's children are gone. */
static int rm_children(const char *dir, int stop_mid) {
    DIR *d;
    struct dirent *de;
    d = opendir(dir);
    if (!d) return errno == ENOENT ? 0 : -1;
    while ((de = readdir(d)) != NULL) {
        char path[768];
        struct stat st;
        int n;
        int st_rm;
        if (is_dot(de->d_name)) continue;
        n = snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (n < 0 || (size_t)n >= sizeof path) {
            closedir(d);
            return -1;
        }
        if (lstat(path, &st) != 0) {
            if (errno == ENOENT) continue;
            closedir(d);
            return -1;
        }
        if (S_ISDIR(st.st_mode)) {
            st_rm = rm_children(path, 0);
            if (st_rm != 0) {
                closedir(d);
                return -1;
            }
            if (rmdir(path) != 0 && errno != ENOENT) {
                closedir(d);
                return -1;
            }
        } else if (unlink(path) != 0 && errno != ENOENT) {
            closedir(d);
            return -1;
        }
        if (stop_mid) {
            closedir(d);
            d = opendir(dir);
            if (!d) return 0;
            while ((de = readdir(d)) != NULL) {
                if (is_dot(de->d_name)) continue;
                closedir(d);
                return 1;
            }
            closedir(d);
            return 0;
        }
    }
    closedir(d);
    return 0;
}

static int photo_path(char *out, size_t n) {
    if (g_photo[0]) {
        snprintf(out, n, "%s", g_photo);
        return 0;
    }
    return pf_config_resolve_photo_dir(NULL, out, n);
}

static int delete_photos(int stop_mid) {
    char path[512];
    struct stat st;
    int rc;
    if (photo_path(path, sizeof path) != 0) return -1;
    if (!path_allowed(path)) {
        fprintf(stderr, "pf1007: photo cache not erased\n");
        return -1;
    }
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) {
        fprintf(stderr, "pf1007: photo cache not erased\n");
        return -1;
    }
    rc = rm_children(path, stop_mid);
    if (rc < 0) return -1;
    return rc;
}

static int run_from(int erase, const char *phase, int honor_stop) {
    int stop = honor_stop ? g_stop : PF_RESET_STOP_NONE;
    int photos;
    if (!phase) return -1;
    if (strcmp(phase, "start") == 0) {
        if (write_marker(erase, "config") != 0) return -1;
        if (stop == PF_RESET_STOP_AFTER_MARKER) return 1;
        phase = "config";
    }
    if (strcmp(phase, "config") == 0) {
        if (write_config(erase) != 0) return -1;
        if (stop == PF_RESET_STOP_AFTER_CONFIG) return 1;
        if (write_marker(erase, "files") != 0) return -1;
        phase = "files";
    }
    if (strcmp(phase, "files") == 0) {
        if (unlink_files(erase) != 0) return -1;
        if (stop == PF_RESET_STOP_AFTER_UNLINK) return 1;
        if (erase) {
            if (write_marker(erase, "cache") != 0) return -1;
            phase = "cache";
        }
    }
    if (erase && strcmp(phase, "cache") == 0) {
        photos = delete_photos(stop == PF_RESET_STOP_MID_CACHE);
        if (photos < 0) return -1;
        if (photos > 0) return 1;
    } else if (strcmp(phase, "cache") != 0 && strcmp(phase, "files") != 0 &&
               strcmp(phase, "config") != 0) {
        return -1;
    }
    sync();
    if (stop == PF_RESET_STOP_AFTER_SYNC) return 1;
    if (pf_config_remove("ui/reset.pending") != 0) return -1;
    sync();
    return 0;
}

int pf_reset_run(int erase_sources) {
    g_config_saved = 0;
    return run_from(erase_sources ? 1 : 0, "start", 1);
}

int pf_reset_resume(void) {
    int erase = 0;
    char phase[32];
    int rc;
    if (read_marker(&erase, phase, sizeof phase) != 0) {
        char buf[8];
        if (pf_config_read("ui/reset.pending", buf, sizeof buf, NULL) != 0) return 0;
        fprintf(stderr, "pf1007: reset resume failed\n");
        return -1;
    }
    if (strcmp(phase, "files") == 0 || strcmp(phase, "cache") == 0) g_config_saved = 1;
    rc = run_from(erase, phase, 0);
    if (rc != 0) {
        fprintf(stderr, "pf1007: reset resume failed\n");
        return -1;
    }
    fprintf(stderr, "pf1007: reset resume\n");
    return 0;
}

int pf_reset_other_slot(char *slot, size_t n) {
    char buf[256];
    char *line;
    char *save = NULL;
    int valid = 0;
    char got[8];
    if (!slot || n < 2) return 0;
    slot[0] = 0;
    got[0] = 0;
    if (pf_config_read("ui/other_slot", buf, sizeof buf, NULL) != 0) return 0;
    line = strtok_r(buf, "\n", &save);
    while (line) {
        if (strcmp(line, "valid=1") == 0) valid = 1;
        else if (strcmp(line, "valid=0") == 0) valid = 0;
        else if (strncmp(line, "slot=", 5) == 0) snprintf(got, sizeof got, "%s", line + 5);
        line = strtok_r(NULL, "\n", &save);
    }
    if (!valid || (strcmp(got, "a") != 0 && strcmp(got, "b") != 0)) return 0;
    snprintf(slot, n, "%s", got);
    return 1;
}
