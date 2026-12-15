#define _POSIX_C_SOURCE 200809L
#include "backend.h"
#include "config.h"
#include "kbd.h"
#include "share_link.h"
#include "share_secret.h"
#include "source_flow.h"
#include "screen_names.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static int contains_ci(const char *hay, size_t n, const char *needle) {
    size_t m = strlen(needle);
    size_t i, j;
    if (m == 0 || n < m) return 0;
    for (i = 0; i + m <= n; i++) {
        for (j = 0; j < m; j++) {
            unsigned char a = (unsigned char)hay[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
            if (a != b) break;
        }
        if (j == m) return 1;
    }
    return 0;
}

static int file_has(const char *path, const char *needle, int ci) {
    FILE *f;
    char *buf;
    struct stat st;
    size_t n;
    int hit;
    if (stat(path, &st) != 0 || st.st_size < 0) return -1;
    f = fopen(path, "rb");
    if (!f) return -1;
    buf = malloc((size_t)st.st_size + 1);
    if (!buf) {
        fclose(f);
        return -1;
    }
    n = fread(buf, 1, (size_t)st.st_size, f);
    fclose(f);
    buf[n] = 0;
    if (ci) hit = contains_ci(buf, n, needle);
    else {
        size_t m = strlen(needle);
        size_t i;
        hit = 0;
        if (m && n >= m) {
            for (i = 0; i + m <= n; i++) {
                if (memcmp(buf + i, needle, m) == 0) {
                    hit = 1;
                    break;
                }
            }
        }
    }
    free(buf);
    return hit;
}

static int count_tmp(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *de;
    int temps = 0;
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        if (strstr(de->d_name, ".tmp.")) temps++;
    }
    closedir(d);
    return temps;
}

static void expect_link(const char *raw, pf_link_status_t st, const char *qc, const char *code,
                        const char *url) {
    pf_share_link_t out;
    memset(&out, 0x41, sizeof out);
    CHECK(pf_share_link_normalize(raw, &out) == st);
    if (st != PF_LINK_OK) {
        CHECK(out.url[0] == 0 && out.qc_id[0] == 0 && out.host[0] == 0 && out.code[0] == 0);
        return;
    }
    CHECK(qc && strcmp(out.qc_id, qc) == 0);
    CHECK(code && strcmp(out.code, code) == 0);
    if (url) CHECK(strcmp(out.url, url) == 0);
}

