#include "sun.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* NOAA Solar Calculator (ESRL spreadsheet, after Meeus). Zenith 90.833.
   Four iterations so declination and the equation of time are taken at
   the event. A missing crossing returns 0. Minutes may fall outside 0..1440. */

static const double PI = 3.14159265358979323846;
static const double ZENITH = 90.833;
static const double DAY_S = 86400.0;

static double rad(double deg) { return deg * PI / 180.0; }
static double deg(double r) { return r * 180.0 / PI; }

static double mod360(double x) {
    double r = fmod(x, 360.0);
    if (r < 0) r += 360.0;
    return r;
}

static int64_t civil_days(int y, int m, int d) {
    int64_t y0 = y;
    unsigned m0 = (unsigned)m;
    unsigned doy, doe, yoe;
    int64_t era, days;
    y0 -= m0 <= 2;
    era = (y0 >= 0 ? y0 : y0 - 399) / 400;
    yoe = (unsigned)(y0 - era * 400);
    doy = (153u * (m0 + (m0 > 2 ? -3u : 9u)) + 2u) / 5u + (unsigned)d - 1u;
    doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    days = era * 146097 + (int64_t)doe - 719468;
    return days;
}

static void days_to_ymd(int64_t days, int *y, int *m, int *d) {
    int64_t z, era, y0;
    unsigned doe, yoe, doy, mp, dd, mo;
    z = days + 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = (unsigned)(z - era * 146097);
    yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    y0 = (int64_t)yoe + era * 400;
    doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    mp = (5u * doy + 2u) / 153u;
    dd = doy - (153u * mp + 2u) / 5u + 1u;
    mo = mp < 10u ? mp + 3u : mp - 9u;
    y0 += (mo <= 2u);
    *y = (int)y0;
    *m = (int)mo;
    *d = (int)dd;
}

static void unix_to_ymd(int64_t unix_s, int *y, int *m, int *d) {
    int64_t days = unix_s / 86400;
    if (unix_s % 86400 < 0) days--;
    days_to_ymd(days, y, m, d);
}

/* 1 and *out_min set, or 0 when the sun does not cross that day. */
static int event_minutes(int y, int m, int d, double lat, double lon, int rising,
                         double *out_min) {
    int64_t days = civil_days(y, m, d);
    double jd0 = (double)days + 2440587.5;
    double t = 720.0 - 4.0 * lon;
    int i;
    for (i = 0; i < 4; i++) {
        double jc = (jd0 + t / 1440.0 - 2451545.0) / 36525.0;
        double L0 = mod360(280.46646 + jc * (36000.76983 + jc * 0.0003032));
        double M = 357.52911 + jc * (35999.05029 - 0.0001537 * jc);
        double e = 0.016708634 - jc * (0.000042037 + 0.0000001267 * jc);
        double Mr = rad(M);
        double C = sin(Mr) * (1.914602 - jc * (0.004817 + 0.000014 * jc)) +
                   sin(2.0 * Mr) * (0.019993 - 0.000101 * jc) +
                   sin(3.0 * Mr) * 0.000289;
        double om = rad(125.04 - 1934.136 * jc);
        double lam = L0 + C - 0.00569 - 0.00478 * sin(om);
        double eps = 23.0 +
                     (26.0 + (21.448 - jc * (46.815 + jc * (0.00059 - jc * 0.001813))) / 60.0) /
                         60.0 +
                     0.00256 * cos(om);
        double dec = asin(sin(rad(eps)) * sin(rad(lam)));
        double yv = tan(rad(eps / 2.0));
        double L0r = rad(L0);
        double eqt_rad;
        double c;
        double ha;
        yv = yv * yv;
        eqt_rad = yv * sin(2.0 * L0r) - 2.0 * e * sin(Mr) +
                  4.0 * e * yv * sin(Mr) * cos(2.0 * L0r) -
                  0.5 * yv * yv * sin(4.0 * L0r) - 1.25 * e * e * sin(2.0 * Mr);
        c = cos(rad(ZENITH)) / (cos(rad(lat)) * cos(dec)) - tan(rad(lat)) * tan(dec);
        if (fabs(c) > 1.0) return 0;
        ha = deg(acos(c));
        if (rising) t = 720.0 - 4.0 * (lon + ha) - 4.0 * deg(eqt_rad);
        else t = 720.0 - 4.0 * (lon - ha) - 4.0 * deg(eqt_rad);
    }
    if (out_min) *out_min = t;
    return 1;
}

