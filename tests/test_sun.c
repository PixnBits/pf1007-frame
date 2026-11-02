#define _GNU_SOURCE
/* Sunrise vectors, the embedded zone table, and prefs that must not be rewritten. */
#include "sun.h"
#include "tz_places.h"
#include "zone.h"
#include "store.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static int parse_utc(const char *s, time_t *out) {
    int y, mo, d, hh, mm, ss = 0;
    struct tm t;
    int n;
    if (!s || !out) return -1;
    n = sscanf(s, "%d-%d-%dT%d:%d:%dZ", &y, &mo, &d, &hh, &mm, &ss);
    if (n < 5) {
        ss = 0;
        n = sscanf(s, "%d-%d-%dT%d:%dZ", &y, &mo, &d, &hh, &mm);
        if (n != 5) return -1;
    }
    memset(&t, 0, sizeof t);
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = hh;
    t.tm_min = mm;
    t.tm_sec = ss;
    *out = timegm(&t);
    return 0;
}

static int parse_civil(const char *s, struct tm *out) {
    int y, mo, d, hh, mm;
    if (!s || !out || !s[0]) return -1;
    if (sscanf(s, "%d-%d-%d %d:%d", &y, &mo, &d, &hh, &mm) != 5) return -1;
    memset(out, 0, sizeof *out);
    out->tm_year = y - 1900;
    out->tm_mon = mo - 1;
    out->tm_mday = d;
    out->tm_hour = hh;
    out->tm_min = mm;
    return 0;
}

/* Split one CSV line in place. Quoted fields may contain commas. */
static int csv_fields(char *line, char **f, int cap) {
    int n = 0;
    char *p = line;
    if (!line) return 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == 0) return 0;
    while (n < cap) {
        if (*p == '"') {
            char *w = p + 1;
            char *r = w;
            f[n++] = w;
            p++;
            while (*p) {
                if (*p == '"') {
                    if (p[1] == '"') {
                        *r++ = '"';
                        p += 2;
                        continue;
                    }
                    *r = 0;
                    p++;
                    if (*p == ',') p++;
                    break;
                }
                *r++ = *p++;
            }
            if (n > 0 && r > w) {
                /* r walked only when quotes collapsed. Uncollapsed path
                   leaves the terminator at the closing quote. */
            }
            if (!*p) break;
        } else {
            f[n++] = p;
            while (*p && *p != ',') p++;
            if (*p == ',') {
                *p = 0;
                p++;
            } else break;
        }
    }
    return n;
}

typedef struct {
    int east;
} east_ud;

static int east_local(void *ud, time_t utc, struct tm *out) {
    east_ud *e = ud;
    time_t t = utc + (e ? e->east : 0);
    return gmtime_r(&t, out) ? 0 : -1;
}

static int east_utc(void *ud, const struct tm *local, time_t *utc) {
    east_ud *e = ud;
    struct tm c;
    time_t u;
    if (!local || !utc) return -1;
    c = *local;
    u = timegm(&c);
    *utc = u - (e ? e->east : 0);
    return 0;
}

static int zone_local(void *ud, time_t utc, struct tm *out) {
    return pf_zone_local(ud ? (const char *)ud : "", utc, out, NULL);
}

static int zone_utc(void *ud, const struct tm *local, time_t *utc) {
    return pf_zone_utc(ud ? (const char *)ud : "", local, utc);
}

static int fixed_east(const char *tz, int *east) {
    if (!tz || !east) return 0;
    if (strcmp(tz, "Australia/Sydney") == 0) { *east = 11 * 3600; return 1; }
    if (strcmp(tz, "Atlantic/Reykjavik") == 0) { *east = 0; return 1; }
    if (strcmp(tz, "Arctic/Longyearbyen") == 0) { *east = 2 * 3600; return 1; }
    if (strcmp(tz, "Antarctica/McMurdo") == 0) { *east = 12 * 3600; return 1; }
    return 0;
}

static void fill_place(pf_sun_query *q, const char *tz) {
    const pf_tz_place *p = pf_tz_lookup(tz);
    q->have_place = p ? 1 : 0;
    q->kind_none = (p && p->kind_none) ? 1 : 0;
    if (!p) return;
    q->lat = p->lat;
    q->lon = p->lon;
    q->city = p->city;
}