static void test_urls(void) {
    char long_code[80];
    char url[320];
    char big[400];
    const char *base = "https://share1.quickconnect.to/mo/sharing/AbCdEf";
    size_t i;
    size_t blen;

    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf", PF_LINK_OK, "share1", "AbCdEf",
                "https://share1.quickconnect.to/mo/sharing/AbCdEf");
    expect_link("https://share1.eu-1.quickconnect.to/photo/mo/sharing/AbCdEf", PF_LINK_OK, "share1",
                "AbCdEf", "https://share1.eu-1.quickconnect.to/photo/mo/sharing/AbCdEf");
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf?album=1", PF_LINK_OK, "share1",
                "AbCdEf", NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf#top", PF_LINK_OK, "share1", "AbCdEf",
                NULL);
    expect_link("https://Share1.QuickConnect.To/mo/sharing/AbCdEf", PF_LINK_OK, "Share1", "AbCdEf",
                NULL);
    expect_link("https://share1.quickconnect.to:443/mo/sharing/AbCdEf", PF_LINK_OK, "share1", "AbCdEf",
                NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf/album", PF_LINK_OK, "share1",
                "AbCdEf", NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf/a.jpg", PF_LINK_OK, "share1",
                "AbCdEf", NULL);
    expect_link("  https://share1.quickconnect.to/mo/sharing/AbCdEf  ", PF_LINK_OK, "share1", "AbCdEf",
                "https://share1.quickconnect.to/mo/sharing/AbCdEf");
    expect_link("share1.quickconnect.to/mo/sharing/AbCdEf", PF_LINK_OK, "share1", "AbCdEf",
                "https://share1.quickconnect.to/mo/sharing/AbCdEf");

    memset(long_code, 'A', 64);
    long_code[64] = 0;
    snprintf(url, sizeof url, "https://share1.quickconnect.to/mo/sharing/%s", long_code);
    expect_link(url, PF_LINK_OK, "share1", long_code, url);
    long_code[64] = 'B';
    long_code[65] = 0;
    snprintf(url, sizeof url, "https://share1.quickconnect.to/mo/sharing/%s", long_code);
    expect_link(url, PF_LINK_BAD, NULL, NULL, NULL);

    blen = strlen(base);
    memcpy(big, base, blen);
    i = blen;
    while (i + 2 <= 256) {
        big[i++] = '/';
        big[i++] = 'x';
    }
    if (i < 256) big[i++] = 'z';
    big[i] = 0;
    CHECK(strlen(big) == 256);
    expect_link(big, PF_LINK_OK, "share1", "AbCdEf", big);
    big[256] = 'y';
    big[257] = 0;
    expect_link(big, PF_LINK_BAD, NULL, NULL, NULL);

    expect_link("https://gofile.me/d/AbCdEf", PF_LINK_GOFILE, NULL, NULL, NULL);
    expect_link("http://gofile.me/d/AbCdEf", PF_LINK_GOFILE, NULL, NULL, NULL);
    expect_link("https://eu.gofile.me/d/AbCdEf", PF_LINK_GOFILE, NULL, NULL, NULL);
    expect_link("https://user:pw@gofile.me/d/AbCdEf", PF_LINK_GOFILE, NULL, NULL, NULL);
    expect_link("https://gofile.me/d/Ab CdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://gofile.me.evil.com/mo/sharing/AbCdEf", PF_LINK_NOT_SUPPORTED, NULL, NULL,
                NULL);
    expect_link("https://nas.synology.me/mo/sharing/AbCdEf", PF_LINK_NOT_SUPPORTED, NULL, NULL, NULL);
    expect_link("https://example.com/mo/sharing/AbCdEf", PF_LINK_NOT_SUPPORTED, NULL, NULL, NULL);
    expect_link("http://share1.quickconnect.to/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://192.0.2.10/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://[2001:db8::1]/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://share1.quickconnect.to:8443/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL,
                NULL);
    expect_link("https://user:pw@share1.quickconnect.to/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL,
                NULL);
    expect_link("https://share1.quickconnect.to/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdE", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/Ab-CdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://share_1.quickconnect.to/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://-share1.quickconnect.to/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf.txt", PF_LINK_BAD, NULL, NULL,
                NULL);
    expect_link("https://share1.quickconnect.to/mo/sharing/AbCdEf/../x", PF_LINK_BAD, NULL, NULL,
                NULL);
    expect_link("https://share1.quickconnect.to.example/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL,
                NULL);
    expect_link("https://share1.quickconnect.to", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link("https://localhost/mo/sharing/AbCdEf", PF_LINK_BAD, NULL, NULL, NULL);
    expect_link(NULL, PF_LINK_BAD, NULL, NULL, NULL);

    {
        int nlen;
        char code[80];
        char built[192];
        const char *prefix = "https://share1.quickconnect.to/mo/sharing/";
        for (nlen = 0; nlen <= 70; nlen++) {
            memset(code, 'a', (size_t)nlen);
            code[nlen] = 0;
            snprintf(built, sizeof built, "%s%s", prefix, code);
            if (nlen >= 6 && nlen <= 64)
                expect_link(built, PF_LINK_OK, "share1", code, built);
            else
                expect_link(built, PF_LINK_BAD, NULL, NULL, NULL);
        }
    }
}

