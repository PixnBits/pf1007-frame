#define _DEFAULT_SOURCE
#include "status.h"

#include "src/sources/synology.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

enum { PF_STATUS_STALE_S = 6 * 3600, PF_STATUS_BAD_S = 30 * 60 };

static void zero_file(pf_sync_file_t *out) {
    memset(out, 0, sizeof *out);
    out->in_progress = -1;
    out->total = -1;
    out->kind = PF_STATUS_MISSING;
}

static int key_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

static int state_char(unsigned char c) {
    return key_char(c);
}

static int parse_i(const char *s, long long *out) {
    char *end = NULL;
    long long v;
    if (!s || !s[0] || !out) return -1;
    if (s[0] == '-' && !isdigit((unsigned char)s[1])) return -1;
    if (s[0] != '-' && !isdigit((unsigned char)s[0])) return -1;
    errno = 0;
    v = strtoll(s, &end, 10);
    if (!end || end == s || *end || errno) return -1;
    *out = v;
    return 0;
}

/* 0 when v fits in time_t. Negatives are rejected unless allow_neg. */
static int time_ok(long long v, int allow_neg, time_t *out) {
    if (!out) return -1;
    if (!allow_neg && v < 0) return -1;
    if ((long long)(time_t)v != v) return -1;
    *out = (time_t)v;
    return 0;
}

static int known_failure(const char *st) {
    static const char *names[] = {
        "wrong_password", "auth_failed", "tls_failed", "unreachable", "fail",
        "not_supported", "relay_down", "no_resolver", "clock_closed",
        "bad_config", "gofile", NULL
    };
    int i;
    for (i = 0; names[i]; i++) {
        if (strcmp(st, names[i]) == 0) return 1;
    }
    return 0;
}