static void test_vectors(void) {
    FILE *f = fopen("tests/fixtures/sun-test-vectors.csv", "r");
    char line[512];
    int rows = 0;
    int header = 1;
    if (!f) {
        CHECK(0);
        return;
    }
    while (fgets(line, sizeof line, f)) {
        char *fields[12];
        int n, utc_label = 0;
        time_t now = 0;
        struct tm probe;
        pf_sun_query q;
        pf_sun_view v;
        east_ud east;
        char *tz, *now_s, *palette, *next_s, *mode, *sub12, *sub24;
        int use_fixed = 0;
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = 0;
        if (!line[0] || line[0] == '#') continue;
        n = csv_fields(line, fields, 12);
        if (header) {
            header = 0;
            CHECK(n >= 8);
            continue;
        }
        CHECK(n >= 8);
        if (n < 8) continue;
        tz = fields[0];
        now_s = fields[1];
        palette = fields[3];
        next_s = fields[4];
        mode = fields[5];
        sub12 = fields[6];
        sub24 = fields[7];
        CHECK(parse_utc(now_s, &now) == 0);
        memset(&q, 0, sizeof q);
        q.theme = 3;
        q.now = now;
        q.format_24 = 0;
        fill_place(&q, tz);
        memset(&probe, 0, sizeof probe);
        /* Waiting never converts time. A pre-epoch local instant (Phoenix
           at 1970-01-01T00:05Z) makes pf_zone_local fail even for a known zone. */
        if (strcmp(mode, "waiting") != 0 &&
            pf_zone_local(tz, now >= 0 ? now : 0, &probe, &utc_label) == 0 && !utc_label) {
            q.to_local = zone_local;
            q.to_utc = zone_utc;
            q.ud = tz;
        } else if (strcmp(mode, "waiting") != 0) {
            CHECK(fixed_east(tz, &east.east));
            use_fixed = 1;
            q.to_local = east_local;
            q.to_utc = east_utc;
            q.ud = &east;
        }
        if (strcmp(mode, "waiting") == 0) {
            q.trusted = 0;
            q.sensor_valid = 0;
            pf_sun_compute(&q, &v);
            CHECK(v.night == 0);
            CHECK(v.armed == 0);
            CHECK(v.line_on == 1);
            CHECK(strcmp(v.line, sub12) == 0);
            CHECK(strcmp(v.line, "Waits for the clock to be set") == 0);
            pf_sun_reformat(&v, 1);
            CHECK(strcmp(v.line, sub24) == 0);
            q.sensor_valid = 1;
            q.sensor_night = 1;
            pf_sun_compute(&q, &v);
            CHECK(v.night == 1);
            CHECK(v.armed == 0);
            CHECK(strcmp(v.line, "Waits for the clock to be set") == 0);
        } else {
            long long delta;
            struct tm civil;
            time_t expect = 0;
            q.trusted = 1;
            pf_sun_compute(&q, &v);
            if (strcmp(palette, "day") == 0) CHECK(v.night == 0);
            else if (strcmp(palette, "night") == 0) CHECK(v.night == 1);
            else CHECK(0);
            CHECK(v.armed == 1);
            CHECK(strcmp(v.line, sub12) == 0);
            CHECK(parse_civil(next_s, &civil) == 0);
            if (use_fixed) CHECK(east_utc(&east, &civil, &expect) == 0);
            else CHECK(zone_utc(tz, &civil, &expect) == 0);
            delta = (long long)v.switch_utc - (long long)expect;
            if (delta < 0) delta = -delta;
            CHECK(delta <= 60);
            pf_sun_reformat(&v, 1);
            CHECK(strcmp(v.line, sub24) == 0);
            CHECK(v.armed == 1);
        }
        rows++;
        (void)use_fixed;
    }
    fclose(f);
    CHECK(rows == 16);
}

static void test_untrusted_sunset(void) {
    const pf_tz_place *p = pf_tz_lookup("America/Phoenix");
    pf_sun_query q;
    pf_sun_view v;
    time_t now = 0;
    CHECK(p != NULL);
    CHECK(parse_utc("2026-10-19T00:51Z", &now) == 0);
    memset(&q, 0, sizeof q);
    q.theme = 3;
    q.trusted = 0;
    q.have_place = 1;
    q.lat = p->lat;
    q.lon = p->lon;
    q.city = p->city;
    q.now = now;
    q.to_local = zone_local;
    q.to_utc = zone_utc;
    q.ud = (void *)"America/Phoenix";
    pf_sun_compute(&q, &v);
    CHECK(v.night == 0);
    CHECK(v.armed == 0);
    CHECK(strcmp(v.line, "Waits for the clock to be set") == 0);
}