static void test_keyboard(void) {
    pf_kbd_t k;
    char field[300];
    char out[8];

    CHECK(pf_field_max_len("06k-synology-keyboard", 0) == 256);
    CHECK(pf_field_max_len("06kp-synology-password", 1) == 64);
    CHECK(pf_field_max_len("03-wifi-password", 0) == 63);
    memset(field, 'a', 252);
    field[252] = 0;
    CHECK(pf_field_put(field, sizeof field, 256, ".com") == 4);
    CHECK(strlen(field) == 256);
    CHECK(strcmp(field + 252, ".com") == 0);
    CHECK(pf_field_put(field, sizeof field, 256, "x") == 0);
    memset(field, 'p', 64);
    field[64] = 0;
    CHECK(pf_field_put(field, sizeof field, 64, "x") == 0);
    CHECK(strlen(field) == 64);

    pf_kbd_init(&k);
    pf_kbd_set_url(&k, 1);
    pf_kbd_shift(&k, 1000);
    CHECK(pf_kbd_layer(&k) == PF_KBD_UPPER);
    pf_kbd_shift(&k, 1100);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    pf_kbd_shift(&k, 2000);
    pf_kbd_shift(&k, 2010);
    CHECK(pf_kbd_layer(&k) != PF_KBD_CAPS);
    CHECK(pf_kbd_commit(&k, "space", out, sizeof out) == 0);
    pf_kbd_shift(&k, 3000);
    CHECK(pf_kbd_layer(&k) == PF_KBD_UPPER);
    CHECK(pf_kbd_commit_text(&k, "dotcom", out, sizeof out) == 4);
    CHECK(strcmp(out, ".com") == 0);
    CHECK(pf_kbd_layer(&k) == PF_KBD_LOWER);
    pf_kbd_symbols(&k);
    CHECK(strcmp(pf_kbd_face(&k, "."), ".") == 0);
    CHECK(strcmp(pf_kbd_face(&k, "-"), "-") == 0);
    CHECK(strcmp(pf_kbd_face(&k, "dotcom"), ".com") == 0);
    CHECK(pf_action_is_off("06a-synology-form", 1, "https://") == 1);
    CHECK(pf_action_is_off("06k-synology-keyboard", 0, "https://share1") == 0);
}

static void test_copy(void) {
    int g = file_has("src/layout.json", "Google", 1);
    int q = file_has("src/layout.json", "QuickConnect ID", 0);
    int a = file_has("src/layout.json", "Account name", 0);
    CHECK(g == 0);
    CHECK(q == 0);
    CHECK(a == 0);
    g = file_has("ui/layout_gen.c", "Google", 1);
    q = file_has("ui/layout_gen.c", "QuickConnect ID", 0);
    a = file_has("ui/layout_gen.c", "Account name", 0);
    CHECK(g == 0);
    CHECK(q == 0);
    CHECK(a == 0);
    CHECK(pf_screen_find("06g-google-link") < 0);
    CHECK(pf_screen_find("06-add-source") < 0);
    CHECK(strcmp(pf_source_add_screen(), "06a-synology-form") == 0);
}

static const char *pat_url(const char *id) {
    static char url[160];
    snprintf(url, sizeof url, "https://%s.quickconnect.to/mo/sharing/AbCdEf", id);
    return url;
}

static int secret_exists(const char *dir) {
    char path[512];
    struct stat st;
    snprintf(path, sizeof path, "%s/secrets/synology.conf", dir);
    return stat(path, &st) == 0;
}

static void snap_secrets(const char *dir, char *out, size_t cap) {
    char path[512];
    char lines[16][160];
    DIR *d;
    struct dirent *de;
    int n = 0;
    int i, j;
    if (!out || cap == 0) return;
    out[0] = 0;
    snprintf(path, sizeof path, "%s/secrets", dir);
    d = opendir(path);
    if (!d) return;
    while ((de = readdir(d)) != NULL && n < 16) {
        char file[512];
        struct stat st;
        if (de->d_name[0] == '.') continue;
        snprintf(file, sizeof file, "%s/%s", path, de->d_name);
        if (stat(file, &st) != 0) continue;
        snprintf(lines[n], sizeof lines[n], "%s %ld %ld %ld\n", de->d_name,
                 (long)st.st_mtime, (long)st.st_mtim.tv_nsec, (long)st.st_size);
        n++;
    }
    closedir(d);
    for (i = 0; i < n; i++) {
        for (j = i + 1; j < n; j++) {
            if (strcmp(lines[j], lines[i]) < 0) {
                char tmp[160];
                memcpy(tmp, lines[i], sizeof tmp);
                memcpy(lines[i], lines[j], sizeof tmp);
                memcpy(lines[j], tmp, sizeof tmp);
            }
        }
    }
    for (i = 0; i < n; i++) {
        size_t used = strlen(out);
        size_t add = strlen(lines[i]);
        if (used + add + 1 >= cap) break;
        memcpy(out + used, lines[i], add + 1);
    }
}

