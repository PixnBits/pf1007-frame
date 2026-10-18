#include "slide.h"

#include "exif.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PF_HIST = 50, PF_SLIDE_MAX = 256, PF_LOG_MAX = 32 };

typedef struct {
    int bad;
    int retired;
    int sample;
    char file[96];
    char album[64];
    char when[32];
    char land[512];
    char port[512];
} pf_photo_t;

struct pf_slide {
    int n;
    int index;
    int back;
    int hist[PF_HIST];
    int hist_n;
    int hist_i;
    int portrait;
    int recode;
    int instant;
    int64_t bar_until;
    int contact;
    int bar_at_down;
    int64_t last_zone_ms;
    int pending_id;
    int pending_dir;
    int pending_origin;
    int pending_back0;
    int pending_land_back;
    int64_t pending_since;
    int paused;
    int interval_s;
    int interval_ms;
    int64_t next_auto;
    int captions;
    int64_t caption_until;
    int cache_prev;
    int cache_next;
    int64_t fail_t[16];
    int nfail;
    int chip_armed;
    int64_t chip_shown_at;
    int64_t chip_until;
    int sample_armed;
    int sample_wait_present;
    int64_t sample_shown_at;
    int64_t sample_until;
    int64_t wifi_lost_at;
    int sync_ok;
    pf_photo_t photo[PF_SLIDE_MAX];
    pf_slide_log_t log[PF_LOG_MAX];
    int nlog;
};

static int hist_id(const pf_slide_t *s, int back) {
    int i;
    if (back <= 0) return s->index;
    i = s->hist_i - back;
    while (i < 0) i += PF_HIST;
    return s->hist[i % PF_HIST];
}

static void push_hist(pf_slide_t *s, int id) {
    s->hist[s->hist_i] = id;
    s->hist_i = (s->hist_i + 1) % PF_HIST;
    if (s->hist_n < PF_HIST) s->hist_n++;
}

static int shown_id(const pf_slide_t *s) { return hist_id(s, s->back); }

int pf_caption_ms(int interval_s, int mode) {
    if (mode <= 0) return 0;
    if (mode == 2) return -1;
    if (interval_s == 10) return (interval_s - 2) * 1000;
    return 8000;
}

