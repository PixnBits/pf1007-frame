#define _GNU_SOURCE
/* Status file, storage threshold, 20s chip, and prescaler job. */
#include "catalog.h"
#include "config.h"
#include "prescale.h"
#include "prescale_run.h"
#include "slide.h"
#include "status.h"
#include "src/net/clock.h"
#include "src/sources/synology.h"

#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include "tmp_sweep.h"

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static const char *k_six =
    "state=ok\n"
    "backoff_until=0\n"
    "fail_count=0\n"
    "skip_n=0\n"
    "skip_since=0\n"
    "photo_problem=0\n";

static int rm_cb(const char *path, const struct stat *st, int type, struct FTW *ft) {
    (void)st;
    (void)ft;
    if (type == FTW_DP || type == FTW_D) rmdir(path);
    else unlink(path);
    return 0;
}

static void rm_tree(const char *path) {
    if (path && path[0]) nftw(path, rm_cb, 16, FTW_DEPTH | FTW_PHYS);
}

static int write_all(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    size_t n;
    if (!f) return -1;
    n = strlen(text);
    if (fwrite(text, 1, n, f) != n) {
        fclose(f);
        return -1;
    }
    if (fclose(f) != 0) return -1;
    return 0;
}

static int read_all(const char *path, char *buf, size_t n) {
    FILE *f = fopen(path, "rb");
    size_t got;
    if (!f || n == 0) return -1;
    got = fread(buf, 1, n - 1, f);
    fclose(f);
    buf[got] = 0;
    return (int)got;
}