static void one_outcome(const char *dir, const char *url, const char *pw, be_link_result_t expect,
                        const char *screen) {
    be_link_result_t got = BE_LINK_NONE;
    char before[1024];
    char after[1024];
    snap_secrets(dir, before, sizeof before);
    CHECK(be_source_check_link(url, pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1);
    CHECK(got == expect);
    CHECK(strcmp(pf_source_outcome_screen((int)got), screen) == 0);
    if (expect != BE_LINK_SELFSIGNED)
        CHECK(strcmp(screen, "06t-synology-trust") != 0);
    CHECK(!secret_exists(dir));
    if (expect != BE_LINK_OK) {
        CHECK(be_source_add(url, pw) != BE_OK);
        CHECK(be_source_test_pw_clear() == 1);
    }
    snap_secrets(dir, after, sizeof after);
    CHECK(strcmp(before, after) == 0);
}

static void plant_sentinel(const char *dir) {
    char path[512];
    int fd;
    snprintf(path, sizeof path, "%s/secrets", dir);
    CHECK(mkdir(path, 0700) == 0 || errno == EEXIST);
    snprintf(path, sizeof path, "%s/secrets/sentinel", dir);
    fd = open(path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, "keep\n", 5) == 5);
        close(fd);
    }
}

static void test_outcomes(const char *dir) {
    plant_sentinel(dir);
    be_source_script_wifi(0);
    one_outcome(dir, pat_url("share1"), "", BE_LINK_NO_WIFI, "06w-no-wifi");
    be_source_script_wifi(1);
    one_outcome(dir, pat_url("share1"), "bad-password", BE_LINK_BAD_PASSWORD,
                "06aw-synology-wrong-password");
    one_outcome(dir, pat_url("needpw"), "", BE_LINK_BAD_PASSWORD, "06aw-synology-wrong-password");
    one_outcome(dir, pat_url("relaydown"), "", BE_LINK_RELAY, "06r-relay-down");
    one_outcome(dir, pat_url("badcert"), "", BE_LINK_CERT, "06f-certificate-invalid");
    one_outcome(dir, pat_url("expired"), "", BE_LINK_INVALID, "06x-link-expired");
    one_outcome(dir, pat_url("offline"), "", BE_LINK_UNREACHABLE, "06e-source-unreachable");
    be_source_script_result(BE_LINK_CLOCK);
    one_outcome(dir, pat_url("share1"), "album-pw", BE_LINK_CLOCK, "06tm-clock-closed");
    CHECK(strcmp(pf_source_outcome_screen(BE_LINK_CLOCK), "06e-source-unreachable") != 0);
    be_source_script_result(BE_LINK_NONE);
    one_outcome(dir, pat_url("notphoto"), "", BE_LINK_NOT_SHARE, "06av-synology-link-invalid");
    one_outcome(dir, "https://gofile.me/d/AbCdEf", "", BE_LINK_NOT_SHARE, "06av-synology-link-invalid");
    one_outcome(dir, "https://nas.synology.me/mo/sharing/AbCdEf", "", BE_LINK_UNSUPPORTED,
                "06av-synology-link-invalid");
    one_outcome(dir, pat_url("selfsign"), "album-pw", BE_LINK_SELFSIGNED, "06t-synology-trust");
    CHECK(strcmp(pf_source_outcome_screen(BE_LINK_SELFSIGNED), "06t-synology-trust") == 0);
    CHECK(strcmp(pf_source_outcome_screen(BE_LINK_SELFSIGNED), "06f-certificate-invalid") != 0);
    CHECK(!secret_exists(dir));
    one_outcome(dir, pat_url("share1"), "", BE_LINK_OK, "06s-synology-added");
    CHECK(!secret_exists(dir));
    CHECK(be_source_add(pat_url("share1"), "") == BE_OK);
}