static int near(double a, double b) {
    double d = a - b;
    if (d < 0) d = -d;
    return d < 0.00006;
}

static void test_table(void) {
    FILE *f = fopen("data/tz-locations.csv", "r");
    char line[512];
    int rows = 0;
    int header = 1;
    int i;
    const pf_tz_place *utc, *miss;
    pf_sun_query q;
    pf_sun_view v;
    time_t now = 0;
    CHECK(f != NULL);
    if (!f) return;
    CHECK(pf_tz_count() == 419);
    while (fgets(line, sizeof line, f)) {
        char *fields[8];
        int n;
        const pf_tz_place *p;
        double lat = 0, lon = 0;
        int none;
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = 0;
        if (!line[0] || line[0] == '#') continue;
        n = csv_fields(line, fields, 8);
        if (header) {
            header = 0;
            continue;
        }
        CHECK(n >= 5);
        if (n < 5) continue;
        none = strcmp(fields[4], "none") == 0;
        if (!none) {
            lat = atof(fields[2]);
            lon = atof(fields[3]);
        }
        p = pf_tz_lookup(fields[0]);
        CHECK(p != NULL);
        if (!p) continue;
        CHECK(strcmp(p->tz, fields[0]) == 0);
        CHECK(strcmp(p->city, fields[1]) == 0);
        CHECK(near(p->lat, lat));
        CHECK(near(p->lon, lon));
        CHECK(p->kind_none == none);
        rows++;
    }
    fclose(f);
    CHECK(rows == 419);
    CHECK(pf_zone_count() == 10);
    for (i = 0; i < pf_zone_count(); i++) {
        const char *name = pf_zone_name(i);
        CHECK(name != NULL);
        CHECK(pf_tz_lookup(name) != NULL);
    }
    utc = pf_tz_lookup("Etc/UTC");
    CHECK(utc != NULL && utc->kind_none == 1);
    miss = pf_tz_lookup("No/Such");
    CHECK(miss == NULL);
    CHECK(parse_utc("2026-10-18T12:00Z", &now) == 0);
    memset(&q, 0, sizeof q);
    q.theme = 3;
    q.trusted = 1;
    q.have_place = 0;
    q.now = now;
    q.format_24 = 0;
    q.to_local = zone_local;
    q.to_utc = zone_utc;
    q.ud = (void *)"Etc/UTC";
    pf_sun_compute(&q, &v);
    CHECK(v.night == 0);
    CHECK(strcmp(v.line, "Night at 7:00 PM · fixed time for UTC") == 0);
    q.kind_none = 1;
    q.have_place = 1;
    q.city = "UTC";
    pf_sun_compute(&q, &v);
    CHECK(strcmp(v.line, "Night at 7:00 PM · fixed time for UTC") == 0);
}

static int read_file(const char *path, char *buf, size_t cap, size_t *n) {
    FILE *f = fopen(path, "rb");
    size_t got;
    if (!f || !buf || cap < 2) return -1;
    got = fread(buf, 1, cap - 1, f);
    fclose(f);
    if (got >= cap - 1) return -1;
    buf[got] = 0;
    if (n) *n = got;
    return 0;
}

static int write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    size_t n, off = 0;
    if (!f || !text) return -1;
    n = strlen(text);
    while (off < n) {
        size_t w = fwrite(text + off, 1, n - off, f);
        if (w == 0) {
            fclose(f);
            return -1;
        }
        off += w;
    }
    if (fclose(f) != 0) return -1;
    return 0;
}