/* 1 when the simplified noon altitude says the sun stays up. */
static int polar_noon_up(int y, int m, int d, double lat, double lon) {
    int64_t days = civil_days(y, m, d);
    double jd0 = (double)days + 2440587.5;
    double jc = (jd0 + (720.0 - 4.0 * lon) / 1440.0 - 2451545.0) / 36525.0;
    double L0 = mod360(280.46646 + jc * 36000.76983);
    double M = 357.52911 + jc * 35999.05029;
    double lam = L0 + 1.914602 * sin(rad(M)) + 0.019993 * sin(rad(2.0 * M));
    double dec = deg(asin(sin(rad(23.4393)) * sin(rad(lam))));
    return 90.0 - fabs(lat - dec) > -0.833;
}

typedef struct {
    int64_t utc;
    int night; /* 0 sunrise/day, 1 sunset/night */
} sun_ev;

static int ev_cmp(const void *a, const void *b) {
    const sun_ev *ea = (const sun_ev *)a;
    const sun_ev *eb = (const sun_ev *)b;
    if (ea->utc < eb->utc) return -1;
    if (ea->utc > eb->utc) return 1;
    return ea->night - eb->night;
}

static int64_t round_event(int64_t midnight, double t_min) {
    double mins = floor((t_min * 60.0 + 30.0) / 60.0);
    return midnight + (int64_t)mins * 60;
}

static int fill_local(const pf_sun_query *q, time_t utc, struct tm *out) {
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (q && q->to_local) return q->to_local(q->ud, utc, out);
    return -1;
}

static int civil_utc(const pf_sun_query *q, const struct tm *local, time_t *out) {
    if (!out || !local) return -1;
    if (q && q->to_utc) return q->to_utc(q->ud, local, out);
    return -1;
}

static void add_days(struct tm *t, int n) {
    int y, m, d;
    int64_t days;
    if (!t || n == 0) return;
    y = t->tm_year + 1900;
    m = t->tm_mon + 1;
    d = t->tm_mday;
    days = civil_days(y, m, d) + n;
    days_to_ymd(days, &y, &m, &d);
    t->tm_year = y - 1900;
    t->tm_mon = m - 1;
    t->tm_mday = d;
}

static void fmt_hm(int hh, int mm, int format_24, char *buf, size_t n) {
    if (hh < 0) hh = 0;
    if (mm < 0) mm = 0;
    hh %= 24;
    mm %= 60;
    if (format_24) {
        snprintf(buf, n, "%02d:%02d", hh, mm);
        return;
    }
    {
        const char *ap = hh >= 12 ? "PM" : "AM";
        int h = hh % 12;
        if (h == 0) h = 12;
        snprintf(buf, n, "%d:%02d %s", h, mm, ap);
    }
}

static void write_line(pf_sun_view *v) {
    char hm[16];
    const char *word;
    if (!v) return;
    v->line[0] = 0;
    v->line_on = 0;
    if (v->line_kind == PF_SUN_LINE_OFF) return;
    if (v->line_kind == PF_SUN_LINE_ROOM) {
        snprintf(v->line, sizeof v->line, "Follows the light in the room");
        v->line_on = 1;
        return;
    }
    if (v->line_kind == PF_SUN_LINE_WAIT) {
        snprintf(v->line, sizeof v->line, "Waits for the clock to be set");
        v->line_on = 1;
        return;
    }
    word = v->next_night ? "Night" : "Day";
    fmt_hm(v->hh, v->mm, v->format_24, hm, sizeof hm);
    if (v->line_kind == PF_SUN_LINE_SUN) {
        snprintf(v->line, sizeof v->line, "%s at %s \xc2\xb7 %s", word, hm, v->place);
    } else if (v->line_kind == PF_SUN_LINE_FIXED_UTC) {
        snprintf(v->line, sizeof v->line, "%s at %s \xc2\xb7 fixed time for UTC", word, hm);
    } else if (v->line_kind == PF_SUN_LINE_NO_SUNSET) {
        snprintf(v->line, sizeof v->line, "%s at %s \xc2\xb7 fixed, no sunset now", word, hm);
    } else if (v->line_kind == PF_SUN_LINE_NO_SUNRISE) {
        snprintf(v->line, sizeof v->line, "%s at %s \xc2\xb7 fixed, no sunrise now", word, hm);
    }
    v->line_on = v->line[0] ? 1 : 0;
}

