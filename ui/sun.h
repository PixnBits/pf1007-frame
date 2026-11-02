#ifndef PF_SUN_H
#define PF_SUN_H

#include <stdint.h>
#include <time.h>

/* Sunrise/sunset palette. No LVGL. The caller supplies local time. */

enum {
    PF_SUN_WHERE_SLIDE = 0,
    PF_SUN_WHERE_SETUP = 1,
    PF_SUN_WHERE_SETTINGS = 2
};

enum {
    PF_SUN_LINE_OFF = 0,
    PF_SUN_LINE_ROOM = 1,
    PF_SUN_LINE_WAIT = 2,
    PF_SUN_LINE_SUN = 3,
    PF_SUN_LINE_FIXED_UTC = 4,
    PF_SUN_LINE_NO_SUNSET = 5,
    PF_SUN_LINE_NO_SUNRISE = 6
};

/* 0 on success. utc < 0 may fail. out is local civil time. */
typedef int (*pf_sun_to_local_fn)(void *ud, time_t utc, struct tm *out);
/* 0 on success. local is civil time in that zone. */
typedef int (*pf_sun_to_utc_fn)(void *ud, const struct tm *local, time_t *utc);

typedef struct {
    int theme; /* 0 Room, 1 Day, 2 Night, 3 Auto */
    int trusted;
    int sensor_valid;
    int sensor_night;
    int have_place;
    int kind_none;
    double lat;
    double lon;
    const char *city;
    time_t now;
    int format_24;
    pf_sun_to_local_fn to_local;
    pf_sun_to_utc_fn to_utc;
    void *ud;
} pf_sun_query;

typedef struct {
    int night; /* palette: 1 night, 0 day */
    int armed;
    time_t switch_utc;
    time_t midnight_utc;
    int have_midnight;
    int line_kind;
    int line_on;
    int next_night;
    int hh;
    int mm;
    int format_24;
    char place[64];
    char line[160];
} pf_sun_view;

typedef struct {
    int inited;
    int trusted;
    char zone[80];
    time_t wall_base;
    int64_t mono_base_ms;
    time_t midnight_utc;
    int have_midnight;
} pf_sun_watch;

void pf_sun_compute(const pf_sun_query *q, pf_sun_view *out);
void pf_sun_reformat(pf_sun_view *v, int format_24);

/* Does not modify w. resume is a screen wake, not a clock step. */
int pf_sun_should_recompute(const pf_sun_watch *w, time_t wall, int64_t mono_ms,
                            const char *zone, int trusted, int resume);
void pf_sun_watch_commit(pf_sun_watch *w, time_t wall, int64_t mono_ms,
                         const char *zone, int trusted, time_t midnight_utc,
                         int have_midnight);

/* manual always. Screen off only while painting. Setup and Settings after
   idle_ms of no touch. The slideshow applies immediately. */
int pf_sun_apply_ok(int where, int idle_ms, int screen_off, int at_render,
                    int manual);

#endif