static void test_prefs_bytes(void) {
    char saved[512];
    char dir[384];
    char path[512];
    char before[1024], after[1024];
    size_t nb = 0, na = 0;
    be_prefs_t prefs;
    const char *with0 =
        "interval_s=60\nshuffle=1\nsleep_scheduled=1\n"
        "sleep_off_min=1320\nsleep_on_min=420\ndark_off=1\n"
        "brightness=0\ntheme=0\nsetup_done=0\ncaptions=1\n";
    const char *missing =
        "interval_s=60\nshuffle=1\nsleep_scheduled=1\n"
        "sleep_off_min=1320\nsleep_on_min=420\ndark_off=1\n"
        "brightness=0\nsetup_done=0\ncaptions=1\n";
    const char *bad =
        "interval_s=60\nshuffle=1\nsleep_scheduled=1\n"
        "sleep_off_min=1320\nsleep_on_min=420\ndark_off=1\n"
        "brightness=0\ntheme=9\nsetup_done=0\ncaptions=1\n";
    snprintf(saved, sizeof saved, "%s", pf_config_dir() ? pf_config_dir() : "");
    if (pf_tmp_template(dir, sizeof dir, "pf1007-sun-XXXXXX") != 0) dir[0] = 0;
    if (!dir[0] || !mkdtemp(dir)) {
        CHECK(0);
        return;
    }
    pf_config_set_dir(dir);
    snprintf(path, sizeof path, "%s/prefs.txt", dir);
    CHECK(write_file(path, with0) == 0);
    CHECK(read_file(path, before, sizeof before, &nb) == 0);
    CHECK(pf_store_prefs_get(&prefs) == 0);
    CHECK(prefs.theme == 0);
    CHECK(read_file(path, after, sizeof after, &na) == 0);
    CHECK(na == nb && memcmp(before, after, nb) == 0);

    CHECK(write_file(path, missing) == 0);
    CHECK(read_file(path, before, sizeof before, &nb) == 0);
    CHECK(pf_store_prefs_get(&prefs) == 0);
    CHECK(prefs.theme == 0);
    CHECK(read_file(path, after, sizeof after, &na) == 0);
    CHECK(na == nb && memcmp(before, after, nb) == 0);

    CHECK(write_file(path, bad) == 0);
    CHECK(read_file(path, before, sizeof before, &nb) == 0);
    CHECK(pf_store_prefs_get(&prefs) == 0);
    CHECK(prefs.theme == 0);
    CHECK(read_file(path, after, sizeof after, &na) == 0);
    CHECK(na == nb && memcmp(before, after, nb) == 0);
    if (saved[0]) pf_config_set_dir(saved);
}

static void test_watch(void) {
    pf_sun_watch w;
    memset(&w, 0, sizeof w);
    CHECK(pf_sun_should_recompute(&w, 1000, 0, "Europe/Berlin", 1, 0) == 1);
    pf_sun_watch_commit(&w, 1000, 5000, "Europe/Berlin", 1, 0, 0);
    CHECK(pf_sun_should_recompute(&w, 1000, 5000, "Europe/Berlin", 1, 0) == 0);
    CHECK(pf_sun_should_recompute(&w, 1300, 5000, "Europe/Berlin", 1, 0) == 0);
    CHECK(pf_sun_should_recompute(&w, 1301, 5000, "Europe/Berlin", 1, 0) == 1);
    CHECK(pf_sun_should_recompute(&w, 1000, 5000, "Europe/Berlin", 0, 0) == 1);
    CHECK(pf_sun_should_recompute(&w, 1000, 5000, "America/Phoenix", 1, 0) == 1);
    pf_sun_watch_commit(&w, 1000, 5000, "Europe/Berlin", 1, 2000, 1);
    /* Mono tracks the wall so this is midnight, not a >5 min step. */
    CHECK(pf_sun_should_recompute(&w, 1999, 5000 + (int64_t)999 * 1000, "Europe/Berlin", 1, 0) == 0);
    CHECK(pf_sun_should_recompute(&w, 2000, 5000 + (int64_t)1000 * 1000, "Europe/Berlin", 1, 0) == 1);
    CHECK(pf_sun_should_recompute(&w, 1500, 5000, "Europe/Berlin", 1, 1) == 1);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SETTINGS, 0, 0, 0, 1) == 1);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SETTINGS, 29999, 0, 0, 0) == 0);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SETUP, 29999, 0, 0, 0) == 0);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SETTINGS, 30000, 0, 0, 0) == 1);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SLIDE, 0, 0, 0, 0) == 1);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SLIDE, 0, 1, 0, 0) == 0);
    CHECK(pf_sun_apply_ok(PF_SUN_WHERE_SETTINGS, 0, 1, 1, 0) == 1);
}

void test_sun(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_vectors();
    test_untrusted_sunset();
    test_table();
    test_prefs_bytes();
    test_watch();
}