void pf_sun_reformat(pf_sun_view *v, int format_24) {
    if (!v) return;
    v->format_24 = format_24 ? 1 : 0;
    write_line(v);
}

static void set_fixed_clock(pf_sun_view *v, int day) {
    v->night = day ? 0 : 1;
    v->next_night = day ? 1 : 0;
    v->hh = day ? 19 : 7;
    v->mm = 0;
    v->armed = 1;
}

static int schedule_fixed(const pf_sun_query *q, pf_sun_view *v, struct tm *loc, int day) {
    struct tm when;
    time_t utc = 0;
    when = *loc;
    when.tm_hour = day ? 19 : 7;
    when.tm_min = 0;
    when.tm_sec = 0;
    if (!day && loc->tm_hour >= 19) add_days(&when, 1);
    set_fixed_clock(v, day);
    if (civil_utc(q, &when, &utc) != 0) {
        v->armed = 0;
        return -1;
    }
    v->switch_utc = utc;
    return 0;
}

static void schedule_midnight(const pf_sun_query *q, pf_sun_view *v, const struct tm *loc) {
    struct tm mid;
    time_t utc = 0;
    mid = *loc;
    mid.tm_hour = 0;
    mid.tm_min = 0;
    mid.tm_sec = 0;
    add_days(&mid, 1);
    if (civil_utc(q, &mid, &utc) != 0) {
        v->have_midnight = 0;
        return;
    }
    v->midnight_utc = utc;
    v->have_midnight = 1;
}

static void view_fixed(const pf_sun_query *q, pf_sun_view *v, int utc_copy, int polar_day) {
    struct tm loc;
    int day;
    memset(&loc, 0, sizeof loc);
    if (fill_local(q, q->now, &loc) != 0) {
        /* No conversion: treat the instant as UTC civil time. */
        int y, m, d, hh, mm, ss;
        int64_t u = (int64_t)q->now;
        int64_t days, rem;
        if (u < 0) u = 0;
        days = u / 86400;
        rem = u % 86400;
        hh = (int)(rem / 3600);
        mm = (int)((rem % 3600) / 60);
        ss = (int)(rem % 60);
        unix_to_ymd(u, &y, &m, &d);
        loc.tm_year = y - 1900;
        loc.tm_mon = m - 1;
        loc.tm_mday = d;
        loc.tm_hour = hh;
        loc.tm_min = mm;
        loc.tm_sec = ss;
        (void)days;
    }
    day = loc.tm_hour >= 7 && loc.tm_hour < 19;
    schedule_fixed(q, v, &loc, day);
    schedule_midnight(q, v, &loc);
    if (utc_copy) v->line_kind = PF_SUN_LINE_FIXED_UTC;
    else if (polar_day) v->line_kind = PF_SUN_LINE_NO_SUNSET;
    else v->line_kind = PF_SUN_LINE_NO_SUNRISE;
}