int pf_sync_file_parse(const char *text, size_t n, time_t now, pf_sync_file_t *out) {
    int have_state = 0, have_back = 0, have_fail = 0, have_skip = 0;
    int have_since = 0, have_photo = 0;
    int saw_last = 0, saw_prog = 0, saw_total = 0;
    long long prog_raw = -1;
    size_t i = 0;
    if (!out) return -1;
    zero_file(out);
    if (!text) {
        out->kind = PF_STATUS_MISSING;
        return 0;
    }
    if (n > 8192) {
        out->kind = PF_STATUS_CORRUPT;
        return 0;
    }
    for (i = 0; i < n; i++) {
        if (text[i] == 0) {
            out->kind = PF_STATUS_CORRUPT;
            return 0;
        }
    }
    i = 0;
    while (i < n) {
        size_t line = i, eq = 0, end, klen, vlen;
        const char *key;
        const char *val;
        int has_nl = 0;
        while (i < n && text[i] != '\n') i++;
        end = i;
        if (i < n && text[i] == '\n') {
            has_nl = 1;
            i++;
        }
        if (end == line) continue;
        if (end - line > 180 || !has_nl) {
            out->kind = PF_STATUS_CORRUPT;
            return 0;
        }
        eq = line;
        while (eq < end && text[eq] != '=') eq++;
        if (eq == end || eq == line) {
            out->kind = PF_STATUS_CORRUPT;
            return 0;
        }
        key = text + line;
        klen = eq - line;
        val = text + eq + 1;
        vlen = end - (eq + 1);
        if (klen > 32) {
            out->kind = PF_STATUS_CORRUPT;
            return 0;
        }
        {
            size_t c;
            for (c = 0; c < klen; c++) {
                if (!key_char((unsigned char)key[c])) {
                    out->kind = PF_STATUS_CORRUPT;
                    return 0;
                }
            }
        }
        if (klen == 5 && memcmp(key, "state", 5) == 0) {
            size_t c;
            if (vlen < 1 || vlen >= sizeof out->state) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            for (c = 0; c < vlen; c++) {
                if (!state_char((unsigned char)val[c])) {
                    out->kind = PF_STATUS_CORRUPT;
                    return 0;
                }
            }
            memcpy(out->state, val, vlen);
            out->state[vlen] = 0;
            have_state = 1;
        } else if (klen == 13 && memcmp(key, "backoff_until", 13) == 0) {
            long long v = 0;
            char tmp[48];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || time_ok(v, 1, &out->backoff_until) != 0) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            have_back = 1;
        } else if (klen == 10 && memcmp(key, "fail_count", 10) == 0) {
            long long v = 0;
            char tmp[32];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || v < 0 || v > 1000000) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->fail_count = (int)v;
            have_fail = 1;
        } else if (klen == 6 && memcmp(key, "skip_n", 6) == 0) {
            long long v = 0;
            char tmp[32];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || v < 0 || v > 1000000) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->skip_n = (int)v;
            have_skip = 1;
        } else if (klen == 10 && memcmp(key, "skip_since", 10) == 0) {
            long long v = 0;
            char tmp[48];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || time_ok(v, 1, &out->skip_since) != 0) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            have_since = 1;
        } else if (klen == 13 && memcmp(key, "photo_problem", 13) == 0) {
            long long v = 0;
            char tmp[16];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || (v != 0 && v != 1)) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->photo_problem = (int)v;
            have_photo = 1;
        } else if (klen == 7 && memcmp(key, "last_ok", 7) == 0) {
            long long v = 0;
            char tmp[48];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || time_ok(v, 0, &out->last_ok) != 0) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            saw_last = 1;
        } else if (klen == 11 && memcmp(key, "in_progress", 11) == 0) {
            long long v = 0;
            char tmp[32];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            prog_raw = v;
            saw_prog = 1;
        } else if (klen == 5 && memcmp(key, "total", 5) == 0) {
            long long v = 0;
            char tmp[32];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || v < -1 || v > 1000000) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->total = (int)v;
            saw_total = 1;
        } else if (klen == 7 && memcmp(key, "syncing", 7) == 0) {
            long long v = 0;
            char tmp[16];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || (v != 0 && v != 1)) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->syncing = (int)v;
        } else if (klen == 9 && memcmp(key, "bad_since", 9) == 0) {
            long long v = 0;
            char tmp[48];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || time_ok(v, 0, &out->bad_since) != 0) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
        } else if (klen == 10 && memcmp(key, "sync_fails", 10) == 0) {
            long long v = 0;
            char tmp[32];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || v < 0 || v > 1000000) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->sync_fails = (int)v;
        } else if (klen == 11 && memcmp(key, "unsupported", 11) == 0) {
            long long v = 0;
            char tmp[32];
            if (vlen >= sizeof tmp) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            memcpy(tmp, val, vlen);
            tmp[vlen] = 0;
            if (parse_i(tmp, &v) != 0 || v < 0 || v > 1000000) {
                out->kind = PF_STATUS_CORRUPT;
                return 0;
            }
            out->unsupported = (int)v;
        }
        (void)saw_last;
        (void)saw_total;
    }
    if (saw_prog) {
        /* A supplied count is only bounded once total is known. Absent stays -1. */
        if (out->total >= 0) {
            if (prog_raw < 0) prog_raw = 0;
            if (prog_raw > out->total) prog_raw = out->total;
        } else if (prog_raw < -1 || prog_raw > 1000000) {
            out->kind = PF_STATUS_CORRUPT;
            return 0;
        }
        out->in_progress = (int)prog_raw;
    }
    if (!have_state || !have_back || !have_fail || !have_skip || !have_since || !have_photo) {
        out->kind = PF_STATUS_PARTIAL;
        return 0;
    }
    out->kind = PF_STATUS_OK;
    if (out->last_ok > 0 && now > 0 && now >= out->last_ok &&
        now - out->last_ok >= PF_STATUS_STALE_S)
        out->kind = PF_STATUS_STALE;
    return 0;
}

