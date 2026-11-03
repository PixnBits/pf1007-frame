#include "zone.h"

#include <stdint.h>
#include <string.h>

/* POSIX TZ, stored as seconds east of UTC (the opposite sign of the TZ
   offset). DST rules are the ones the settings list names:
   Europe/Berlin  CET-1CEST,M3.5.0/2,M10.5.0/3
   US zones       xxST<n>xxDT,M3.2.0,M11.1.0 at 02:00
   America/Phoenix and Pacific/Honolulu have no DST.
   America/Detroit uses the same US Eastern rule.
   Week is 1-4 or 5 for the last. Weekday 0 is Sunday.
   The transition time is local wall time before the jump. */

typedef struct {
    const char *name;
    int std_east;
    int dst_east;
    int has_dst;
    int start_mon, start_week, start_wday, start_sec;
    int end_mon, end_week, end_wday, end_sec;
} zone_rule;

static const zone_rule k_zones[] = {
    {"Europe/Berlin", 3600, 7200, 1, 3, 5, 0, 2 * 3600, 10, 5, 0, 3 * 3600},
    {"America/Los_Angeles", -8 * 3600, -7 * 3600, 1, 3, 2, 0, 2 * 3600, 11, 1, 0, 2 * 3600},
    {"America/New_York", -5 * 3600, -4 * 3600, 1, 3, 2, 0, 2 * 3600, 11, 1, 0, 2 * 3600},
    {"America/Chicago", -6 * 3600, -5 * 3600, 1, 3, 2, 0, 2 * 3600, 11, 1, 0, 2 * 3600},
    {"America/Denver", -7 * 3600, -6 * 3600, 1, 3, 2, 0, 2 * 3600, 11, 1, 0, 2 * 3600},
    {"America/Phoenix", -7 * 3600, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {"America/Anchorage", -9 * 3600, -8 * 3600, 1, 3, 2, 0, 2 * 3600, 11, 1, 0, 2 * 3600},
    {"Pacific/Honolulu", -10 * 3600, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {"America/Detroit", -5 * 3600, -4 * 3600, 1, 3, 2, 0, 2 * 3600, 11, 1, 0, 2 * 3600},
    {"Etc/UTC", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}
};

static int leap(int y) {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static int month_days(int y, int m) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && leap(y)) return 29;
    return d[m - 1];
}

/* Howard Hinnant civil_from_days / days_from_civil. y is the full year,
   m is 1-12. The result is seconds since 1970-01-01 00:00:00 UTC when the
   fields are themselves UTC. */
static int64_t civil_to_unix(int y, int m, int d, int hh, int mm, int ss) {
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
    return days * 86400 + (int64_t)hh * 3600 + (int64_t)mm * 60 + ss;
}

static void unix_to_civil(int64_t unix, int *y, int *m, int *d, int *hh, int *mm, int *ss,
                          int *wday) {
    int64_t days, rem, z, era, y0;
    unsigned doe, yoe, doy, mp, dd, mo;
    days = unix / 86400;
    rem = unix % 86400;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    *hh = (int)(rem / 3600);
    *mm = (int)((rem % 3600) / 60);
    *ss = (int)(rem % 60);
    {
        int64_t wd = (days + 4) % 7;
        if (wd < 0) wd += 7;
        *wday = (int)wd;
    }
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

static int wday_of(int y, int m, int d) {
    int yy, mm, dd, hh, mi, ss, wd;
    unix_to_civil(civil_to_unix(y, m, d, 0, 0, 0), &yy, &mm, &dd, &hh, &mi, &ss, &wd);
    return wd;
}

/* week 5 is the last weekday in the month. Returns the day of the month, or -1. */
static int nth_wday(int y, int month, int week, int wday) {
    int first, day, dim;
    if (month < 1 || month > 12 || week < 1 || week > 5 || wday < 0 || wday > 6) return -1;
    dim = month_days(y, month);
    if (dim < 1) return -1;
    first = wday_of(y, month, 1);
    day = 1 + (wday - first + 7) % 7;
    if (week == 5) {
        while (day + 7 <= dim) day += 7;
        return day;
    }
    day += (week - 1) * 7;
    if (day > dim) return -1;
    return day;
}

static int64_t transition_utc(int y, int month, int day, int sec, int east) {
    return civil_to_unix(y, month, day, sec / 3600, (sec / 60) % 60, sec % 60) - (int64_t)east;
}

/* Year is the UTC year. These rules do not put a transition on 1 January,
   so the UTC year and the local year of the transition are the same. */
static int in_dst(const zone_rule *z, int64_t utc) {
    int y, m, d, hh, mm, ss, wd, sd, ed;
    int64_t start_utc, end_utc;
    if (!z || !z->has_dst) return 0;
    unix_to_civil(utc, &y, &m, &d, &hh, &mm, &ss, &wd);
    if (y < 1970 || y > 2100) return 0;
    sd = nth_wday(y, z->start_mon, z->start_week, z->start_wday);
    ed = nth_wday(y, z->end_mon, z->end_week, z->end_wday);
    if (sd < 1 || ed < 1) return 0;
    start_utc = transition_utc(y, z->start_mon, sd, z->start_sec, z->std_east);
    end_utc = transition_utc(y, z->end_mon, ed, z->end_sec, z->dst_east);
    if (start_utc < end_utc) return utc >= start_utc && utc < end_utc;
    return utc >= start_utc || utc < end_utc;
}

static const zone_rule *find_zone(const char *zone) {
    size_t i;
    if (!zone || !zone[0]) return NULL;
    for (i = 0; i < sizeof k_zones / sizeof k_zones[0]; i++) {
        if (strcmp(zone, k_zones[i].name) == 0) return &k_zones[i];
    }
    return NULL;
}

int pf_zone_local(const char *zone, time_t utc, struct tm *out, int *utc_label) {
    const zone_rule *z;
    int64_t local;
    int y, m, d, hh, mm, ss, wd, off, dst;
    if (utc_label) *utc_label = 0;
    if (!out) return -1;
    memset(out, 0, sizeof *out);
    if (utc < 0) return -1;
    z = find_zone(zone);
    if (!z) {
        if (utc_label) *utc_label = 1;
        off = 0;
        dst = 0;
    } else {
        dst = in_dst(z, (int64_t)utc);
        off = dst ? z->dst_east : z->std_east;
    }
    local = (int64_t)utc + (int64_t)off;
    if (local < 0) return -1;
    unix_to_civil(local, &y, &m, &d, &hh, &mm, &ss, &wd);
    if (y < 1900 || m < 1 || m > 12) return -1;
    out->tm_year = y - 1900;
    out->tm_mon = m - 1;
    out->tm_mday = d;
    out->tm_hour = hh;
    out->tm_min = mm;
    out->tm_sec = ss;
    out->tm_wday = wd;
    out->tm_isdst = dst ? 1 : 0;
    return 0;
}

int pf_zone_count(void) { return (int)(sizeof k_zones / sizeof k_zones[0]); }

const char *pf_zone_name(int index) {
    if (index < 0 || index >= pf_zone_count()) return NULL;
    return k_zones[index].name;
}

int pf_zone_utc(const char *zone, const struct tm *local, time_t *out) {
    const zone_rule *z;
    int64_t civil, as_std, as_dst;
    int y, m, d, hh, mm, ss;
    if (!local || !out) return -1;
    y = local->tm_year + 1900;
    m = local->tm_mon + 1;
    d = local->tm_mday;
    hh = local->tm_hour;
    mm = local->tm_min;
    ss = local->tm_sec;
    if (m < 1 || m > 12 || d < 1 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 60)
        return -1;
    civil = civil_to_unix(y, m, d, hh, mm, ss);
    z = find_zone(zone);
    if (!z) {
        if (civil < 0) return -1;
        *out = (time_t)civil;
        return 0;
    }
    if (!z->has_dst) {
        int64_t utc = civil - (int64_t)z->std_east;
        if (utc < 0) return -1;
        *out = (time_t)utc;
        return 0;
    }
    as_std = civil - (int64_t)z->std_east;
    as_dst = civil - (int64_t)z->dst_east;
    /* 00:00, 07:00, and 19:00 are outside the US/EU fold (the jump is at 02:00). */
    if (as_dst >= 0 && in_dst(z, as_dst)) {
        *out = (time_t)as_dst;
        return 0;
    }
    if (as_std >= 0 && !in_dst(z, as_std)) {
        *out = (time_t)as_std;
        return 0;
    }
    if (as_dst >= 0) {
        *out = (time_t)as_dst;
        return 0;
    }
    if (as_std >= 0) {
        *out = (time_t)as_std;
        return 0;
    }
    return -1;
}