static void view_sun(const pf_sun_query *q, pf_sun_view *v) {
    sun_ev ev[8];
    int n = 0;
    int y, m, d, k;
    int past_i = -1;
    int next_i = -1;
    int64_t now = (int64_t)q->now;
    unix_to_ymd(now, &y, &m, &d);
    for (k = -1; k <= 2; k++) {
        int yy, mm, dd;
        int64_t base_days = civil_days(y, m, d) + k;
        int64_t midnight;
        int rising;
        days_to_ymd(base_days, &yy, &mm, &dd);
        midnight = base_days * 86400;
        for (rising = 1; rising >= 0; rising--) {
            double tmin = 0;
            if (!event_minutes(yy, mm, dd, q->lat, q->lon, rising, &tmin)) continue;
            if (n < 8) {
                ev[n].utc = round_event(midnight, tmin);
                ev[n].night = rising ? 0 : 1;
                n++;
            }
        }
    }
    if (n > 1) qsort(ev, (size_t)n, sizeof ev[0], ev_cmp);
    for (k = 0; k < n; k++) {
        int64_t dt = now - ev[k].utc;
        if (ev[k].utc <= now && dt >= 0 && (double)dt <= DAY_S) past_i = k;
        if (next_i < 0 && ev[k].utc > now && (double)(ev[k].utc - now) <= DAY_S) next_i = k;
    }
    if (past_i >= 0 && next_i >= 0) {
        struct tm loc;
        v->night = ev[past_i].night ? 1 : 0;
        v->next_night = ev[next_i].night ? 1 : 0;
        v->switch_utc = (time_t)ev[next_i].utc;
        v->armed = 1;
        v->hh = 0;
        v->mm = 0;
        memset(&loc, 0, sizeof loc);
        if (fill_local(q, v->switch_utc, &loc) == 0) {
            v->hh = loc.tm_hour;
            v->mm = loc.tm_min;
        }
        v->line_kind = PF_SUN_LINE_SUN;
        memset(&loc, 0, sizeof loc);
        if (fill_local(q, q->now, &loc) == 0) schedule_midnight(q, v, &loc);
        return;
    }
    {
        int polar = 0;
        double rise = 0, set = 0;
        int have_r = event_minutes(y, m, d, q->lat, q->lon, 1, &rise);
        int have_s = event_minutes(y, m, d, q->lat, q->lon, 0, &set);
        if (!(have_r && have_s)) polar = polar_noon_up(y, m, d, q->lat, q->lon);
        (void)rise;
        (void)set;
        view_fixed(q, v, 0, polar);
    }
}

void pf_sun_compute(const pf_sun_query *q, pf_sun_view *out) {
    pf_sun_view v;
    int theme;
    memset(&v, 0, sizeof v);
    if (!out) return;
    if (!q) {
        *out = v;
        return;
    }
    theme = q->theme;
    v.format_24 = q->format_24 ? 1 : 0;
    if (q->city && q->city[0]) snprintf(v.place, sizeof v.place, "%s", q->city);
    if (theme != 3) {
        v.night = theme == 1 ? 0 : 1;
        v.armed = 0;
        if (theme == 0) v.line_kind = PF_SUN_LINE_ROOM;
        write_line(&v);
        *out = v;
        return;
    }
    if (!q->trusted) {
        /* No sun math and no deadline until the clock is trusted. */
        if (q->sensor_valid) v.night = q->sensor_night ? 1 : 0;
        else v.night = 0;
        v.armed = 0;
        v.line_kind = PF_SUN_LINE_WAIT;
        write_line(&v);
        *out = v;
        return;
    }
    if (!q->have_place || q->kind_none) view_fixed(q, &v, 1, 0);
    else view_sun(q, &v);
    write_line(&v);
    *out = v;
}

int pf_sun_should_recompute(const pf_sun_watch *w, time_t wall, int64_t mono_ms,
                            const char *zone, int trusted, int resume) {
    long long delta;
    if (!w || !w->inited) return 1;
    if ((trusted ? 1 : 0) != (w->trusted ? 1 : 0)) return 1;
    if (!zone) zone = "";
    if (strcmp(w->zone, zone) != 0) return 1;
    if (resume) return 1;
    if (w->have_midnight && wall >= w->midnight_utc) return 1;
    delta = (long long)wall -
            ((long long)w->wall_base + (long long)(mono_ms - w->mono_base_ms) / 1000);
    if (delta < 0) delta = -delta;
    if (delta > 300) return 1;
    return 0;
}

void pf_sun_watch_commit(pf_sun_watch *w, time_t wall, int64_t mono_ms,
                         const char *zone, int trusted, time_t midnight_utc,
                         int have_midnight) {
    if (!w) return;
    w->inited = 1;
    w->trusted = trusted ? 1 : 0;
    snprintf(w->zone, sizeof w->zone, "%s", zone ? zone : "");
    w->wall_base = wall;
    w->mono_base_ms = mono_ms;
    w->midnight_utc = midnight_utc;
    w->have_midnight = have_midnight ? 1 : 0;
}

int pf_sun_apply_ok(int where, int idle_ms, int screen_off, int at_render, int manual) {
    if (manual) return 1;
    if (screen_off) return at_render ? 1 : 0;
    if (where == PF_SUN_WHERE_SETUP || where == PF_SUN_WHERE_SETTINGS)
        return idle_ms >= 30000;
    return 1;
}