int pf_sync_file_load(const char *path, time_t now, pf_sync_file_t *out) {
    FILE *f;
    char buf[4096];
    size_t n = 0;
    struct stat st;
    int fd;
    if (!out) return -1;
    zero_file(out);
    if (!path || !path[0]) {
        out->kind = PF_STATUS_MISSING;
        return 0;
    }
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
        out->kind = PF_STATUS_MISSING;
        return 0;
    }
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        out->kind = PF_STATUS_MISSING;
        return 0;
    }
    f = fdopen(fd, "rb");
    if (!f) {
        close(fd);
        out->kind = PF_STATUS_MISSING;
        return 0;
    }
    n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n == sizeof buf) {
        out->kind = PF_STATUS_CORRUPT;
        return 0;
    }
    if (pf_sync_file_parse(buf, n, now, out) != 0) return -1;
    if (out->kind == PF_STATUS_OK && out->last_ok == 0 && st.st_mtime > 0 && now > st.st_mtime &&
        now - st.st_mtime >= PF_STATUS_STALE_S)
        out->kind = PF_STATUS_STALE;
    return 0;
}

int pf_status_chip_problem(const pf_sync_file_t *f, int recent_fails, time_t now) {
    if (!f) return 0;
    if (f->kind == PF_STATUS_MISSING || f->kind == PF_STATUS_CORRUPT) return 0;
    if (strcmp(f->state, "storage_full") == 0) return 0;
    if (f->photo_problem) return 1;
    if (recent_fails >= 3) return 1;
    if (!known_failure(f->state)) return 0;
    if (f->fail_count >= 2 || f->sync_fails >= 2) return 1;
    if (f->bad_since > 0 && now >= f->bad_since &&
        now - f->bad_since >= PF_STATUS_BAD_S)
        return 1;
    return 0;
}

static int ends(const char *s, const char *suf) {
    size_t n, m;
    if (!s || !suf) return 0;
    n = strlen(s);
    m = strlen(suf);
    return n >= m && strcmp(s + n - m, suf) == 0;
}

static int stem_copy(const char *name, const char *suf, char *out, size_t n) {
    size_t len = strlen(name);
    size_t cut = strlen(suf);
    if (len < cut || len - cut >= n) return -1;
    memcpy(out, name, len - cut);
    out[len - cut] = 0;
    return 0;
}

static int access_ok(const char *land, const char *port) {
    if (access(land, R_OK) != 0) return -1;
    if (access(port, R_OK) != 0) return -1;
    return 0;
}

int pf_lib_counts(const char *photo_dir, pf_lib_counts_t *out) {
    DIR *d;
    struct dirent *de;
    char (*stems)[80];
    unsigned char *flag; /* 1 ready, 2 failed json, 4 index */
    int *fails;
    int nstem = 0, cap = 4096, i;
    FILE *idx;
    char path[700];
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (!photo_dir || !photo_dir[0]) return 0;
    stems = calloc((size_t)cap, 80);
    flag = calloc((size_t)cap, 1);
    fails = calloc((size_t)cap, sizeof *fails);
    if (!stems || !flag || !fails) {
        free(stems);
        free(flag);
        free(fails);
        return -1;
    }
    d = opendir(photo_dir);
    if (!d) {
        free(stems);
        free(flag);
        free(fails);
        return 0;
    }
    while ((de = readdir(d)) != NULL) {
        char stem[80];
        int slot = -1;
        if (de->d_name[0] == '.') continue;
        if (ends(de->d_name, ".heic") || ends(de->d_name, ".HEIC") ||
            ends(de->d_name, ".heif") || ends(de->d_name, ".HEIF")) {
            out->unsupported++;
            continue;
        }
        if (!ends(de->d_name, ".json")) continue;
        if (stem_copy(de->d_name, ".json", stem, sizeof stem) != 0) continue;
        for (i = 0; i < nstem; i++) {
            if (strcmp(stems[i], stem) == 0) slot = i;
        }
        if (slot < 0) {
            if (nstem >= cap) continue;
            slot = nstem++;
            snprintf(stems[slot], 80, "%s", stem);
        }
        {
            char js[512], land[512], port[512], buf[2048];
            FILE *f;
            size_t n;
            snprintf(js, sizeof js, "%s/%s.json", photo_dir, stem);
            snprintf(land, sizeof land, "%s/%s.land.jpg", photo_dir, stem);
            snprintf(port, sizeof port, "%s/%s.port.jpg", photo_dir, stem);
            f = fopen(js, "rb");
            if (!f) continue;
            n = fread(buf, 1, sizeof buf - 1, f);
            fclose(f);
            buf[n] = 0;
            if (strstr(buf, "\"error\"") || access_ok(land, port) != 0) flag[slot] |= 2;
            else flag[slot] |= 1;
        }
    }
    closedir(d);
    snprintf(path, sizeof path, "%s/synology.index", photo_dir);
    idx = fopen(path, "rb");
    if (idx) {
        char line[512];
        while (fgets(line, sizeof line, idx)) {
            char *t1, *t2, *t3, *stem, *failp;
            int slot = -1, nf = 0;
            if (!strchr(line, '\t')) continue;
            t1 = strchr(line, '\t');
            if (!t1) continue;
            t2 = strchr(t1 + 1, '\t');
            if (!t2) continue;
            stem = t2 + 1;
            t3 = strchr(stem, '\t');
            if (t3) {
                *t3 = 0;
                failp = t3 + 1;
                nf = atoi(failp);
            } else {
                char *nl = strchr(stem, '\n');
                if (nl) *nl = 0;
            }
            if (!stem[0] || strlen(stem) >= 80) continue;
            for (i = 0; i < nstem; i++) {
                if (strcmp(stems[i], stem) == 0) slot = i;
            }
            if (slot < 0) {
                if (nstem >= cap) continue;
                slot = nstem++;
                snprintf(stems[slot], 80, "%s", stem);
            }
            flag[slot] |= 4;
            fails[slot] = nf;
        }
        fclose(idx);
    }
    for (i = 0; i < nstem; i++) {
        int ready = (flag[i] & 1) != 0;
        int badj = (flag[i] & 2) != 0;
        int inf = (flag[i] & 4) != 0;
        if (ready) out->ready++;
        if (badj || (inf && fails[i] >= 3)) out->failed++;
        else if (inf && !ready && fails[i] < 3) out->pending++;
    }
    free(stems);
    free(flag);
    free(fails);
    return 0;
}