static int read_mode(const char *path, char *buf, size_t cap, mode_t *mode) {
    struct stat st;
    FILE *f;
    size_t n;
    if (stat(path, &st) != 0) return -1;
    if (mode) *mode = st.st_mode & 0777;
    f = fopen(path, "rb");
    if (!f) return -1;
    n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (int)n;
}

static void test_secrets(const char *dir) {
    char path[512];
    char buf[512];
    char expect[512];
    char sentinel[32];
    mode_t mode = 0;
    be_source_t list[8];
    be_link_result_t got = BE_LINK_NONE;
    int n = 0;
    int saved;
    int fd;
    const char *ok = "https://share1.quickconnect.to/mo/sharing/Zq7nLm";
    const char *pw = "s3cret-phrase";
    const char *cabin = "https://cabin.quickconnect.to/mo/sharing/Zq7nLm";

    snprintf(path, sizeof path, "%s/secrets/synology.conf", dir);
    CHECK(read_mode(path, buf, sizeof buf, &mode) > 0);
    CHECK(mode == 0600);
    snprintf(expect, sizeof expect, "share_url=%s\npassword=\n", pat_url("share1"));
    CHECK(strcmp(buf, expect) == 0);
    {
        char secdir[512];
        snprintf(secdir, sizeof secdir, "%s/secrets", dir);
        CHECK(count_tmp(secdir) == 0);
    }

    CHECK(be_source_check_link(ok, pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1 && got == BE_LINK_OK);
    CHECK(be_source_add(ok, pw) == BE_OK);
    CHECK(read_mode(path, buf, sizeof buf, &mode) > 0);
    CHECK(mode == 0600);
    snprintf(expect, sizeof expect, "share_url=%s\npassword=%s\n", ok, pw);
    CHECK(strcmp(buf, expect) == 0);

    pf_config_debug_fail(1);
    CHECK(be_source_check_link(cabin, pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1);
    CHECK(be_source_add(cabin, pw) != BE_OK);
    pf_config_debug_fail(0);
    CHECK(read_mode(path, buf, sizeof buf, &mode) > 0);
    CHECK(strcmp(buf, expect) == 0);
    CHECK(mode == 0600);

    CHECK(chmod(path, 0644) == 0);
    memset(sentinel, 'Q', sizeof sentinel);
    CHECK(pf_share_secret_read("secrets/synology.conf", sentinel, sizeof sentinel, NULL) == -2);
    CHECK(sentinel[0] == 'Q');
    CHECK(be_source_check_link(cabin, "") == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1);
    CHECK(be_source_add(cabin, "") == BE_ERR);
    CHECK(read_mode(path, buf, sizeof buf, &mode) > 0);
    CHECK(mode == 0644);
    CHECK(strcmp(buf, expect) == 0);

    CHECK(be_source_add_synology("cabin", "viewer", "example-pass", "cabin.local") == BE_OK);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 2);
    CHECK(strcmp(pf_source_remove_screen(n), "07c-remove-confirm") == 0);
    CHECK(be_source_drop("share1", 0) == BE_OK);
    {
        struct stat st;
        CHECK(stat(path, &st) != 0);
    }
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(strcmp(pf_source_after_remove(n, 0), "05-sources") == 0);
    CHECK(strcmp(pf_source_after_remove(n, 1), "05s-settings-photo-sources") == 0);

    CHECK(be_source_check_link(ok, pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1);
    CHECK(be_source_add(ok, pw) == BE_OK);
    CHECK(be_source_drop("share1", 1) == BE_OK);
    {
        char kept[32];
        CHECK(pf_share_cache_read("share1", kept, sizeof kept) == 0);
        CHECK(strcmp(kept, "kept\n") == 0);
    }
    CHECK(be_source_check_link(ok, "") == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1);
    CHECK(be_source_add(ok, "") == BE_OK);
    CHECK(be_source_drop("share1", 0) == BE_OK);
    CHECK(pf_share_cache_read("share1", buf, sizeof buf) != 0);

    CHECK(be_sources_list(NULL, 0, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(strcmp(pf_source_remove_screen(n), "07l-remove-last-source") == 0);
    CHECK(be_source_drop("cabin", 0) == BE_OK);
    CHECK(be_sources_list(NULL, 0, &n) == BE_OK);
    CHECK(n == 0);
    CHECK(strcmp(pf_source_after_remove(n, 0), "05e-sources-empty") == 0);
    CHECK(strcmp(pf_source_after_remove(n, 1), "05e-sources-empty") == 0);

    saved = dup(2);
    fd = open("/tmp/pf1007-source-log", O_CREAT | O_TRUNC | O_WRONLY, 0600);
    CHECK(saved >= 0 && fd >= 0);
    if (saved >= 0 && fd >= 0) {
        char log[1024];
        int rd;
        fflush(stderr);
        dup2(fd, 2);
        be_source_check_link(ok, pw);
        be_source_check_poll(0, &got);
        fflush(stderr);
        dup2(saved, 2);
        close(fd);
        close(saved);
        rd = read_mode("/tmp/pf1007-source-log", log, sizeof log, NULL);
        CHECK(rd > 0);
        CHECK(strstr(log, pw) == NULL);
        CHECK(strstr(log, "Zq7nLm") == NULL);
        CHECK(strstr(log, "share1.quickconnect.to") != NULL);
        unlink("/tmp/pf1007-source-log");
    }

    be_source_script_delay(1000);
    CHECK(be_source_check_link(ok, "") == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 0);
    CHECK(be_source_check_poll(1000, &got) == 1);
    be_source_check_cancel();
    CHECK(be_source_check_poll(2000, &got) == 0);
    be_source_script_delay(0);
    pf_config_debug_fail(0);
}

static void test_pw_wiped(void) {
    be_link_result_t got = BE_LINK_NONE;
    const char *pw = "album-pw";
    const char *ids[] = {"badcert", "expired", "offline", "relaydown", "selfsign", "notphoto", NULL};
    int i;
    be_source_script_wifi(1);
    be_source_script_delay(0);
    for (i = 0; ids[i]; i++) {
        CHECK(be_source_check_link(pat_url(ids[i]), pw) == BE_OK);
        CHECK(be_source_check_poll(0, &got) == 1);
        CHECK(got != BE_LINK_OK);
        CHECK(be_source_test_pw_clear() == 1);
        CHECK(be_source_add(pat_url(ids[i]), pw) != BE_OK);
    }
    be_source_script_wifi(0);
    CHECK(be_source_check_link(pat_url("share1"), pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1);
    CHECK(got == BE_LINK_NO_WIFI);
    CHECK(be_source_test_pw_clear() == 1);
    CHECK(be_source_add(pat_url("share1"), pw) != BE_OK);
    be_source_script_wifi(1);
    CHECK(be_source_check_link(pat_url("share1"), "bad-password") == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1 && got == BE_LINK_BAD_PASSWORD);
    CHECK(be_source_test_pw_clear() == 1);
    CHECK(be_source_check_link("https://gofile.me/d/AbCdEf", pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1 && got != BE_LINK_OK);
    CHECK(be_source_test_pw_clear() == 1);

    be_source_script_delay(5000);
    CHECK(be_source_check_link(pat_url("share1"), pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 0);
    CHECK(be_source_test_pw_clear() == 0);
    be_source_check_cancel();
    CHECK(be_source_test_pw_clear() == 1);
    be_source_script_delay(0);

    CHECK(be_source_check_link(pat_url("share1"), pw) == BE_OK);
    CHECK(be_source_check_poll(0, &got) == 1 && got == BE_LINK_OK);
    CHECK(be_source_test_pw_clear() == 0);
    CHECK(be_source_add(pat_url("share1"), pw) == BE_OK);
    CHECK(be_source_test_pw_clear() == 1);
    CHECK(be_source_drop("share1", 0) == BE_OK);
}

/* Fails until a fresh config stops planting example-nas and a file that is
   only that seed is cleared. A different generation, keep, host, or an extra
   line must stay. */
static void test_no_default_nas(const char *parent) {
    char dir[512];
    char path[576];
    char buf[1024];
    be_source_t list[8];
    int n = -1;
    int len;
    const char *seed =
        "example-nas\tsynology\texample-nas\texample-nas.local\t0\t0\n";
    const char *gen1 =
        "example-nas\tsynology\texample-nas\texample-nas.local\t0\t1\n";
    const char *keep1 =
        "example-nas\tsynology\texample-nas\texample-nas.local\t1\t0\n";
    const char *other =
        "example-nas\tsynology\texample-nas\treal.local\t0\t0\n";
    const char *two =
        "example-nas\tsynology\texample-nas\texample-nas.local\t0\t0\n"
        "cabin\tsynology\tCabin\tcabin.local\t0\t1\n";
    const char *home = "home\tsynology\tHome\tnas.local\t1\t1\n";

    snprintf(dir, sizeof dir, "%s/nonas", parent);
    CHECK(mkdir(dir, 0755) == 0);
    CHECK(be_init(dir) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 0);
    snprintf(path, sizeof path, "%s/sources.txt", dir);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(len == 0);
    CHECK(strstr(buf, "example-nas") == NULL);

    CHECK(pf_config_write("sources.txt", seed, strlen(seed), 0) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 0);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(len == 0);
    CHECK(strstr(buf, "example-nas") == NULL);

    CHECK(pf_config_write("sources.txt", gen1, strlen(gen1), 0) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(strcmp(list[0].id, "example-nas") == 0);
    CHECK(strcmp(list[0].host, "example-nas.local") == 0);
    CHECK(list[0].generation == 1);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(len == (int)strlen(gen1));
    CHECK(strcmp(buf, gen1) == 0);

    CHECK(pf_config_write("sources.txt", keep1, strlen(keep1), 0) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(list[0].keep_photos == 1);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(strcmp(buf, keep1) == 0);

    CHECK(pf_config_write("sources.txt", other, strlen(other), 0) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(strcmp(list[0].host, "real.local") == 0);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(strcmp(buf, other) == 0);

    CHECK(pf_config_write("sources.txt", two, strlen(two), 0) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 2);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(strcmp(buf, two) == 0);

    CHECK(pf_config_write("sources.txt", home, strlen(home), 0) == 0);
    CHECK(be_init(dir) == 0);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(strcmp(list[0].id, "home") == 0);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(strcmp(buf, home) == 0);

    CHECK(pf_config_write("sources.txt", "", 0, 0) == 0);
    CHECK(be_source_add_synology("added", "viewer", "example-pass", NULL) == BE_OK);
    CHECK(be_sources_list(list, 8, &n) == BE_OK);
    CHECK(n == 1);
    CHECK(strcmp(list[0].id, "added") == 0);
    CHECK(list[0].host[0] == 0);
    len = read_mode(path, buf, sizeof buf, NULL);
    CHECK(len > 0);
    CHECK(strstr(buf, "example-nas.local") == NULL);

    pf_config_set_dir(parent);
}

void test_source(int *n, int *fail, const char *dir) {
    g_n = n;
    g_fail = fail;
    test_urls();
    test_keyboard();
    test_copy();
    CHECK(be_init(dir) == 0);
    test_outcomes(dir);
    test_secrets(dir);
    test_pw_wiped();
    test_no_default_nas(dir);
}