pf_slide_t *pf_slide_new(int n) {
    pf_slide_t *s;
    int i;
    if (n < 0) n = 0;
    if (n > PF_SLIDE_MAX) n = PF_SLIDE_MAX;
    s = (pf_slide_t *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->n = n;
    s->pending_id = -1;
    s->cache_prev = -1;
    s->cache_next = -1;
    s->last_zone_ms = -1000000000;
    s->wifi_lost_at = -1;
    s->chip_shown_at = -1;
    s->sample_shown_at = -1;
    s->sync_ok = 1;
    s->interval_s = 60;
    s->interval_ms = 60000;
    /* 0 is unarmed. An absolute 60000 is already past on CLOCK_MONOTONIC
       after a minute of uptime, so the first tick would skip a photo and
       leave a deadline of 0, which spins the timerfd. */
    s->next_auto = 0;
    s->captions = 1;
    for (i = 0; i < n; i++) {
        snprintf(s->photo[i].file, sizeof s->photo[i].file, "photo-%d", i);
        snprintf(s->photo[i].land, sizeof s->photo[i].land, "photo-%d", i);
        snprintf(s->photo[i].port, sizeof s->photo[i].port, "photo-%d", i);
    }
    return s;
}

void pf_slide_free(pf_slide_t *s) { free(s); }

void pf_slide_set_instant(pf_slide_t *s, int on) {
    if (s) s->instant = on ? 1 : 0;
}

void pf_slide_set_portrait(pf_slide_t *s, int portrait) {
    if (!s) return;
    s->portrait = portrait ? 1 : 0;
    s->cache_prev = -1;
    s->cache_next = -1;
    s->recode = 1;
}

void pf_slide_set_interval(pf_slide_t *s, int interval_s) {
    if (!s) return;
    if (interval_s < 1) interval_s = 1;
    s->interval_s = interval_s;
    s->interval_ms = interval_s * 1000;
}

void pf_slide_set_captions(pf_slide_t *s, int mode) {
    if (!s) return;
    if (mode < 0) mode = 0;
    if (mode > 2) mode = 2;
    s->captions = mode;
}

void pf_slide_set_paused(pf_slide_t *s, int paused) {
    if (s) s->paused = paused ? 1 : 0;
}

void pf_slide_set_link(pf_slide_t *s, int wifi_ok, int sync_ok, int64_t now) {
    if (!s) return;
    s->sync_ok = sync_ok ? 1 : 0;
    if (wifi_ok) s->wifi_lost_at = -1;
    else if (s->wifi_lost_at < 0) s->wifi_lost_at = now;
}

void pf_slide_set_meta(pf_slide_t *s, int index, const char *file, const char *album) {
    if (!s || index < 0 || index >= s->n) return;
    if (file) {
        snprintf(s->photo[index].file, sizeof s->photo[index].file, "%s", file);
        snprintf(s->photo[index].land, sizeof s->photo[index].land, "%s", file);
        snprintf(s->photo[index].port, sizeof s->photo[index].port, "%s", file);
    }
    if (album) snprintf(s->photo[index].album, sizeof s->photo[index].album, "%s", album);
}

void pf_slide_set_when(pf_slide_t *s, int index, const char *datetime) {
    if (!s || index < 0 || index >= s->n || !datetime) return;
    snprintf(s->photo[index].when, sizeof s->photo[index].when, "%s", datetime);
}

const char *pf_slide_album_at(const pf_slide_t *s, int index) {
    if (!s || index < 0 || index >= s->n) return "";
    return s->photo[index].album;
}

const char *pf_slide_when_at(const pf_slide_t *s, int index) {
    if (!s || index < 0 || index >= s->n) return "";
    return s->photo[index].when;
}

int pf_slide_caption_line(const pf_slide_t *s, int index, int line, char *out, size_t n) {
    if (out && n) out[0] = 0;
    if (!s || !out || n == 0 || index < 0 || index >= s->n) return -1;
    if (line == 0) {
        if (!s->photo[index].album[0]) return -1;
        snprintf(out, n, "%s", s->photo[index].album);
        return 0;
    }
    if (line == 1) {
        if (pf_exif_month_year(s->photo[index].when, out, n) != 0 || !out[0]) {
            out[0] = 0;
            return -1;
        }
        return 0;
    }
    return -1;
}

void pf_slide_set_renditions(pf_slide_t *s, int index, const char *land, const char *port) {
    if (!s || index < 0 || index >= s->n) return;
    if (land) snprintf(s->photo[index].land, sizeof s->photo[index].land, "%s", land);
    if (port) snprintf(s->photo[index].port, sizeof s->photo[index].port, "%s", port);
}

void pf_slide_set_sample(pf_slide_t *s, int index, int sample) {
    if (!s || index < 0 || index >= s->n) return;
    s->photo[index].sample = sample ? 1 : 0;
}

int pf_slide_is_sample(const pf_slide_t *s, int index) {
    if (!s || index < 0 || index >= s->n) return 0;
    return s->photo[index].sample ? 1 : 0;
}

int pf_slide_any_sample(const pf_slide_t *s) {
    int i;
    if (!s) return 0;
    for (i = 0; i < s->n; i++) {
        if (s->photo[i].sample) return 1;
    }
    return 0;
}

int pf_slide_user_count(const pf_slide_t *s) {
    int i, n = 0;
    if (!s) return 0;
    for (i = 0; i < s->n; i++) {
        if (!s->photo[i].sample) n++;
    }
    return n;
}

static int photo_is_sample(const pf_slide_t *s, int id) {
    return id >= 0 && id < s->n && s->photo[id].sample;
}

/* A user photo is in the rotation only with both renditions. A landscape
   file alone must not take the screen off the samples. */
static int photo_playable(const pf_slide_t *s, int id) {
    if (id < 0 || id >= s->n || s->photo[id].bad || s->photo[id].retired) return 0;
    if (!s->photo[id].sample && (!s->photo[id].land[0] || !s->photo[id].port[0])) return 0;
    return 1;
}

static int first_user(const pf_slide_t *s) {
    int i;
    for (i = 0; i < s->n; i++) {
        if (!photo_playable(s, i) || s->photo[i].sample) continue;
        return i;
    }
    return -1;
}

static int on_sample(const pf_slide_t *s) {
    return photo_is_sample(s, shown_id(s));
}

static int leaving_samples(const pf_slide_t *s) {
    return on_sample(s) && first_user(s) >= 0;
}

int pf_slide_add(pf_slide_t *s, const char *file, const char *album,
                 const char *land, const char *port, int sample) {
    int i, found = -1;
    if (!s) return -1;
    for (i = 0; i < s->n; i++) {
        if (land && land[0] && s->photo[i].land[0] && strcmp(s->photo[i].land, land) == 0) {
            found = i;
            break;
        }
        if ((!land || !land[0]) && file && file[0] && strcmp(s->photo[i].file, file) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        pf_photo_t *ph;
        if (s->n >= PF_SLIDE_MAX) return -1;
        found = s->n++;
        ph = &s->photo[found];
        memset(ph, 0, sizeof *ph);
        if (file && file[0]) snprintf(ph->file, sizeof ph->file, "%s", file);
        else snprintf(ph->file, sizeof ph->file, "photo-%d", found);
        if (album) snprintf(ph->album, sizeof ph->album, "%s", album);
        if (land && land[0]) snprintf(ph->land, sizeof ph->land, "%s", land);
        else {
            size_t nlen = strlen(ph->file);
            if (nlen >= sizeof ph->land) nlen = sizeof ph->land - 1;
            memcpy(ph->land, ph->file, nlen);
            ph->land[nlen] = 0;
        }
        if (port && port[0]) snprintf(ph->port, sizeof ph->port, "%s", port);
        ph->sample = sample ? 1 : 0;
    }
    if (photo_playable(s, found) && !s->photo[found].sample && on_sample(s) &&
        s->pending_id >= 0 && s->pending_id < s->n && s->photo[s->pending_id].sample) {
        s->pending_id = found;
        s->pending_dir = 1;
        s->pending_land_back = 0;
    }
    return found;
}

void pf_slide_resume(pf_slide_t *s, int64_t now) {
    int due;
    if (!s) return;
    /* Same hour as on_commit. A resume inside the hour does not move shown_at,
       or the next hour would be measured from the suppressed call. */
    due = s->sample_shown_at < 0 || now - s->sample_shown_at >= 3600000;
    if (!due) {
        s->sample_armed = 0;
        s->sample_wait_present = 0;
        return;
    }
    s->sample_armed = 1;
    if (s->next_auto > 0 && on_sample(s)) {
        /* Already on screen. Do not wait for another copy. */
        s->sample_until = now + 10000;
        s->sample_shown_at = now;
        s->sample_armed = 0;
        s->sample_wait_present = 0;
    }
}

void pf_slide_note_presented(pf_slide_t *s, int64_t now) {
    if (!s || !s->sample_wait_present) return;
    if (!photo_is_sample(s, shown_id(s))) {
        s->sample_wait_present = 0;
        return;
    }
    s->sample_until = now + 10000;
    s->sample_shown_at = now;
    s->sample_wait_present = 0;
}

int pf_slide_auto_due(const pf_slide_t *s, int64_t now) {
    if (!s || s->paused || s->pending_id >= 0 || s->back != 0 || s->n <= 0) return 0;
    if (s->next_auto <= 0) return 0;
    return now >= s->next_auto;
}

void pf_slide_note_cache(pf_slide_t *s, int dir, int id) {
    if (!s) return;
    if (dir > 0) s->cache_next = id;
    else s->cache_prev = id;
}

pf_zone_t pf_zone_at(int logical_w, int zone_bottom, int x, int y) {
    int a, rem, b;
    if (logical_w < 3 || x < 0 || y < 0 || x >= logical_w) return PF_ZONE_NONE;
    if (zone_bottom >= 0 && y >= zone_bottom) return PF_ZONE_NONE;
    a = logical_w / 3;
    rem = logical_w - a;
    b = rem / 2;
    if (x < a) return PF_ZONE_PREV;
    if (x < a + b) return PF_ZONE_CENTRE;
    return PF_ZONE_NEXT;
}

pf_zone_t pf_zone_for_rot(pf_rot_t rot, int bar_up, int lx, int ly) {
    int portrait = (rot == PF_ROT_R90 || rot == PF_ROT_R270);
    int w = portrait ? 800 : 1280;
    int bottom = -1;
    if (bar_up) bottom = portrait ? 910 : 558;
    return pf_zone_at(w, bottom, lx, ly);
}

static int find_target(const pf_slide_t *s, int dir, int *out_id, int *land_back) {
    int i, b;
    if (!s || s->n <= 0) return 0;
    /* The next frame becomes the first user photo. Previous may stay a sample
       until that change. Nothing moves until start_move. */
    if (dir > 0 && leaving_samples(s)) {
        *out_id = first_user(s);
        *land_back = 0;
        return 1;
    }
    if (dir > 0) {
        if (s->back > 0) {
            for (b = s->back - 1; b >= 0; b--) {
                int id = hist_id(s, b);
                if (!photo_playable(s, id)) continue;
                *out_id = id;
                *land_back = b;
                return 1;
            }
            return 0;
        }
        for (i = s->index + 1; i < s->n; i++) {
            if (!photo_playable(s, i)) continue;
            *out_id = i;
            *land_back = 0;
            return 1;
        }
        return 0;
    }
    for (b = s->back + 1; b <= s->hist_n; b++) {
        int id = hist_id(s, b);
        if (!photo_playable(s, id)) continue;
        *out_id = id;
        *land_back = b;
        return 1;
    }
    return 0;
}

/* Forward from the current photo, wrapping past the end. Skips the photo
   on screen and anything marked bad. Manual next does not use this. */
static int find_wrap(const pf_slide_t *s, int *out_id) {
    int i, cur;
    if (!s || s->n <= 1 || s->back != 0) return 0;
    cur = s->index;
    for (i = 1; i < s->n; i++) {
        int id = cur + i;
        if (id >= s->n) id -= s->n;
        if (!photo_playable(s, id)) continue;
        *out_id = id;
        return 1;
    }
    return 0;
}

static int caption_text(const pf_slide_t *s, int id) {
    if (!s || id < 0 || id >= s->n) return 0;
    if (s->photo[id].album[0]) return 1;
    if (s->photo[id].when[0]) return 1;
    return 0;
}

static int is_cached(const pf_slide_t *s, int id, int dir) {
    if (s->instant) return 1;
    if (dir > 0 && id == s->cache_next) return 1;
    if (dir < 0 && id == s->cache_prev) return 1;
    return 0;
}

static int land_listed(const char *land, const char *const *lands, int nlands) {
    int i;
    if (!land || !land[0] || !lands || nlands <= 0) return 0;
    for (i = 0; i < nlands; i++) {
        if (lands[i] && strcmp(lands[i], land) == 0) return 1;
    }
    return 0;
}

static void clear_dead_targets(pf_slide_t *s) {
    if (s->pending_id < 0 || s->pending_id >= s->n || !photo_playable(s, s->pending_id))
        s->pending_id = -1;
    if (s->cache_next < 0 || s->cache_next >= s->n || s->photo[s->cache_next].retired)
        s->cache_next = -1;
    if (s->cache_prev < 0 || s->cache_prev >= s->n || s->photo[s->cache_prev].retired)
        s->cache_prev = -1;
}

/* drop[i] removes that photo. The caller keeps the photo on screen. */
static void compact_kept(pf_slide_t *s, const int *drop) {
    int map[PF_SLIDE_MAX];
    int chain[PF_HIST + 1];
    int mapped[PF_HIST + 1];
    int old_n = s->n;
    int old_shown = shown_id(s);
    int i, w = 0, cn = 0, mn = 0, start, shown_pos = -1;

    for (i = 0; i < old_n; i++) map[i] = -1;
    for (i = 0; i < old_n; i++) {
        if (drop && drop[i]) continue;
        if (w != i) s->photo[w] = s->photo[i];
        map[i] = w++;
    }
    for (i = w; i < old_n; i++) memset(&s->photo[i], 0, sizeof s->photo[i]);
    s->n = w;

    if (s->hist_n > 0) {
        start = s->hist_i - s->hist_n;
        while (start < 0) start += PF_HIST;
        for (i = 0; i < s->hist_n && cn < PF_HIST; i++) {
            int id = s->hist[(start + i) % PF_HIST];
            if (id >= 0 && id < old_n) chain[cn++] = id;
        }
    }
    if (cn < PF_HIST + 1 && s->index >= 0 && s->index < old_n) chain[cn++] = s->index;

    for (i = 0; i < cn; i++) {
        int nid = map[chain[i]];
        if (nid < 0) continue;
        if (mn > 0 && mapped[mn - 1] == nid) {
            if (chain[i] == old_shown) shown_pos = mn - 1;
            continue;
        }
        if (chain[i] == old_shown) shown_pos = mn;
        mapped[mn++] = nid;
    }
    s->hist_n = 0;
    s->hist_i = 0;
    if (mn <= 0) {
        s->index = 0;
        s->back = 0;
    } else {
        if (shown_pos < 0) shown_pos = mn - 1;
        for (i = 0; i < mn - 1; i++) push_hist(s, mapped[i]);
        s->index = mapped[mn - 1];
        s->back = (mn - 1) - shown_pos;
        if (s->back < 0) s->back = 0;
        if (s->back > s->hist_n) s->back = s->hist_n;
    }
    if (s->pending_id >= 0 && s->pending_id < old_n) s->pending_id = map[s->pending_id];
    else if (s->pending_id >= old_n) s->pending_id = -1;
    if (s->cache_next >= 0 && s->cache_next < old_n) s->cache_next = map[s->cache_next];
    else s->cache_next = -1;
    if (s->cache_prev >= 0 && s->cache_prev < old_n) s->cache_prev = map[s->cache_prev];
    else s->cache_prev = -1;
}

static void drop_unshown_retired(pf_slide_t *s) {
    int drop[PF_SLIDE_MAX];
    int i, shown, any = 0;
    if (!s || s->n <= 0) return;
    shown = shown_id(s);
    memset(drop, 0, (size_t)s->n * sizeof drop[0]);
    for (i = 0; i < s->n; i++) {
        if (!s->photo[i].retired || i == shown) continue;
        drop[i] = 1;
        any = 1;
    }
    if (!any) return;
    compact_kept(s, drop);
    clear_dead_targets(s);
}

int pf_slide_reconcile(pf_slide_t *s, const char *const *lands, int nlands) {
    int drop[PF_SLIDE_MAX];
    int i, shown, any = 0, nret = 0;
    if (!s) return 0;
    if (nlands < 0) nlands = 0;
    shown = s->n > 0 ? shown_id(s) : -1;
    memset(drop, 0, (size_t)s->n * sizeof drop[0]);
    for (i = 0; i < s->n; i++) {
        int live;
        if (s->photo[i].sample) continue;
        live = land_listed(s->photo[i].land, lands, nlands);
        if (live) {
            if (s->photo[i].retired) {
                s->photo[i].retired = 0;
                s->photo[i].bad = 0;
                nret++;
            }
            continue;
        }
        if (i == shown) {
            if (!s->photo[i].retired) {
                s->photo[i].retired = 1;
                nret++;
            }
            continue;
        }
        drop[i] = 1;
        any = 1;
        nret++;
    }
    if (any) compact_kept(s, drop);
    clear_dead_targets(s);
    return nret;
}

int pf_slide_retired(const pf_slide_t *s, int index) {
    if (!s || index < 0 || index >= s->n) return 0;
    return s->photo[index].retired ? 1 : 0;
}

static void on_commit(pf_slide_t *s, int64_t now) {
    int cap = pf_caption_ms(s->interval_s, s->captions);
    int id = shown_id(s);
    int sample = photo_is_sample(s, id);
    s->next_auto = now + s->interval_ms;
    if (sample || s->captions == 0 || !caption_text(s, id)) s->caption_until = 0;
    else if (cap < 0) s->caption_until = INT64_MAX;
    else s->caption_until = now + cap;
    if (s->chip_armed && (s->chip_shown_at < 0 || now - s->chip_shown_at >= 3600000)) {
        s->chip_until = now + 10000;
        s->chip_shown_at = now;
        s->chip_armed = 0;
    }
    if (!sample) {
        s->sample_until = 0;
        s->sample_armed = 0;
        s->sample_wait_present = 0;
    } else if (s->sample_shown_at < 0 || s->sample_armed ||
               now - s->sample_shown_at >= 3600000) {
        s->sample_until = now + 10000;
        s->sample_shown_at = now;
        s->sample_armed = 0;
        /* The show restarts this from the copied frame. Slide-only callers
           keep the window that begins at this commit. */
        s->sample_wait_present = 1;
    } else {
        /* A later sample change inside the hour does not keep or queue 20x. */
        s->sample_until = 0;
        s->sample_wait_present = 0;
    }
}

/* Drop stock photos once a user photo is the one on screen. History indices
   would point at removed slots, so the stack is cleared. */
static void drop_samples(pf_slide_t *s) {
    int i, w = 0, shown = -1;
    int keep = s->index;
    for (i = 0; i < s->n; i++) {
        if (s->photo[i].sample) continue;
        if (w != i) s->photo[w] = s->photo[i];
        if (i == keep) shown = w;
        w++;
    }
    s->n = w;
    if (shown < 0) shown = 0;
    if (s->n > 0 && shown >= s->n) shown = s->n - 1;
    s->index = shown;
    s->back = 0;
    s->hist_n = 0;
    s->hist_i = 0;
    s->cache_prev = -1;
    s->cache_next = -1;
}

static void commit_to(pf_slide_t *s, int64_t now, int dir, int id, int land_back) {
    int takeover = on_sample(s) && id >= 0 && id < s->n && !s->photo[id].sample;
    if (takeover) {
        s->hist_n = 0;
        s->hist_i = 0;
        s->back = 0;
        s->index = id;
    } else if (dir > 0 && s->back == 0) {
        push_hist(s, s->index);
        s->index = id;
        s->back = 0;
    } else {
        s->back = land_back;
    }
    s->cache_prev = -1;
    s->cache_next = -1;
    if (takeover) drop_samples(s);
    on_commit(s, now);
    drop_unshown_retired(s);
}

static void note_fail(pf_slide_t *s, int64_t now) {
    int i, c = 0;
    if (s->nfail < 16) s->fail_t[s->nfail++] = now;
    else {
        memmove(s->fail_t, s->fail_t + 1, 15 * sizeof(int64_t));
        s->fail_t[15] = now;
    }
    for (i = 0; i < s->nfail; i++) {
        if (now - s->fail_t[i] <= 3600000) c++;
    }
    if (c >= 3) s->chip_armed = 1;
}

static void log_fail(pf_slide_t *s, int id, const char *err, int ms) {
    pf_slide_log_t *L;
    if (s->nlog >= PF_LOG_MAX) return;
    L = &s->log[s->nlog++];
    memset(L, 0, sizeof *L);
    if (id >= 0 && id < s->n) {
        snprintf(L->file, sizeof L->file, "%s", s->photo[id].file);
        snprintf(L->album, sizeof L->album, "%s", s->photo[id].album);
    }
    snprintf(L->error, sizeof L->error, "%s", err && err[0] ? err : "jpeg");
    L->ms = ms;
}

static int chain_after_fail(pf_slide_t *s, int64_t now) {
    int id = -1, land = 0;
    int from = s->pending_id;
    if (s->pending_dir > 0 && s->pending_back0 == 0) {
        int i;
        for (i = from + 1; i < s->n; i++) {
            if (!photo_playable(s, i)) continue;
            id = i;
            land = 0;
            break;
        }
    } else if (!find_target(s, s->pending_dir, &id, &land)) {
        id = -1;
    } else if (id == from) {
        /* find_target can still see the photo we just marked if back math
           points at it. Step once more by marking and searching again is
           handled because bad is already set. If it returns the same id,
           give up. */
        id = -1;
    }
    if (id < 0) {
        s->pending_id = -1;
        return 0;
    }
    s->pending_id = id;
    s->pending_land_back = land;
    s->pending_since = now;
    return 1;
}

static pf_tap_result_t start_move(pf_slide_t *s, int64_t now, int dir) {
    int id = 0, land = 0;
    if (s->pending_id >= 0) return PF_TAP_DROPPED;
    /* Next, previous, and auto all land on the first user photo. */
    if (leaving_samples(s)) {
        id = first_user(s);
        dir = 1;
        land = 0;
    } else if (!find_target(s, dir, &id, &land)) {
        return PF_TAP_IGNORED;
    }
    if (is_cached(s, id, dir)) {
        commit_to(s, now, dir, id, land);
        return dir > 0 ? PF_TAP_NEXT : PF_TAP_PREV;
    }
    s->pending_id = id;
    s->pending_dir = dir;
    s->pending_origin = shown_id(s);
    s->pending_back0 = s->back;
    s->pending_land_back = land;
    s->pending_since = now;
    return dir > 0 ? PF_TAP_NEXT : PF_TAP_PREV;
}

/* Automatic advance. Wraps when forward search ends. Manual go() does not. */
static pf_tap_result_t start_auto(pf_slide_t *s, int64_t now) {
    int id = 0, land = 0;
    if (s->pending_id >= 0) return PF_TAP_DROPPED;
    if (find_target(s, 1, &id, &land)) return start_move(s, now, 1);
    if (!find_wrap(s, &id)) return PF_TAP_IGNORED;
    if (is_cached(s, id, 1)) {
        commit_to(s, now, 1, id, 0);
        return PF_TAP_NEXT;
    }
    s->pending_id = id;
    s->pending_dir = 1;
    s->pending_origin = shown_id(s);
    s->pending_back0 = s->back;
    s->pending_land_back = 0;
    s->pending_since = now;
    return PF_TAP_NEXT;
}

/* The band is on screen while its deadline is ahead, and also while a finger
   that landed on it is still down (including a deadline the tick has not
   painted yet). */
static int bar_showing(const pf_slide_t *s, int64_t now) {
    if (!s || s->bar_until == 0) return 0;
    if (s->contact && s->bar_at_down) return 1;
    return s->bar_until > now;
}

/* 1 when the band just hid. A finger that landed on it holds the band. */
static int age_bar(pf_slide_t *s, int64_t now) {
    if (!s || s->bar_until == 0) return 0;
    if (s->contact && s->bar_at_down) {
        if (s->bar_until <= now) s->bar_until = now + 8000;
        return 0;
    }
    if (now >= s->bar_until) {
        s->bar_until = 0;
        return 1;
    }
    return 0;
}

/* A centre tap is the only action. A due interval waits for the next one. */
static void postpone_due_auto(pf_slide_t *s, int64_t now) {
    if (s->next_auto > 0 && now >= s->next_auto)
        s->next_auto = now + (int64_t)s->interval_ms;
}

void pf_slide_finger(pf_slide_t *s, int64_t now, int down) {
    if (!s) return;
    if (down > 0) {
        if (s->contact) return;
        s->contact = 1;
        if (s->bar_until != 0) {
            s->bar_at_down = 1;
            s->bar_until = now + 8000;
        } else {
            s->bar_at_down = 0;
        }
        return;
    }
    if (down < 0) {
        s->contact = 0;
        s->bar_at_down = 0;
        return;
    }
    if (!s->contact) return;
    if (s->bar_at_down && s->bar_until != 0)
        s->bar_until = now + 8000;
    s->contact = 0;
    s->bar_at_down = 0;
}

pf_tap_result_t pf_slide_go(pf_slide_t *s, int64_t now, int dir) {
    pf_tap_result_t r;
    int up;
    if (!s || dir == 0) return PF_TAP_IGNORED;
    age_bar(s, now);
    up = bar_showing(s, now);
    r = start_move(s, now, dir);
    if (up && (r == PF_TAP_NEXT || r == PF_TAP_PREV)) s->bar_until = now + 8000;
    return r;
}

pf_tap_result_t pf_slide_button(pf_slide_t *s, int64_t now, int which) {
    if (!s) return PF_TAP_IGNORED;
    if (which == 0) {
        s->paused = !s->paused;
        return PF_TAP_PAUSE;
    }
    return pf_slide_go(s, now, which);
}

pf_tap_result_t pf_slide_zone_tap(pf_slide_t *s, int64_t now, int x, int y) {
    int w, bottom, up;
    pf_zone_t z;
    int dir;
    int id = 0, land = 0;
    if (!s) return PF_TAP_IGNORED;
    age_bar(s, now);
    if (s->pending_id >= 0) return PF_TAP_DROPPED;
    up = bar_showing(s, now);
    w = s->portrait ? 800 : 1280;
    bottom = up ? (s->portrait ? 910 : 558) : -1;
    z = pf_zone_at(w, bottom, x, y);
    if (z == PF_ZONE_NONE) return PF_TAP_IGNORED;
    if (now - s->last_zone_ms < 400) return PF_TAP_DROPPED;
    if (z == PF_ZONE_CENTRE) {
        s->last_zone_ms = now;
        postpone_due_auto(s, now);
        if (up) {
            s->bar_until = 0;
            return PF_TAP_BAR_HIDE;
        }
        s->bar_until = now + 8000;
        return PF_TAP_BAR_SHOW;
    }
    dir = (z == PF_ZONE_PREV) ? -1 : 1;
    /* Either third is the photo change off the samples. Previous with no
       history is ignored only while the show is already on a user photo. */
    if (!leaving_samples(s) && !find_target(s, dir, &id, &land)) {
        s->last_zone_ms = now;
        return PF_TAP_IGNORED;
    }
    s->last_zone_ms = now;
    if (up) s->bar_until = now + 8000;
    return start_move(s, now, dir);
}

void pf_slide_decode_done(pf_slide_t *s, int64_t now, int ok, const char *err, int ms) {
    int id, dir, land;
    int failed;
    if (!s || s->pending_id < 0) return;
    failed = !ok || ms > 5000 || (now - s->pending_since > 5000);
    if (!failed) {
        id = s->pending_id;
        dir = s->pending_dir;
        land = s->pending_land_back;
        s->pending_id = -1;
        commit_to(s, now, dir, id, land);
        return;
    }
    id = s->pending_id;
    if (id >= 0 && id < s->n) s->photo[id].bad = 1;
    log_fail(s, id, err ? err : "jpeg", ms);
    note_fail(s, now);
    chain_after_fail(s, now);
}

static uint32_t sooner_at(uint32_t wait, int64_t when, int64_t now) {
    uint32_t d;
    if (when <= 0) return wait;
    if (when <= now) return 0;
    if (when - now > (int64_t)UINT32_MAX) return wait;
    d = (uint32_t)(when - now);
    if (wait == UINT32_MAX || d < wait) return d;
    return wait;
}

uint32_t pf_slide_next_ms(const pf_slide_t *s, int64_t now) {
    uint32_t w = UINT32_MAX;
    if (!s) return w;
    if (!(s->contact && s->bar_at_down))
        w = sooner_at(w, s->bar_until, now);
    w = sooner_at(w, s->caption_until, now);
    w = sooner_at(w, s->chip_until, now);
    w = sooner_at(w, s->sample_until, now);
    if (s->pending_id >= 0) {
        /* Chip at +300, then the 5 s timeout. Never stay at 0 after the chip:
           a stuck 0 re-arms timerfd immediately and starves the decoder. */
        int64_t chip = s->pending_since + 300;
        int64_t dead = s->pending_since + 5001;
        if (now >= dead) return 0;
        if (now < chip) w = sooner_at(w, chip, now);
        else w = sooner_at(w, dead, now);
        return w;
    }
    /* A ready user photo is not a deadline. Samples leave on the next
       interval, tap, or swipe. Returning 0 here spins the loop. */
    if (!s->contact && !s->paused && s->back == 0 && s->n > 0) {
        if (s->next_auto <= 0) return 0;
        w = sooner_at(w, s->next_auto, now);
    }
    return w;
}

int pf_slide_tick(pf_slide_t *s, int64_t now) {
    int changed = 0;
    if (!s) return 0;
    if (age_bar(s, now)) changed = 1;
    if (s->caption_until > 0 && s->caption_until < INT64_MAX && now >= s->caption_until) {
        s->caption_until = 0;
        changed = 1;
    }
    if (s->chip_until && now >= s->chip_until) {
        s->chip_until = 0;
        changed = 1;
    }
    if (s->sample_until && now >= s->sample_until) {
        s->sample_until = 0;
        changed = 1;
    }
    if (s->pending_id >= 0 && now - s->pending_since > 5000) {
        pf_slide_decode_done(s, now, 0, "timeout", (int)(now - s->pending_since));
        changed = 1;
    }
    if (!s->contact && !s->paused && s->pending_id < 0 && s->back == 0 && s->n > 0 &&
        s->next_auto <= 0) {
        on_commit(s, now);
        changed = 1;
    }
    if (!s->contact && !s->paused && s->pending_id < 0 && s->back == 0 && s->n > 0 &&
        s->next_auto > 0 && now >= s->next_auto) {
        pf_tap_result_t r = start_auto(s, now);
        if (r == PF_TAP_IGNORED) on_commit(s, now);
        changed = 1;
    }
    return changed;
}

int pf_slide_loading(const pf_slide_t *s, int64_t now) {
    if (!s || s->pending_id < 0) return 0;
    return now - s->pending_since >= 300;
}

pf_slide_view_t pf_slide_view(const pf_slide_t *s, int64_t now) {
    if (!s || s->n <= 0) return PF_VIEW_EMPTY;
    if (bar_showing(s, now)) return PF_VIEW_BAR;
    if (pf_slide_loading(s, now)) return PF_VIEW_LOADING;
    if (s->wifi_lost_at >= 0 && now - s->wifi_lost_at >= 120000) return PF_VIEW_WIFI;
    if (!s->sync_ok) return PF_VIEW_SYNC;
    if (s->chip_until > now) return PF_VIEW_FAIL;
    if (photo_is_sample(s, shown_id(s)) && s->sample_until > now) return PF_VIEW_SAMPLE;
    if (s->paused) return PF_VIEW_PAUSED;
    if (!photo_is_sample(s, shown_id(s)) && caption_text(s, shown_id(s))) {
        if (s->captions == 2) return PF_VIEW_CAPTION;
        if (s->captions == 1 && s->caption_until > now) return PF_VIEW_CAPTION;
    }
    return PF_VIEW_PHOTO;
}

const char *pf_slide_screen(const pf_slide_t *s, int64_t now) {
    switch (pf_slide_view(s, now)) {
    case PF_VIEW_EMPTY: return "20e-no-photos-yet";
    case PF_VIEW_BAR:
        if (photo_is_sample(s, shown_id(s))) return "20x-sample-photos-bar";
        return "20t-tap-controls";
    case PF_VIEW_LOADING: return "20l-loading";
    case PF_VIEW_WIFI: return "20w-no-wifi";
    case PF_VIEW_SYNC: return "20s-sync-problem";
    case PF_VIEW_FAIL: return "20s-sync-problem";
    case PF_VIEW_SAMPLE: return "20x-sample-photos";
    case PF_VIEW_PAUSED: return "20p-paused";
    case PF_VIEW_CAPTION: return "20c-caption";
    default: return "20-slideshow";
    }
}

int pf_slide_count(const pf_slide_t *s) { return s ? s->n : 0; }
int pf_slide_index(const pf_slide_t *s) { return s ? s->index : 0; }
int pf_slide_back(const pf_slide_t *s) { return s ? s->back : 0; }
int pf_slide_shown(const pf_slide_t *s) { return s ? shown_id(s) : 0; }
int pf_slide_prefetch_next(const pf_slide_t *s) {
    int id = 0, land = 0;
    if (!s || !find_target(s, 1, &id, &land)) return -1;
    return id;
}
int pf_slide_prefetch_auto(const pf_slide_t *s) {
    int id = 0, land = 0;
    if (!s) return -1;
    if (find_target(s, 1, &id, &land)) return id;
    if (find_wrap(s, &id)) return id;
    return -1;
}
int pf_slide_prefetch_prev(const pf_slide_t *s) {
    int id = 0, land = 0;
    if (!s || !find_target(s, -1, &id, &land)) return -1;
    return id;
}
int pf_slide_bar_up(const pf_slide_t *s, int64_t now) {
    return bar_showing(s, now);
}
int64_t pf_slide_bar_until(const pf_slide_t *s) { return s ? s->bar_until : 0; }
int64_t pf_slide_last_zone_ms(const pf_slide_t *s) { return s ? s->last_zone_ms : 0; }
int pf_slide_pending(const pf_slide_t *s) { return s ? s->pending_id : -1; }
int pf_slide_recode(const pf_slide_t *s) { return s ? s->recode : 0; }
int pf_slide_cache_next(const pf_slide_t *s) { return s ? s->cache_next : -1; }
int pf_slide_cache_prev(const pf_slide_t *s) { return s ? s->cache_prev : -1; }
int pf_slide_paused(const pf_slide_t *s) { return s ? s->paused : 0; }
int pf_slide_bad(const pf_slide_t *s, int index) {
    if (!s || index < 0 || index >= s->n) return 0;
    return s->photo[index].bad;
}
int pf_slide_log_count(const pf_slide_t *s) { return s ? s->nlog : 0; }
const pf_slide_log_t *pf_slide_log_at(const pf_slide_t *s, int i) {
    if (!s || i < 0 || i >= s->nlog) return NULL;
    return &s->log[i];
}
const char *pf_slide_path(const pf_slide_t *s, int index, int portrait) {
    if (!s || index < 0 || index >= s->n) return "";
    if (portrait && s->photo[index].port[0]) return s->photo[index].port;
    if (s->photo[index].land[0]) return s->photo[index].land;
    return s->photo[index].file;
}

void pf_gesture_init(pf_gesture_t *g) {
    if (g) memset(g, 0, sizeof *g);
}

pf_gest_kind_t pf_gesture_pointer(pf_gesture_t *g, int64_t t, int x, int y, int down, int n_fingers) {
    int dx, dy, adx, ady;
    int64_t dt;
    if (!g) return PF_GEST_NONE;
    if (n_fingers >= 2) g->second = 1;
    if (down) {
        if (!g->tracking) {
            g->tracking = 1;
            g->second = n_fingers >= 2;
            g->x0 = g->x = x;
            g->y0 = g->y = y;
            g->t0 = t;
            return PF_GEST_NONE;
        }
        g->x = x;
        g->y = y;
        return PF_GEST_NONE;
    }
    if (!g->tracking) return PF_GEST_NONE;
    dx = x - g->x0;
    dy = y - g->y0;
    dt = t - g->t0;
    g->tracking = 0;
    if (g->second) return PF_GEST_CANCEL;
    adx = dx < 0 ? -dx : dx;
    ady = dy < 0 ? -dy : dy;
    if (dt < 500 && (long)dx * dx + (long)dy * dy < 24L * 24L) return PF_GEST_TAP;
    if (dt <= 800 && adx >= 120 && adx >= 2 * ady) {
        return dx < 0 ? PF_GEST_SWIPE_NEXT : PF_GEST_SWIPE_PREV;
    }
    return PF_GEST_NONE;
}