#if !defined(PF_TARGET_FRAME)
static int g_space_hook;
static uint64_t g_space_avail, g_space_total, g_space_used;
#endif

void pf_space_test_hook(int on, uint64_t avail, uint64_t total, uint64_t used) {
#if defined(PF_TARGET_FRAME)
    (void)on;
    (void)avail;
    (void)total;
    (void)used;
#else
    g_space_hook = on ? 1 : 0;
    g_space_avail = avail;
    g_space_total = total;
    g_space_used = used;
#endif
}

static int space_full(uint64_t avail, uint64_t used) {
    uint64_t need = (uint64_t)PF_STORAGE_RESERVE_BYTES + (uint64_t)PF_STORAGE_ITEM_BUDGET;
    if (avail < need) return 1;
    if (used > (uint64_t)PF_STORAGE_QUOTA_BYTES) return 1;
    if ((uint64_t)PF_STORAGE_QUOTA_BYTES - used < (uint64_t)PF_STORAGE_ITEM_BUDGET) return 1;
    return 0;
}

static uint64_t dir_used(const char *dir) {
    DIR *d;
    struct dirent *de;
    uint64_t sum = 0;
    d = opendir(dir);
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[700];
        struct stat st;
        if (de->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (lstat(path, &st) != 0) continue;
        if (S_ISREG(st.st_mode)) sum += (uint64_t)st.st_size;
    }
    closedir(d);
    return sum;
}