static time_t at_date(int year, int mon, int day, int hour, int min) {
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

static pf_slide_t *two_photos(void) {
    pf_slide_t *s = pf_slide_new(2);
    if (!s) return NULL;
    pf_slide_set_instant(s, 1);
    pf_slide_set_captions(s, 0);
    return s;
}

static void test_status_parse_missing(void) {
    pf_sync_file_t f;
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-stmiss-XXXXXX") != 0) dir[0] = 0;
    char path[256];
    CHECK(pf_sync_file_parse(NULL, 0, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_MISSING);
    CHECK(pf_sync_file_load(NULL, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_MISSING);
    CHECK(pf_sync_file_load("", 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_MISSING);
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(path, sizeof path, "%s/absent.state", dir);
    CHECK(pf_sync_file_load(path, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_MISSING);
    CHECK(pf_sync_file_load(dir, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_MISSING);
    rm_tree(dir);
}

static void test_status_parse_partial(void) {
    pf_sync_file_t f;
    const char *only = "state=storage_full\n";
    const char *five =
        "state=ok\nbackoff_until=1\nfail_count=0\nskip_n=2\nskip_since=3\n";
    CHECK(pf_sync_file_parse("", 0, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_PARTIAL);
    CHECK(pf_sync_file_parse(only, strlen(only), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_PARTIAL);
    CHECK(strcmp(f.state, "storage_full") == 0);
    CHECK(pf_status_chip_problem(&f, 9, 1000) == 0);
    CHECK(pf_sync_file_parse(five, strlen(five), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_PARTIAL);
    CHECK(f.skip_n == 2);
    CHECK(f.in_progress == -1);
    CHECK(f.total == -1);
}

static void test_status_parse_corrupt(void) {
    pf_sync_file_t f;
    char big[8];
    char nul[8];
    const char *bare = "state=ok";
    const char *junk = "not a pair\n";
    const char *bad_i =
        "state=ok\nbackoff_until=0\nfail_count=no\nskip_n=0\nskip_since=0\nphoto_problem=0\n";
    const char *bad_photo =
        "state=ok\nbackoff_until=0\nfail_count=0\nskip_n=0\nskip_since=0\nphoto_problem=2\n";
    const char *bad_key =
        "state=ok\nBackoff=0\nfail_count=0\nskip_n=0\nskip_since=0\nphoto_problem=0\n";
    char long_line[200];
    memset(long_line, 'a', sizeof long_line);
    memcpy(long_line, "state=", 6);
    long_line[190] = '\n';
    long_line[191] = 0;
    CHECK(pf_sync_file_parse(bare, strlen(bare), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    CHECK(pf_sync_file_parse(junk, strlen(junk), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    CHECK(pf_sync_file_parse(bad_i, strlen(bad_i), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    CHECK(pf_sync_file_parse(bad_photo, strlen(bad_photo), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    CHECK(pf_sync_file_parse(bad_key, strlen(bad_key), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    CHECK(pf_sync_file_parse(long_line, 191, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    memcpy(nul, "ok\0x\n", 6);
    CHECK(pf_sync_file_parse(nul, 6, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    memset(big, 'x', sizeof big);
    CHECK(pf_sync_file_parse(big, 8193, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    CHECK(pf_status_chip_problem(&f, 9, 1000) == 0);
}

static void test_status_parse_ok_optional(void) {
    pf_sync_file_t f;
    char text[512];
    const char *extra =
        "note=kept\n"
        "state=widget\n"
        "photo_problem=0\n"
        "skip_since=4\n"
        "skip_n=1\n"
        "fail_count=0\n"
        "backoff_until=9\n";
    snprintf(text, sizeof text,
             "%s"
             "last_ok=100\nin_progress=340\ntotal=1284\n"
             "syncing=1\nbad_since=50\nsync_fails=2\nunsupported=4\n"
             "future_key=1\n",
             k_six);
    CHECK(pf_sync_file_parse(k_six, strlen(k_six), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.last_ok == 0);
    CHECK(f.in_progress == -1);
    CHECK(f.total == -1);
    CHECK(f.syncing == 0);
    CHECK(f.unsupported == 0);
    CHECK(pf_sync_file_parse(text, strlen(text), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.last_ok == 100);
    CHECK(f.in_progress == 340);
    CHECK(f.total == 1284);
    CHECK(f.syncing == 1);
    CHECK(f.bad_since == 50);
    CHECK(f.sync_fails == 2);
    CHECK(f.unsupported == 4);
    CHECK(strcmp(f.state, "ok") == 0);
    CHECK(pf_sync_file_parse(extra, strlen(extra), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(strcmp(f.state, "widget") == 0);
    CHECK(f.skip_n == 1);
    CHECK(f.backoff_until == 9);
}

static void test_status_parse_stale(void) {
    pf_sync_file_t f;
    char text[256];
    time_t now = 1700000000;
    snprintf(text, sizeof text, "%slast_ok=%lld\n", k_six, (long long)(now - 21600));
    CHECK(pf_sync_file_parse(text, strlen(text), now, &f) == 0);
    CHECK(f.kind == PF_STATUS_STALE);
    CHECK(f.last_ok == now - 21600);
    snprintf(text, sizeof text, "%slast_ok=%lld\n", k_six, (long long)(now - 21599));
    CHECK(pf_sync_file_parse(text, strlen(text), now, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
}

static void test_status_load_mtime_stale(void) {
    pf_sync_file_t f;
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-stale-XXXXXX") != 0) dir[0] = 0;
    char path[256];
    time_t now = 1700000000;
    struct timespec ts[2];
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(path, sizeof path, "%s/synology.state", dir);
    CHECK(write_all(path, k_six) == 0);
    ts[0].tv_sec = now - 21600;
    ts[0].tv_nsec = 0;
    ts[1] = ts[0];
    CHECK(utimensat(AT_FDCWD, path, ts, 0) == 0);
    CHECK(pf_sync_file_load(path, now, &f) == 0);
    CHECK(f.kind == PF_STATUS_STALE);
    CHECK(f.last_ok == 0);
    CHECK(strcmp(f.state, "ok") == 0);
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    ts[1].tv_sec = now - 10;
    CHECK(utimensat(AT_FDCWD, path, ts, 0) == 0);
    CHECK(pf_sync_file_load(path, now, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    rm_tree(dir);
}

static void test_status_load_symlink(void) {
    pf_sync_file_t f;
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-stlink-XXXXXX") != 0) dir[0] = 0;
    char real[256], path[256];
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(real, sizeof real, "%s/real.state", dir);
    snprintf(path, sizeof path, "%s/synology.state", dir);
    CHECK(write_all(real, k_six) == 0);
    CHECK(symlink("real.state", path) == 0);
    CHECK(pf_sync_file_load(path, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_MISSING);
    CHECK(pf_sync_file_load(real, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(strcmp(f.state, "ok") == 0);
    rm_tree(dir);
}

static void test_status_clamp_progress(void) {
    pf_sync_file_t f;
    char text[512];
    snprintf(text, sizeof text, "%sin_progress=20\ntotal=5\n", k_six);
    CHECK(pf_sync_file_parse(text, strlen(text), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.total == 5);
    CHECK(f.in_progress == 5);
    snprintf(text, sizeof text, "%stotal=5\nin_progress=-4\n", k_six);
    CHECK(pf_sync_file_parse(text, strlen(text), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.total == 5);
    CHECK(f.in_progress == 0);
    snprintf(text, sizeof text, "%sin_progress=-1\ntotal=5\n", k_six);
    CHECK(pf_sync_file_parse(text, strlen(text), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.in_progress == 0);
    snprintf(text, sizeof text, "%sin_progress=-1\n", k_six);
    CHECK(pf_sync_file_parse(text, strlen(text), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.in_progress == -1);
    CHECK(f.total == -1);
}

static void test_synology_state_mode(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-stmode-XXXXXX") != 0) dir[0] = 0;
    char photo[320], path[320], saved[512];
    struct stat st;
    pf_sync_file_t f;
    const char *prev;
    int i, saw = 0;
    prev = pf_config_dir();
    snprintf(saved, sizeof saved, "%s", prev ? prev : "");
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(photo, sizeof photo, "%s/photos", dir);
    snprintf(path, sizeof path, "%s/synology.state", dir);
    CHECK(mkdir(photo, 0700) == 0);
    pf_synology_service_start(dir, photo);
    for (i = 0; i < 40 && !saw; i++) {
        if (access(path, F_OK) == 0) saw = 1;
        else poll(NULL, 0, 50);
    }
    pf_synology_service_stop();
    CHECK(saw);
    CHECK(stat(path, &st) == 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK((st.st_mode & 0777) == 0600);
    CHECK(pf_sync_file_load(path, 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(strcmp(f.state, "need_config") == 0);
    if (saved[0]) pf_config_set_dir(saved);
    rm_tree(dir);
}

static void test_status_space_threshold(void) {
    pf_space_t sp;
    const uint64_t reserve = (uint64_t)PF_STORAGE_RESERVE_BYTES;
    const uint64_t budget = (uint64_t)PF_STORAGE_ITEM_BUDGET;
    const uint64_t quota = (uint64_t)PF_STORAGE_QUOTA_BYTES;
    const uint64_t need = reserve + budget;
    pf_space_test_hook(1, need, quota, 0);
    CHECK(pf_space_read(NULL, &sp) == 0);
    CHECK(sp.full == 0);
    CHECK(sp.avail == need);
    pf_space_test_hook(1, need - 1, quota, 0);
    CHECK(pf_space_read(".", &sp) == 0);
    CHECK(sp.full == 1);
    pf_space_test_hook(1, quota, quota, quota - budget);
    CHECK(pf_space_read(".", &sp) == 0);
    CHECK(sp.full == 0);
    pf_space_test_hook(1, quota, quota, quota - budget + 1);
    CHECK(pf_space_read(".", &sp) == 0);
    CHECK(sp.full == 1);
    pf_space_test_hook(1, quota, quota, quota + 1);
    CHECK(pf_space_read(".", &sp) == 0);
    CHECK(sp.full == 1);
    pf_space_test_hook(0, 0, 0, 0);
}

static void fill_ok(pf_sync_file_t *f) {
    memset(f, 0, sizeof *f);
    f->kind = PF_STATUS_OK;
    f->in_progress = -1;
    f->total = -1;
    snprintf(f->state, sizeof f->state, "ok");
}

static void test_status_chip_rules(void) {
    pf_sync_file_t f;
    time_t now = 100000;
    fill_ok(&f);
    CHECK(pf_status_chip_problem(NULL, 3, now) == 0);
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    f.kind = PF_STATUS_MISSING;
    CHECK(pf_status_chip_problem(&f, 9, now) == 0);
    f.kind = PF_STATUS_CORRUPT;
    CHECK(pf_status_chip_problem(&f, 9, now) == 0);
    fill_ok(&f);
    f.kind = PF_STATUS_STALE;
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    snprintf(f.state, sizeof f.state, "storage_full");
    f.kind = PF_STATUS_PARTIAL;
    f.fail_count = 9;
    f.sync_fails = 9;
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    fill_ok(&f);
    f.photo_problem = 1;
    CHECK(pf_status_chip_problem(&f, 0, now) == 1);
    fill_ok(&f);
    CHECK(pf_status_chip_problem(&f, 3, now) == 1);
    CHECK(pf_status_chip_problem(&f, 2, now) == 0);
    fill_ok(&f);
    snprintf(f.state, sizeof f.state, "wrong_password");
    f.fail_count = 1;
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    f.fail_count = 2;
    CHECK(pf_status_chip_problem(&f, 0, now) == 1);
    f.fail_count = 0;
    f.sync_fails = 2;
    CHECK(pf_status_chip_problem(&f, 0, now) == 1);
    f.sync_fails = 0;
    f.bad_since = now - 1800;
    CHECK(pf_status_chip_problem(&f, 0, now) == 1);
    f.bad_since = now - 1799;
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    fill_ok(&f);
    snprintf(f.state, sizeof f.state, "need_config");
    f.fail_count = 4;
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    snprintf(f.state, sizeof f.state, "cancelled");
    CHECK(pf_status_chip_problem(&f, 0, now) == 0);
    snprintf(f.state, sizeof f.state, "relay_down");
    f.sync_fails = 2;
    CHECK(pf_status_chip_problem(&f, 0, now) == 1);
}

static void test_status_lines(void) {
    char buf[96];
    time_t day = at_date(2026, 6, 15, 22, 41);
    time_t yest = at_date(2026, 6, 14, 9, 5);
    time_t oct = at_date(2026, 10, 16, 8, 0);
    time_t later = at_date(2026, 12, 1, 12, 0);
    struct tm tm;
    time_t now = time(NULL);
    time_t tonight;
    CHECK(day > 0 && yest > 0 && oct > 0 && later > 0);
    pf_status_syncing_line(340, 1284, buf, sizeof buf);
    CHECK(strcmp(buf, "Copying photos \xc2\xb7 340 of 1,284") == 0);
    pf_status_syncing_line(-1, 10, buf, sizeof buf);
    CHECK(strcmp(buf, "Copying photos") == 0);
    pf_status_ready_line(1284, 0, day, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Synology NAS \xc2\xb7 1,284 photos") == 0);
    pf_status_ready_line(1, 0, day, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Synology NAS \xc2\xb7 1 photo") == 0);
    pf_status_ready_line(12, 0, day, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Synology NAS \xc2\xb7 12 photos") == 0);
    pf_status_ready_line(212, yest, day, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Synced yesterday \xc2\xb7 212 photos") == 0);
    pf_status_ready_line(212, oct, later, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Synced Oct 16 \xc2\xb7 212 photos") == 0);
    pf_status_ready_line(4, oct, later, 1, buf, sizeof buf);
    CHECK(strcmp(buf, "Synced Oct 16 \xc2\xb7 1 photo skipped") == 0);
    pf_status_ready_line(4, oct, later, 2, buf, sizeof buf);
    CHECK(strcmp(buf, "Synced Oct 16 \xc2\xb7 2 photos skipped") == 0);
    localtime_r(&now, &tm);
    tm.tm_hour = 22;
    tm.tm_min = 41;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    tonight = mktime(&tm);
    pf_status_ready_line(212, tonight, now, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "Synced 10:41 PM \xc2\xb7 212 photos") == 0);
    pf_status_full_photos_line(1180, 1284, buf, sizeof buf);
    CHECK(strcmp(buf, "1,180 of 1,284 on this frame") == 0);
    pf_status_full_status(buf, sizeof buf);
    CHECK(strcmp(buf, "Problem: the frame is full") == 0);
    pf_status_progress_count(12, 48, buf, sizeof buf);
    CHECK(strcmp(buf, "12 of 48") == 0);
    CHECK(pf_status_progress_permille(12, 48) == 250);
    CHECK(pf_status_progress_permille(0, 0) == -1);
}

static int copy_file(const char *src, const char *dst) {
    FILE *in = fopen(src, "rb");
    FILE *out = fopen(dst, "wb");
    char buf[4096];
    size_t n;
    if (!in || !out) {
        if (in) fclose(in);
        if (out) fclose(out);
        return -1;
    }
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            fclose(in);
            fclose(out);
            return -1;
        }
    }
    fclose(in);
    if (fclose(out) != 0) return -1;
    return 0;
}

static void test_status_lib_counts(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-lib-XXXXXX") != 0) dir[0] = 0;
    char path[320];
    pf_lib_counts_t c;
    FILE *idx;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    CHECK(pf_prescale_file("out/test-photos/small.jpg", dir, "ready", "album") == 0);
    snprintf(path, sizeof path, "%s/bad.json", dir);
    CHECK(write_all(path, "{\"file\":\"bad.jpg\",\"error\":\"jpeg\"}\n") == 0);
    snprintf(path, sizeof path, "%s/both.json", dir);
    CHECK(write_all(path, "{\"file\":\"both.jpg\",\"error\":\"jpeg\"}\n") == 0);
    snprintf(path, sizeof path, "%s/x.heic", dir);
    CHECK(write_all(path, "") == 0);
    snprintf(path, sizeof path, "%s/y.HEIF", dir);
    CHECK(write_all(path, "") == 0);
    snprintf(path, sizeof path, "%s/synology.index", dir);
    idx = fopen(path, "wb");
    CHECK(idx != NULL);
    if (idx) {
        fputs("1\tkey\tready\t0\n", idx);
        fputs("2\tkey\tpend\t1\n", idx);
        fputs("3\tkey\tthree\n", idx);
        fputs("4\tkey\tgone\t3\n", idx);
        fputs("5\tkey\tboth\t9\n", idx);
        CHECK(fclose(idx) == 0);
    }
    CHECK(pf_lib_counts(dir, &c) == 0);
    CHECK(c.ready == 1);
    CHECK(c.pending == 2);
    CHECK(c.failed == 3);
    CHECK(c.unsupported == 2);
    rm_tree(dir);
}

static void test_slide_sync_quiet(void) {
    pf_slide_t *s = two_photos();
    pf_sync_file_t f;
    CHECK(s != NULL);
    if (!s) return;
    fill_ok(&f);
    snprintf(f.state, sizeof f.state, "storage_full");
    CHECK(pf_status_chip_problem(&f, 0, 1000) == 0);
    pf_slide_sync_problem(s, 0, 1000);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1000) != PF_VIEW_SYNC);
    CHECK(strcmp(pf_slide_screen(s, 1000), "20-slideshow") == 0);
    pf_slide_free(s);
}

static void test_slide_sync_timer(void) {
    pf_slide_t *s = two_photos();
    CHECK(s != NULL);
    if (!s) return;
    pf_slide_sync_problem(s, 1, 1000);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_SYNC);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_SYNC);
    CHECK(strcmp(pf_slide_screen(s, 1000), "20s-sync-problem") == 0);
    CHECK(pf_slide_view(s, 10999) == PF_VIEW_SYNC);
    CHECK(pf_slide_view(s, 11000) == PF_VIEW_SYNC);
    pf_slide_free(s);

    s = two_photos();
    CHECK(s != NULL);
    if (!s) return;
    pf_slide_sync_problem(s, 1, 1000);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 4000) == PF_VIEW_SYNC);
    pf_slide_sync_problem(s, 0, 4000);
    CHECK(pf_slide_view(s, 4000) == PF_VIEW_PHOTO);
    pf_slide_sync_problem(s, 1, 5000);
    CHECK(pf_slide_go(s, 5000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 5000) == PF_VIEW_SYNC);
    pf_slide_free(s);

    s = two_photos();
    CHECK(s != NULL);
    if (!s) return;
    pf_slide_set_link(s, 0, 1, 0);
    pf_slide_sync_problem(s, 1, 0);
    CHECK(pf_slide_go(s, 125000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 125000) == PF_VIEW_WIFI);
    CHECK(strcmp(pf_slide_screen(s, 125000), "20w-no-wifi") == 0);
    CHECK(pf_slide_view(s, 129999) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 130000) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 134999) == PF_VIEW_WIFI);
    CHECK(pf_slide_view(s, 135000) == PF_VIEW_WIFI);
    pf_slide_set_link(s, 1, 1, 135000);
    CHECK(pf_slide_view(s, 135000) == PF_VIEW_SYNC);
    pf_slide_sync_problem(s, 0, 135000);
    CHECK(pf_slide_view(s, 135000) == PF_VIEW_PHOTO);
    pf_slide_free(s);
}

static void test_slide_sync_hourly(void) {
    pf_slide_t *s = two_photos();
    int64_t hour = 1000 + 3600000;
    CHECK(s != NULL);
    if (!s) return;
    pf_slide_sync_problem(s, 1, 1000);
    CHECK(pf_slide_go(s, 1000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 1000) == PF_VIEW_SYNC);
    CHECK(pf_slide_go(s, 20000, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, 20000) == PF_VIEW_SYNC);
    CHECK(pf_slide_go(s, hour, 1) == PF_TAP_NEXT);
    CHECK(pf_slide_view(s, hour) == PF_VIEW_SYNC);
    CHECK(strcmp(pf_slide_screen(s, hour), "20s-sync-problem") == 0);
    CHECK(pf_slide_view(s, hour + 10000) == PF_VIEW_SYNC);
    pf_slide_sync_problem(s, 0, hour + 10000);
    CHECK(pf_slide_view(s, hour + 10000) == PF_VIEW_PHOTO);
    pf_slide_free(s);
}

static int exists_reg(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static void test_prescale_atomic_fail(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-preatom-XXXXXX") != 0) dir[0] = 0;
    char src[320], js[320], land[320], tmp[340], body[256];
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(src, sizeof src, "%s/bad.jpg", dir);
    CHECK(write_all(src, "not a jpeg") == 0);
    CHECK(pf_prescale_file(src, dir, "bad", "album") != 0);
    snprintf(js, sizeof js, "%s/bad.json", dir);
    snprintf(land, sizeof land, "%s/bad.land.jpg", dir);
    snprintf(tmp, sizeof tmp, "%s/bad.land.jpg.tmp", dir);
    CHECK(exists_reg(js));
    CHECK(!exists_reg(land));
    CHECK(!exists_reg(tmp));
    snprintf(tmp, sizeof tmp, "%s/bad.port.jpg.tmp", dir);
    CHECK(!exists_reg(tmp));
    snprintf(tmp, sizeof tmp, "%s/bad.json.tmp", dir);
    CHECK(!exists_reg(tmp));
    CHECK(read_all(js, body, sizeof body) > 0);
    CHECK(strstr(body, "\"error\":\"jpeg\"") != NULL);
    CHECK(write_all(js, "{\"file\":\"keep\",\"error\":\"jpeg\"}\n") == 0);
    CHECK(pf_prescale_mark_failed(dir, "bad", "other.jpg") == 0);
    CHECK(read_all(js, body, sizeof body) > 0);
    CHECK(strcmp(body, "{\"file\":\"keep\",\"error\":\"jpeg\"}\n") == 0);
    CHECK(pf_prescale_file("out/test-photos/small.jpg", dir, "ok", "album") == 0);
    snprintf(tmp, sizeof tmp, "%s/ok.land.jpg.tmp", dir);
    CHECK(!exists_reg(tmp));
    snprintf(tmp, sizeof tmp, "%s/ok.json.tmp", dir);
    CHECK(!exists_reg(tmp));
    snprintf(land, sizeof land, "%s/ok.land.jpg", dir);
    CHECK(exists_reg(land));
    snprintf(js, sizeof js, "%s/ok.json", dir);
    CHECK(read_all(js, body, sizeof body) > 0);
    CHECK(strstr(body, "\"error\"") == NULL);
    rm_tree(dir);
}

static void test_prescale_heic_skip(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-heic-XXXXXX") != 0) dir[0] = 0;
    char sub[320], out[320], path[360];
    pf_prescale_job_t job;
    pf_prescale_job_result_t res;
    int wrote = 0, failed = 0;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(sub, sizeof sub, "%s/src", dir);
    snprintf(out, sizeof out, "%s/out", dir);
    CHECK(mkdir(sub, 0755) == 0);
    snprintf(path, sizeof path, "%s/pic.HEIC", sub);
    CHECK(write_all(path, "heic") == 0);
    snprintf(path, sizeof path, "%s/ok.jpg", sub);
    CHECK(copy_file("out/test-photos/small.jpg", path) == 0);
    CHECK(pf_prescale_dir(sub, out, NULL, NULL, &wrote, &failed) == 0);
    CHECK(wrote == 1);
    CHECK(failed == 0);
    CHECK(pf_prescale_unsupported() == 1);
    snprintf(path, sizeof path, "%s/pic.json", out);
    CHECK(!exists_reg(path));
    snprintf(path, sizeof path, "%s/ok.json", out);
    CHECK(exists_reg(path));
    memset(&job, 0, sizeof job);
    job.src = path;
    snprintf(path, sizeof path, "%s/more.heif", sub);
    job.src = path;
    job.out_dir = out;
    job.stem = "more";
    job.timeout_ms = 1000;
    CHECK(pf_prescale_job(&job, &res) == 0);
    CHECK(res.unsupported == 1);
    CHECK(res.failed == 0);
    CHECK(res.exit_code == 2);
    snprintf(path, sizeof path, "%s/more.json", out);
    CHECK(!exists_reg(path));
    rm_tree(dir);
}

static int64_t wall_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void test_prescale_job_timeout(void) {
    pf_prescale_job_t job;
    pf_prescale_job_result_t res;
    int64_t t0, dt;
    struct rlimit before, after;
    int nice_before, nice_after;
    memset(&job, 0, sizeof job);
    job.bin = "/bin/sleep";
    job.arg = "30";
    job.timeout_ms = 400;
    job.ui_cpu = -1;
    CHECK(getrlimit(RLIMIT_AS, &before) == 0);
    nice_before = getpriority(PRIO_PROCESS, 0);
    t0 = wall_ms();
    CHECK(pf_prescale_job(&job, &res) == 0);
    dt = wall_ms() - t0;
    CHECK(res.timed_out == 1);
    CHECK(res.failed == 1);
    CHECK(res.unsupported == 0);
    CHECK(dt < 3000);
    CHECK(getrlimit(RLIMIT_AS, &after) == 0);
    CHECK(before.rlim_cur == after.rlim_cur);
    nice_after = getpriority(PRIO_PROCESS, 0);
    CHECK(nice_before == nice_after);
}

static void test_prescale_job_fail(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-prefail-XXXXXX") != 0) dir[0] = 0;
    char js[320], body[256];
    pf_prescale_job_t job;
    pf_prescale_job_result_t res;
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    memset(&job, 0, sizeof job);
    job.bin = "/bin/false";
    job.src = "nope.jpg";
    job.out_dir = dir;
    job.stem = "nope";
    job.timeout_ms = 2000;
    job.ui_cpu = -1;
    CHECK(pf_prescale_job(&job, &res) == 0);
    CHECK(res.failed == 1);
    CHECK(res.timed_out == 0);
    CHECK(res.exit_code != 0);
    snprintf(js, sizeof js, "%s/nope.json", dir);
    CHECK(exists_reg(js));
    CHECK(read_all(js, body, sizeof body) > 0);
    CHECK(strstr(body, "\"error\":\"jpeg\"") != NULL);
    CHECK(strstr(body, "nope.jpg") != NULL);
    rm_tree(dir);
}

static int cpu_in_list(const char *s, int cpu) {
    if (!s) return 0;
    while (*s) {
        char *end = NULL;
        long a, b;
        while (*s == ' ' || *s == '\n') s++;
        if (!*s) break;
        a = strtol(s, &end, 10);
        if (end == s) return 0;
        b = a;
        if (*end == '-') {
            b = strtol(end + 1, &end, 10);
        }
        if (cpu >= a && cpu <= b) return 1;
        if (*end == ',') end++;
        s = end;
    }
    return 0;
}

static void test_prescale_limits(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-prelim-XXXXXX") != 0) dir[0] = 0;
    char script[320], nicep[320], asp[320], cpus[320];
    char niceb[32], asb[64], cpub[64];
    pf_prescale_job_t job;
    pf_prescale_job_result_t res;
    FILE *f;
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(script, sizeof script, "%s/limits.sh", dir);
    snprintf(nicep, sizeof nicep, "%s/nice", dir);
    snprintf(asp, sizeof asp, "%s/as", dir);
    snprintf(cpus, sizeof cpus, "%s/cpus", dir);
    f = fopen(script, "wb");
    CHECK(f != NULL);
    if (f) {
        fprintf(f, "#!/bin/sh\n");
        fprintf(f, "awk '{ i = index($0, \")\"); rest = substr($0, i + 2); n = split(rest, f, \" \"); print f[17] }' /proc/self/stat > '%s'\n", nicep);
        fprintf(f, "awk '/Max address space/ { print $4 }' /proc/self/limits > '%s'\n", asp);
        fprintf(f, "awk '/Cpus_allowed_list/ { print $2 }' /proc/self/status > '%s'\n", cpus);
        fprintf(f, "exit 0\n");
        CHECK(fclose(f) == 0);
    }
    CHECK(chmod(script, 0755) == 0);
    memset(&job, 0, sizeof job);
    job.bin = script;
    job.timeout_ms = 5000;
    job.mem_bytes = 128ull * 1024ull * 1024ull;
    job.nice_val = 10;
    job.ui_cpu = 0;
    CHECK(pf_prescale_job(&job, &res) == 0);
    CHECK(res.failed == 0);
    CHECK(res.exit_code == 0);
    CHECK(res.timed_out == 0);
    CHECK(read_all(nicep, niceb, sizeof niceb) > 0);
    CHECK(atoi(niceb) == 10);
    CHECK(read_all(asp, asb, sizeof asb) > 0);
    CHECK(strcmp(asb, "134217728\n") == 0 || strcmp(asb, "134217728") == 0);
    if (ncpu > 1) {
        CHECK(read_all(cpus, cpub, sizeof cpub) > 0);
        CHECK(cpu_in_list(cpub, 0) == 0);
        CHECK(cpu_in_list(cpub, 1) == 1);
    }
    rm_tree(dir);
}

/* Unix seconds past signed 32-bit time, used by the Y2038 cases. */
static time_t g_y2038_now;

static time_t y2038_now(void) { return g_y2038_now; }

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    long sz;
    char *buf;
    size_t n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0 || sz > 2 * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[sz] = 0;
    return buf;
}

static int key_is_lld(const char *buf, const char *key) {
    char want[64];
    char bare[64];
    const char *p;
    size_t bare_n;
    snprintf(want, sizeof want, "%s=%%lld", key);
    if (!strstr(buf, want)) return 0;
    snprintf(bare, sizeof bare, "%s=%%ld", key);
    bare_n = strlen(bare);
    p = buf;
    while ((p = strstr(p, bare)) != NULL) {
        if (p[bare_n] != 'l') return 0;
        p += bare_n;
    }
    return 1;
}

static int has_bare_strtol(const char *buf) {
    const char *p = buf;
    while ((p = strstr(p, "strtol")) != NULL) {
        if (strncmp(p, "strtoll", 7) != 0 && strncmp(p, "strtoul", 7) != 0 &&
            strncmp(p, "strtoull", 8) != 0)
            return 1;
        p += 6;
    }
    return 0;
}

static void test_y2038_parse(void) {
    pf_sync_file_t f;
    char text[640];
    char neg[256];
    const time_t back = (time_t)2208988800LL;
    const time_t skip = (time_t)2300000000LL;
    const time_t last = (time_t)2423259324LL;
    const time_t bad = (time_t)2210000000LL;
    const char *old =
        "state=ok\n"
        "backoff_until=2147483647\n"
        "fail_count=1\n"
        "skip_n=2\n"
        "skip_since=1699996400\n"
        "photo_problem=0\n"
        "last_ok=1699990000\n"
        "in_progress=3\n"
        "total=10\n"
        "syncing=0\n"
        "bad_since=1690000000\n"
        "sync_fails=1\n"
        "unsupported=0\n";
    const char *overflow =
        "state=wrong_password\n"
        "backoff_until=99999999999999999999\n"
        "fail_count=1\n"
        "skip_n=0\n"
        "skip_since=0\n"
        "photo_problem=0\n";
    snprintf(text, sizeof text,
             "state=wrong_password\n"
             "backoff_until=%lld\n"
             "fail_count=2\n"
             "skip_n=4\n"
             "skip_since=%lld\n"
             "photo_problem=1\n"
             "last_ok=%lld\n"
             "in_progress=3\n"
             "total=9\n"
             "syncing=0\n"
             "bad_since=%lld\n"
             "sync_fails=2\n"
             "unsupported=1\n",
             (long long)back, (long long)skip, (long long)last, (long long)bad);
    CHECK(pf_sync_file_parse(text, strlen(text), last, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.backoff_until == back);
    CHECK(f.skip_since == skip);
    CHECK(f.last_ok == last);
    CHECK(f.bad_since == bad);
    CHECK(f.fail_count == 2);
    CHECK(f.skip_n == 4);
    CHECK(f.photo_problem == 1);
    CHECK(strcmp(f.state, "wrong_password") == 0);
    snprintf(text, sizeof text, "%slast_ok=%lld\n", k_six, (long long)(last - 21600));
    CHECK(pf_sync_file_parse(text, strlen(text), last, &f) == 0);
    CHECK(f.kind == PF_STATUS_STALE);
    CHECK(f.last_ok == last - 21600);
    snprintf(text, sizeof text, "%slast_ok=%lld\n", k_six, (long long)(last - 21599));
    CHECK(pf_sync_file_parse(text, strlen(text), last, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.last_ok == last - 21599);
    snprintf(text, sizeof text, "%slast_ok=%lld\n", k_six, (long long)back);
    CHECK(pf_sync_file_parse(text, strlen(text), back + 21600, &f) == 0);
    CHECK(f.kind == PF_STATUS_STALE);
    CHECK(f.last_ok == back);
    CHECK(pf_sync_file_parse(text, strlen(text), back + 21599, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.last_ok == back);
    snprintf(text, sizeof text, "%slast_ok=2147483648\n", k_six);
    CHECK(pf_sync_file_parse(text, strlen(text), (time_t)2147483648LL, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.last_ok == (time_t)2147483648LL);
    fill_ok(&f);
    snprintf(f.state, sizeof f.state, "wrong_password");
    f.bad_since = last - 1800;
    CHECK(pf_status_chip_problem(&f, 0, last) == 1);
    f.bad_since = last - 1799;
    CHECK(pf_status_chip_problem(&f, 0, last) == 0);
    CHECK(pf_sync_file_parse(old, strlen(old), (time_t)1700001000LL, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.backoff_until == (time_t)2147483647LL);
    CHECK(f.fail_count == 1);
    CHECK(f.skip_n == 2);
    CHECK(f.skip_since == (time_t)1699996400LL);
    CHECK(f.photo_problem == 0);
    CHECK(f.last_ok == (time_t)1699990000LL);
    CHECK(f.in_progress == 3);
    CHECK(f.total == 10);
    CHECK(f.syncing == 0);
    CHECK(f.bad_since == (time_t)1690000000LL);
    CHECK(f.sync_fails == 1);
    CHECK(f.unsupported == 0);
    CHECK(strcmp(f.state, "ok") == 0);
    CHECK(pf_sync_file_parse(overflow, strlen(overflow), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
    snprintf(neg, sizeof neg, "%slast_ok=-1\n", k_six);
    CHECK(pf_sync_file_parse(neg, strlen(neg), 1000, &f) == 0);
    CHECK(f.kind == PF_STATUS_CORRUPT);
}

static void test_y2038_source_formats(void) {
    char *sy = slurp("src/sources/synology.c");
    char *st = slurp("backend/status.c");
    CHECK(sy != NULL && st != NULL);
    if (!sy || !st) {
        free(sy);
        free(st);
        return;
    }
    CHECK(key_is_lld(sy, "backoff_until"));
    CHECK(key_is_lld(sy, "skip_since"));
    CHECK(key_is_lld(sy, "last_ok"));
    CHECK(key_is_lld(sy, "bad_since"));
    CHECK(strstr(sy, "strtoll") != NULL);
    CHECK(strstr(sy, "(long)pf_clock_now") == NULL);
    CHECK(strstr(st, "strtoll") != NULL);
    CHECK(!has_bare_strtol(st));
    CHECK(strstr(st, "(long)now") == NULL);
    free(sy);
    free(st);
}

static void test_y2038_roundtrip(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-y2038-XXXXXX") != 0) dir[0] = 0;
    char photo[320], resolv[320], path[320], body[1024], got[1024], saved[512];
    const char *prev;
    pf_sy_cfg cfg;
    pf_sync_file_t f;
    int rc;
    const time_t back = (time_t)2208988800LL;
    const time_t skip = (time_t)2300000000LL;
    const time_t last = (time_t)2423259324LL;
    const time_t bad = (time_t)2210000000LL;
    prev = pf_config_dir();
    snprintf(saved, sizeof saved, "%s", prev ? prev : "");
    if (!mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    snprintf(photo, sizeof photo, "%s/photos", dir);
    snprintf(resolv, sizeof resolv, "%s/resolv.conf", dir);
    snprintf(path, sizeof path, "%s/synology.state", dir);
    CHECK(mkdir(photo, 0700) == 0);
    CHECK(write_all(resolv, "# no nameserver\n") == 0);
    snprintf(body, sizeof body,
             "state=seeded\n"
             "backoff_until=%lld\n"
             "fail_count=2\n"
             "skip_n=4\n"
             "skip_since=%lld\n"
             "photo_problem=1\n"
             "last_ok=%lld\n"
             "in_progress=3\n"
             "total=9\n"
             "syncing=0\n"
             "bad_since=%lld\n"
             "sync_fails=2\n"
             "unsupported=1\n",
             (long long)back, (long long)skip, (long long)last, (long long)bad);
    CHECK(write_all(path, body) == 0);
    pf_config_set_dir(dir);
    g_y2038_now = back - 1;
    pf_clock_test_hooks(y2038_now, NULL);
    memset(&cfg, 0, sizeof cfg);
    snprintf(cfg.qc_id, sizeof cfg.qc_id, "share1");
    snprintf(cfg.sharing_id, sizeof cfg.sharing_id, "AbCdEf");
    snprintf(cfg.password, sizeof cfg.password, "secret");
    snprintf(cfg.photo_dir, sizeof cfg.photo_dir, "%s", photo);
    snprintf(cfg.resolv_path, sizeof cfg.resolv_path, "%s", resolv);
    rc = pf_synology_sync_once(&cfg);
    CHECK(rc == PF_SY_WRONG_PASSWORD);
    CHECK(read_all(path, got, sizeof got) > 0);
    CHECK(strstr(got, "backoff_until=2208988800\n") != NULL);
    CHECK(strstr(got, "skip_since=2300000000\n") != NULL);
    CHECK(strstr(got, "last_ok=2423259324\n") != NULL);
    CHECK(strstr(got, "bad_since=2210000000\n") != NULL);
    CHECK(pf_sync_file_load(path, g_y2038_now, &f) == 0);
    CHECK(f.kind == PF_STATUS_OK);
    CHECK(f.backoff_until == back);
    CHECK(f.skip_since == skip);
    CHECK(f.last_ok == last);
    CHECK(f.bad_since == bad);
    CHECK(f.fail_count == 2);
    CHECK(strcmp(f.state, "wrong_password") == 0);
    g_y2038_now = back + 1;
    snprintf(cfg.password, sizeof cfg.password, "secret");
    rc = pf_synology_sync_once(&cfg);
    CHECK(rc == PF_SY_NO_RESOLVER);
    CHECK(pf_sync_file_load(path, g_y2038_now, &f) == 0);
    CHECK(f.backoff_until == 0);
    CHECK(f.last_ok == last);
    CHECK(f.skip_since == skip);
    CHECK(f.bad_since == bad);
    CHECK(strcmp(f.state, "no_resolver") == 0);
    snprintf(body, sizeof body,
             "state=wrong_password\n"
             "backoff_until=99999999999999999999\n"
             "fail_count=1\n"
             "skip_n=0\n"
             "skip_since=0\n"
             "photo_problem=0\n");
    CHECK(write_all(path, body) == 0);
    snprintf(cfg.password, sizeof cfg.password, "secret");
    g_y2038_now = back;
    rc = pf_synology_sync_once(&cfg);
    CHECK(rc == PF_SY_NO_RESOLVER);
    CHECK(pf_sync_file_load(path, g_y2038_now, &f) == 0);
    CHECK(f.backoff_until == 0);
    CHECK(strcmp(f.state, "no_resolver") == 0);
    pf_clock_test_hooks(NULL, NULL);
    if (saved[0]) pf_config_set_dir(saved);
    rm_tree(dir);
}

enum { PF_BUILD_LINE = 16384, PF_BUILD_RECIPE = 16384 };

typedef struct {
    int obj_rules;
    int bin_rules;
    int bad;
    int arm_lines;
    int have_def;
    char bad_name[192];
} frame_scan_t;

static int next_logical(const char **pp, char *out, size_t cap) {
    const char *p = *pp;
    size_t n = 0;
    if (!p || !*p) return 0;
    while (*p) {
        if (*p == '\\' && p[1] == '\n') {
            if (n + 1 >= cap) return -1;
            out[n++] = ' ';
            p += 2;
            continue;
        }
        if (*p == '\\' && p[1] == '\r' && p[2] == '\n') {
            if (n + 1 >= cap) return -1;
            out[n++] = ' ';
            p += 3;
            continue;
        }
        if (*p == '\n') {
            p++;
            break;
        }
        if (*p != '\r') {
            if (n + 1 >= cap) return -1;
            out[n++] = *p;
        }
        p++;
    }
    out[n] = 0;
    *pp = p;
    return 1;
}

static int append_text(char *dst, size_t *n, size_t cap, const char *src) {
    size_t k = strlen(src);
    if (*n + k + 2 >= cap) return -1;
    if (*n) dst[(*n)++] = '\n';
    memcpy(dst + *n, src, k);
    *n += k;
    dst[*n] = 0;
    return 0;
}

static int has_flag_c(const char *s) {
    const char *p = s;
    while ((p = strstr(p, "-c")) != NULL) {
        char prev = (p == s) ? ' ' : p[-1];
        char next = p[2];
        if ((prev == ' ' || prev == '\t') &&
            (next == ' ' || next == '\t' || next == 0 || next == '\n'))
            return 1;
        p += 2;
    }
    return 0;
}

static int has_c_source(const char *s) {
    const char *p = s;
    while ((p = strstr(p, ".c")) != NULL) {
        char prev = (p == s) ? ' ' : p[-1];
        char next = p[2];
        if (prev != '.' && (next == ' ' || next == '\t' || next == 0 || next == '\n' || next == '\\'))
            return 1;
        p += 2;
    }
    return 0;
}

static int recipe_compiles_c(const char *s) {
    int cc;
    if (!s) return 0;
    cc = strstr(s, "$(CC)") || strstr(s, "gcc") || strstr(s, "clang");
    if (!cc) return 0;
    return has_flag_c(s) || has_c_source(s);
}

static int recipe_has_time(const char *s) {
    return s && (strstr(s, "$(FRAME_TIME_CFLAGS)") || strstr(s, "-D_TIME_BITS=64"));
}

static int is_frame_obj(const char *w, size_t n) {
    static const char pfx[] = "out/obj/frame/";
    if (n < sizeof pfx - 1 + 2) return 0;
    if (memcmp(w, pfx, sizeof pfx - 1) != 0) return 0;
    return w[n - 2] == '.' && w[n - 1] == 'o';
}

static int is_frame_bin(const char *w, size_t n) {
    static const char pfx[] = "out/frame/";
    if (n <= sizeof pfx - 1) return 0;
    if (memcmp(w, pfx, sizeof pfx - 1) != 0) return 0;
    return w[n - 1] != '/';
}

static void note_bad(frame_scan_t *sc, const char *name) {
    sc->bad++;
    if (!sc->bad_name[0]) snprintf(sc->bad_name, sizeof sc->bad_name, "%s", name ? name : "?");
}

static void consider_target_word(frame_scan_t *sc, const char *w, size_t n, const char *recipe) {
    char name[192];
    int obj = is_frame_obj(w, n);
    int bin = !obj && is_frame_bin(w, n);
    if (!obj && !bin) return;
    if (!recipe_compiles_c(recipe)) return;
    if (n >= sizeof name) n = sizeof name - 1;
    memcpy(name, w, n);
    name[n] = 0;
    if (!recipe_has_time(recipe)) {
        note_bad(sc, name);
        return;
    }
    if (obj) sc->obj_rules++;
    else sc->bin_rules++;
}

static void consider_rule(frame_scan_t *sc, const char *target, const char *recipe) {
    const char *p = target;
    if (!target) return;
    while (*p) {
        const char *w;
        size_t n;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        w = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        n = (size_t)(p - w);
        consider_target_word(sc, w, n, recipe);
    }
}

static int copy_target(const char *s, char *left, size_t left_n) {
    const char *p = s;
    const char *colon = NULL;
    const char *start;
    const char *end;
    size_t n;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '#' || *p == 0) return 0;
    start = p;
    for (; *p && *p != '#'; p++) {
        if (*p == '=') return 0;
        if (*p == ':' && p[1] == '=') return 0;
        if (*p == ':') {
            colon = p;
            break;
        }
    }
    if (!colon) return 0;
    end = colon;
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
    n = (size_t)(end - start);
    if (n == 0 || n + 1 > left_n) return 0;
    memcpy(left, start, n);
    left[n] = 0;
    return 1;
}

static int is_frame_time_def(const char *s) {
    const char *p = s;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "FRAME_TIME_CFLAGS", 17) != 0) return 0;
    p += 17;
    while (*p == ' ' || *p == '\t') p++;
    return *p == ':' || *p == '=' || *p == '?';
}

static int is_arm_cflags(const char *s) {
    if (!strstr(s, "CMAKE_C_FLAGS")) return 0;
    return strstr(s, "CMAKE_SYSTEM_PROCESSOR=arm") || strstr(s, "mfpu=neon") ||
           strstr(s, "gnueabihf");
}

static int shell_writes_frame_c(const char *s) {
    int path = strstr(s, "out/obj/frame/") || strstr(s, "out/frame/");
    int cc = strstr(s, "$(CC)") || strstr(s, "gcc") || strstr(s, "CMAKE_C_FLAGS");
    if (!path || !cc) return 0;
    return recipe_compiles_c(s) || strstr(s, ".c") || strstr(s, "CMAKE_C_FLAGS");
}

static int scan_build_file(const char *path, frame_scan_t *sc, int make_rules) {
    char *text = slurp(path);
    const char *p;
    char line[PF_BUILD_LINE];
    char target[1024];
    char recipe[PF_BUILD_RECIPE];
    size_t recipe_n = 0;
    int have = 0;
    int rc;
    if (!text) return -1;
    p = text;
    target[0] = 0;
    recipe[0] = 0;
    while ((rc = next_logical(&p, line, sizeof line)) != 0) {
        if (rc < 0) {
            free(text);
            return -1;
        }
        if (make_rules && line[0] == '\t') {
            if (have && append_text(recipe, &recipe_n, sizeof recipe, line) != 0) {
                free(text);
                return -1;
            }
            continue;
        }
        if (make_rules && have) {
            consider_rule(sc, target, recipe);
            have = 0;
            recipe_n = 0;
            recipe[0] = 0;
            target[0] = 0;
        }
        if (is_frame_time_def(line)) {
            sc->have_def = 1;
            if (!strstr(line, "-D_TIME_BITS=64 -D_FILE_OFFSET_BITS=64")) note_bad(sc, "FRAME_TIME_CFLAGS");
        }
        if (!make_rules && is_arm_cflags(line)) {
            if (!strstr(line, "-D_TIME_BITS=64") || !strstr(line, "-D_FILE_OFFSET_BITS=64"))
                note_bad(sc, "armhf CMAKE_C_FLAGS");
            else
                sc->arm_lines++;
        }
        if (!make_rules && shell_writes_frame_c(line) && !recipe_has_time(line))
            note_bad(sc, "shell frame compile");
        if (make_rules && copy_target(line, target, sizeof target)) {
            have = 1;
            recipe_n = 0;
            recipe[0] = 0;
        }
    }
    if (make_rules && have) consider_rule(sc, target, recipe);
    free(text);
    return 0;
}

static void test_frame_time_bits(void) {
    frame_scan_t sc;
    frame_scan_t arm;
    memset(&sc, 0, sizeof sc);
    CHECK(scan_build_file("Makefile", &sc, 1) == 0);
    if (sc.bad) fprintf(stderr, "frame time flag missing: %s\n", sc.bad_name);
    if (sc.obj_rules < 5 || sc.bin_rules < 2)
        fprintf(stderr, "frame C rules: obj %d bin %d\n", sc.obj_rules, sc.bin_rules);
    CHECK(sc.have_def == 1);
    CHECK(sc.bad == 0);
    CHECK(sc.obj_rules >= 5);
    CHECK(sc.bin_rules >= 2);
    memset(&arm, 0, sizeof arm);
    CHECK(scan_build_file("tools/build_mbedtls.sh", &arm, 0) == 0);
    if (arm.bad) fprintf(stderr, "mbedtls time flag missing: %s\n", arm.bad_name);
    CHECK(arm.bad == 0);
    CHECK(arm.arm_lines >= 1);
    memset(&arm, 0, sizeof arm);
    CHECK(scan_build_file("tools/build_jpeg.sh", &arm, 0) == 0);
    if (arm.bad) fprintf(stderr, "jpeg time flag missing: %s\n", arm.bad_name);
    CHECK(arm.bad == 0);
    CHECK(arm.arm_lines >= 1);
}

void test_status(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_status_parse_missing();
    test_status_parse_partial();
    test_status_parse_corrupt();
    test_status_parse_ok_optional();
    test_status_parse_stale();
    test_status_load_mtime_stale();
    test_status_load_symlink();
    test_status_clamp_progress();
    test_synology_state_mode();
    test_status_space_threshold();
    test_status_chip_rules();
    test_status_lines();
    test_status_lib_counts();
    test_slide_sync_quiet();
    test_slide_sync_timer();
    test_slide_sync_hourly();
    test_prescale_atomic_fail();
    test_prescale_heic_skip();
    test_prescale_job_timeout();
    test_prescale_job_fail();
    test_prescale_limits();
    test_y2038_parse();
    test_y2038_source_formats();
    test_y2038_roundtrip();
    test_frame_time_bits();
    pf_space_test_hook(0, 0, 0, 0);
}