int pf_space_read(const char *photo_dir, pf_space_t *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
#if !defined(PF_TARGET_FRAME)
    if (g_space_hook) {
        out->avail = g_space_avail;
        out->total = g_space_total;
        out->used = g_space_used;
        out->full = space_full(out->avail, out->used);
        return 0;
    }
#endif
    if (!photo_dir || !photo_dir[0]) return -1;
    {
        struct statvfs sv;
        if (statvfs(photo_dir, &sv) != 0 || sv.f_frsize <= 0) return -1;
        out->avail = (uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize;
        out->total = (uint64_t)sv.f_blocks * (uint64_t)sv.f_frsize;
    }
    out->used = dir_used(photo_dir);
    out->full = space_full(out->avail, out->used);
    return 0;
}

static void commas(int n, char *out, size_t cap) {
    char tmp[16];
    int i, len, j = 0;
    if (n < 0) n = 0;
    snprintf(tmp, sizeof tmp, "%d", n);
    len = (int)strlen(tmp);
    for (i = 0; i < len && (size_t)j + 2 < cap; i++) {
        if (i > 0 && (len - i) % 3 == 0) out[j++] = ',';
        out[j++] = tmp[i];
    }
    if ((size_t)j < cap) out[j] = 0;
    else if (cap) out[cap - 1] = 0;
}

void pf_status_syncing_line(int done, int total, char *out, size_t n) {
    char a[24], b[24];
    if (!out || n == 0) return;
    if (done < 0 || total <= 0) {
        snprintf(out, n, "Copying photos");
        return;
    }
    commas(done, a, sizeof a);
    commas(total, b, sizeof b);
    snprintf(out, n, "Copying photos \xc2\xb7 %s of %s", a, b);
}

static void hm(const struct tm *tm, char *buf, size_t n) {
    int h = tm->tm_hour;
    const char *ap = h >= 12 ? "PM" : "AM";
    h %= 12;
    if (h == 0) h = 12;
    snprintf(buf, n, "%d:%02d %s", h, tm->tm_min, ap);
}

void pf_status_ready_line(int photos, time_t last_ok, time_t now, int skipped,
                          char *out, size_t n) {
    char when[32];
    char count[24];
    struct tm lt, nt;
    static const char *mon[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (!out || n == 0) return;
    out[0] = 0;
    if (photos < 0) photos = 0;
    if (last_ok <= 0) {
        commas(photos, count, sizeof count);
        snprintf(out, n, "Synology NAS \xc2\xb7 %s photo%s", count, photos == 1 ? "" : "s");
        return;
    }
    if (!localtime_r(&last_ok, &lt)) {
        commas(photos, count, sizeof count);
        snprintf(out, n, "Synology NAS \xc2\xb7 %s photo%s", count, photos == 1 ? "" : "s");
        return;
    }
    if (now <= 0) now = last_ok;
    if (!localtime_r(&now, &nt)) memset(&nt, 0, sizeof nt);
    if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday) hm(&lt, when, sizeof when);
    else if (lt.tm_year == nt.tm_year && lt.tm_yday == nt.tm_yday - 1)
        snprintf(when, sizeof when, "yesterday");
    else if (lt.tm_mon >= 0 && lt.tm_mon < 12)
        snprintf(when, sizeof when, "%s %d", mon[lt.tm_mon], lt.tm_mday);
    else
        snprintf(when, sizeof when, "yesterday");
    if (skipped > 0)
        snprintf(out, n, "Synced %s \xc2\xb7 %d photo%s skipped", when, skipped,
                 skipped == 1 ? "" : "s");
    else {
        commas(photos, count, sizeof count);
        snprintf(out, n, "Synced %s \xc2\xb7 %s photo%s", when, count, photos == 1 ? "" : "s");
    }
}

void pf_status_full_photos_line(int on_frame, int total, char *out, size_t n) {
    char a[24], b[24];
    if (!out || n == 0) return;
    if (on_frame < 0 || total <= 0) {
        out[0] = 0;
        return;
    }
    commas(on_frame, a, sizeof a);
    commas(total, b, sizeof b);
    snprintf(out, n, "%s of %s on this frame", a, b);
}

void pf_status_full_status(char *out, size_t n) {
    if (!out || n == 0) return;
    snprintf(out, n, "Problem: the frame is full");
}

void pf_status_progress_count(int done, int total, char *out, size_t n) {
    char a[24], b[24];
    if (!out || n == 0) return;
    if (done < 0 || total <= 0) {
        out[0] = 0;
        return;
    }
    commas(done, a, sizeof a);
    commas(total, b, sizeof b);
    snprintf(out, n, "%s of %s", a, b);
}

int pf_status_progress_permille(int done, int total) {
    if (done < 0 || total <= 0) return -1;
    if (done >= total) return 1000;
    return (int)(((long long)done * 1000) / total);
}
