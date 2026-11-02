#define _GNU_SOURCE
#include "show.h"

#include "catalog.h"
#include "trace.h"
#include "worker.h"

#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pf_show {
    pf_slide_t *slide;
    pf_worker_t *worker;
    int n;
    int64_t boot_since;
    int have;
    int portrait;
    int defer_present;
    int hold_prefetch;
    unsigned decodes;
    int shown_id;
    int shown_slot;
    char shown_path[512];
    /* Aliases the current slot. Not a second allocation. */
    uint8_t *shown;
    int shown_w, shown_h, shown_stride;
    uint8_t *panel;
    int panel_ready;
    struct {
        int id;
        int ready;
        int inflight;
        int failed;
        int w, h;
        const uint8_t *px;
        const uint8_t *panel;
        int panel_ok;
        char path[512];
    } slot[3];
};

int pf_boot_choice(int setup_done, int nuser, int ndefaults) {
    if (!setup_done) return 0;
    if (nuser > 0 || ndefaults > 0) return 1;
    return 2;
}

const char *pf_defaults_dir(void) {
    const char *e = getenv("PF_DEFAULTS_DIR");
    if (e && e[0]) return e;
    return "/usr/share/pf1007/defaults";
}

int pf_dir_has_photos(const char *dir) {
    pf_cat_photo_t one;
    int n = 0;
    if (!dir || !dir[0]) return 0;
    if (pf_catalog_load(dir, &one, 1, &n) != 0) return 0;
    return n > 0;
}

int pf_show_pick(int setup_done, const char *user_dir, const char *defaults_dir, int *origin) {
    int nuser = pf_dir_has_photos(user_dir);
    int ndef = pf_dir_has_photos(defaults_dir);
    int choice = pf_boot_choice(setup_done, nuser, ndef);
    int o = 0;
    if (choice == 1) o = nuser ? 1 : 2;
    if (origin) *origin = o;
    return choice;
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

static int same_path(const char *a, const char *b) {
    return a && b && a[0] && strcmp(a, b) == 0;
}

/* The screen points at this slot's planes. A later decode must not use it. */
static int slot_is_shown(const pf_show_t *sh, int slot) {
    return sh && slot >= 0 && slot < 3 && sh->shown_slot == slot;
}

static void copy_slot(pf_show_t *sh, int slot) {
    int w, h;
    size_t row;
    if (!sh || slot < 0 || slot > 2) return;
    if (!sh->slot[slot].ready || !sh->slot[slot].px) return;
    w = sh->slot[slot].w;
    h = sh->slot[slot].h;
    if (w < 1 || h < 1) return;
    row = (size_t)w * 4;
    if (row * (size_t)h > (size_t)PF_PHOTO_FRAME_BYTES) return;
    /* Same bytes the decoder wrote. No second frame, no rotate. */
    sh->shown = (uint8_t *)sh->slot[slot].px;
    sh->shown_w = w;
    sh->shown_h = h;
    sh->shown_stride = (int)row;
    sh->shown_id = sh->slot[slot].id;
    sh->shown_slot = slot;
    snprintf(sh->shown_path, sizeof sh->shown_path, "%s", sh->slot[slot].path);
    sh->have = 1;
    if (sh->slot[slot].panel_ok && sh->slot[slot].panel) {
        sh->panel = (uint8_t *)sh->slot[slot].panel;
        sh->panel_ready = 1;
    } else {
        sh->panel = NULL;
        sh->panel_ready = 0;
    }
}

/* prefer is used when it is free. Never the slot on screen, and never a
   slot that already holds the other neighbour or an in-flight decode. */
static int pick_slot(pf_show_t *sh, int prefer, const char *path) {
    int i, n, p;
    const char *keep_next = NULL;
    const char *keep_prev = NULL;
    if (!sh) return -1;
    for (i = 0; i < 3; i++) {
        if ((sh->slot[i].ready || sh->slot[i].inflight) && same_path(sh->slot[i].path, path))
            return i;
    }
    if (sh->slide) {
        n = pf_slide_prefetch_auto(sh->slide);
        p = pf_slide_prefetch_prev(sh->slide);
        if (n >= 0) keep_next = pf_slide_path(sh->slide, n, sh->portrait);
        if (p >= 0) keep_prev = pf_slide_path(sh->slide, p, sh->portrait);
    }
    if (prefer >= 0 && prefer < 3 && !slot_is_shown(sh, prefer) &&
        !sh->slot[prefer].inflight &&
        !(sh->slot[prefer].ready && sh->slot[prefer].path[0] &&
          !same_path(sh->slot[prefer].path, path)))
        return prefer;
    for (i = 0; i < 3; i++) {
        if (slot_is_shown(sh, i) || sh->slot[i].inflight) continue;
        if (same_path(sh->slot[i].path, keep_next) || same_path(sh->slot[i].path, keep_prev))
            continue;
        return i;
    }
    for (i = 0; i < 3; i++) {
        if (slot_is_shown(sh, i) || sh->slot[i].inflight) continue;
        return i;
    }
    return -1;
}

/* drop_samples reuses catalog indexes. A slot is the photo whose rendition
   path it decoded, never the index alone, or the sample left at that index
   is copied as the user photo. */
static int slot_for_path(pf_show_t *sh, int id, int ready_only) {
    const char *path;
    int i;
    if (!sh || !sh->slide || id < 0) return -1;
    path = pf_slide_path(sh->slide, id, sh->portrait);
    if (!path || !path[0]) return -1;
    for (i = 0; i < 3; i++) {
        if (!same_path(sh->slot[i].path, path)) continue;
        if (ready_only) {
            if (!sh->slot[i].ready || !sh->slot[i].px) continue;
        } else if (!sh->slot[i].ready && !sh->slot[i].inflight) {
            continue;
        }
        sh->slot[i].id = id;
        return i;
    }
    return -1;
}

static void adopt(pf_show_t *sh) {
    int id, held;
    const char *path;
    if (!sh || !sh->slide) return;
    id = pf_slide_shown(sh->slide);
    path = pf_slide_path(sh->slide, id, sh->portrait);
    if (sh->have && same_path(sh->shown_path, path)) {
        sh->shown_id = id;
        return;
    }
    held = slot_for_path(sh, id, 1);
    if (held >= 0) copy_slot(sh, held);
}

/* A failed prefetch used to be requested again on every worker wake: the
   photo stayed playable, so this was a decode loop until the next interval. */
static int path_failed(const pf_show_t *sh, const char *path) {
    int i;
    if (!path || !path[0]) return 0;
    for (i = 0; i < 3; i++) {
        if (sh->slot[i].failed && same_path(sh->slot[i].path, path)) return 1;
    }
    return 0;
}

static void install_cached(pf_show_t *sh, int slot, int id, const char *path,
                           const pf_worker_frame_t *fr) {
    snprintf(sh->slot[slot].path, sizeof sh->slot[slot].path, "%s", path);
    sh->slot[slot].id = id;
    sh->slot[slot].ready = 1;
    sh->slot[slot].inflight = 0;
    sh->slot[slot].failed = 0;
    sh->slot[slot].px = fr->px;
    sh->slot[slot].w = fr->w;
    sh->slot[slot].h = fr->h;
    sh->slot[slot].panel = fr->panel;
    sh->slot[slot].panel_ok = fr->panel ? 1 : 0;
}

static void ensure_req(pf_show_t *sh, int slot, int id) {
    const char *path;
    pf_worker_frame_t fr;
    if (!sh || !sh->worker || !sh->slide || slot < 0 || slot > 2 || id < 0) return;
    path = pf_slide_path(sh->slide, id, sh->portrait);
    if (!path || !path[0]) return;
    if (path_failed(sh, path)) return;
    if (slot_for_path(sh, id, 0) >= 0) return;
    /* The shown slot stays put so a tap can point at it. A neighbour decode
       lands in another slot and does not write the pixels on screen. */
    slot = pick_slot(sh, slot, path);
    if (slot < 0 || slot_is_shown(sh, slot)) return;
    /* A hit for this orientation does not decode. The other orientation misses. */
    if (pf_worker_cached(sh->worker, slot, sh->portrait, path, &fr) && fr.ok && fr.px) {
        install_cached(sh, slot, id, path, &fr);
        return;
    }
    snprintf(sh->slot[slot].path, sizeof sh->slot[slot].path, "%s", path);
    sh->slot[slot].id = id;
    sh->slot[slot].ready = 0;
    sh->slot[slot].inflight = 1;
    sh->slot[slot].failed = 0;
    sh->slot[slot].px = NULL;
    sh->slot[slot].panel = NULL;
    sh->slot[slot].panel_ok = 0;
    sh->slot[slot].w = 0;
    sh->slot[slot].h = 0;
    if (pf_worker_request(sh->worker, slot, path, sh->portrait) == 0) {
        if (pf_worker_cached(sh->worker, slot, sh->portrait, path, &fr) && fr.ok && fr.px)
            install_cached(sh, slot, id, path, &fr);
        return;
    }
    sh->decodes++;
}

static void note_ready(pf_show_t *sh, int id, int dir) {
    if (dir > 0 && pf_slide_cache_next(sh->slide) != id)
        pf_slide_note_cache(sh->slide, 1, id);
    else if (dir < 0 && pf_slide_cache_prev(sh->slide) != id)
        pf_slide_note_cache(sh->slide, -1, id);
}

static void want_prefetch(pf_show_t *sh, int slot, int id, int dir) {
    if (id < 0) return;
    if (slot_for_path(sh, id, 1) >= 0) {
        note_ready(sh, id, dir);
        return;
    }
    ensure_req(sh, slot, id);
    if (slot_for_path(sh, id, 1) >= 0) note_ready(sh, id, dir);
}

static void issue(pf_show_t *sh, int64_t now) {
    int shown, pend, n, p, slot, guard;
    if (!sh || !sh->worker || !sh->slide || pf_slide_count(sh->slide) <= 0) return;
    shown = pf_slide_shown(sh->slide);
    if (!sh->have) {
        int held;
        if (sh->boot_since < 0) sh->boot_since = now;
        ensure_req(sh, 0, shown);
        /* The shown slot stays pinned across an orientation change, so the
           new decode lands in another slot. Copy whichever one is ready. */
        held = slot_for_path(sh, shown, 1);
        if (held >= 0) copy_slot(sh, held);
        if (!sh->have) return;
    }
    /* A commit clears the slide cache but leaves the pixels in a slot.
       ensure_req treats that slot as already requested and never finishes
       the pending id, so a held step would wait forever. Complete it here.
       The decode may start the next held step, which may also be ready. */
    for (guard = 0; guard < 4; guard++) {
        shown = pf_slide_shown(sh->slide);
        /* The photo on screen must finish before prefetch reuses its slot.
           An early commit (cached or instant) otherwise cancels the decode
           that was going to become the current frame. */
        if (!same_path(sh->shown_path, pf_slide_path(sh->slide, shown, sh->portrait))) {
            int held = slot_for_path(sh, shown, 1);
            if (held >= 0) copy_slot(sh, held);
            else {
                slot = slot_for_path(sh, shown, 0);
                if (slot < 0) slot = 0;
                ensure_req(sh, slot, shown);
                return;
            }
        }
        pend = pf_slide_pending(sh->slide);
        if (pend < 0) break;
        slot = slot_for_path(sh, pend, 1);
        if (slot < 0) break;
        copy_slot(sh, slot);
        PF_TRACE(pf_trace_buffer(1, 0, pend));
        pf_slide_decode_done(sh->slide, now, 1, NULL, 0);
    }
    shown = pf_slide_shown(sh->slide);
    if (!same_path(sh->shown_path, pf_slide_path(sh->slide, shown, sh->portrait))) {
        slot = slot_for_path(sh, shown, 0);
        if (slot < 0) slot = 0;
        ensure_req(sh, slot, shown);
        return;
    }
    pend = pf_slide_pending(sh->slide);
    if (pend >= 0) {
        slot = 1;
        n = pf_slide_prefetch_auto(sh->slide);
        p = pf_slide_prefetch_prev(sh->slide);
        if (pend == p && pend != n) slot = 2;
        else if (pend != n) slot = 0;
        if (slot_for_path(sh, pend, 0) >= 0) slot = slot_for_path(sh, pend, 0);
        ensure_req(sh, slot, pend);
        return;
    }
    /* Neighbour decodes wait until the present has copied. The photo that
       this call is showing is requested above, before this gate. */
    if (sh->hold_prefetch) return;
    want_prefetch(sh, 1, pf_slide_prefetch_auto(sh->slide), 1);
    want_prefetch(sh, 2, pf_slide_prefetch_prev(sh->slide), -1);
}

/* 1 when the visible frame or the slideshow view changed. A neighbour
   prefetch that only notes the cache returns 0, so it does not flush. */
static int apply_frame(pf_show_t *sh, int slot, const pf_worker_frame_t *fr, int64_t now) {
    int id, bad;
    if (!sh || !fr || slot < 0 || slot > 2) return 0;
    /* The path was cleared because the file left the catalog. A late publish
       must not refill the slot and serve the deleted photo. */
    if (!sh->slot[slot].path[0]) {
        sh->slot[slot].inflight = 0;
        sh->slot[slot].ready = 0;
        sh->slot[slot].failed = 0;
        sh->slot[slot].px = NULL;
        sh->slot[slot].panel = NULL;
        sh->slot[slot].panel_ok = 0;
        return 0;
    }
    id = sh->slot[slot].id;
    sh->slot[slot].inflight = 0;
    sh->slot[slot].ready = 0;
    sh->slot[slot].px = NULL;
    sh->slot[slot].panel = NULL;
    sh->slot[slot].panel_ok = 0;
    bad = !fr->ok || fr->ms > 5000 || !fr->px;
    if (bad) {
        sh->slot[slot].failed = 1;
        if (pf_slide_pending(sh->slide) == id) {
            pf_slide_decode_done(sh->slide, now, 0, fr->error[0] ? fr->error : "jpeg", fr->ms);
            return 1;
        }
        return 0;
    }
    sh->slot[slot].failed = 0;
    sh->slot[slot].px = fr->px;
    sh->slot[slot].w = fr->w;
    sh->slot[slot].h = fr->h;
    sh->slot[slot].panel = fr->panel;
    sh->slot[slot].panel_ok = fr->panel ? 1 : 0;
    sh->slot[slot].ready = 1;
    if (pf_slide_pending(sh->slide) == id) {
        copy_slot(sh, slot);
        /* Miss: the decode that just finished is the one the tap asked for. */
        if (pf_trace_on) pf_trace_buffer(0, fr->ms, id);
        pf_slide_decode_done(sh->slide, now, 1, NULL, fr->ms);
        return 1;
    }
    if (id == pf_slide_shown(sh->slide)) {
        copy_slot(sh, slot);
        return 1;
    }
    /* The photo may sit in any free slot. Note whichever neighbour it is. */
    if (pf_slide_prefetch_auto(sh->slide) == id)
        pf_slide_note_cache(sh->slide, 1, id);
    if (pf_slide_prefetch_prev(sh->slide) == id)
        pf_slide_note_cache(sh->slide, -1, id);
    return 0;
}

pf_show_t *pf_show_open(const char *dir, const pf_decoder_ops_t *ops) {
    pf_show_t *sh;
    pf_cat_photo_t *items = NULL;
    int n = 0, i;
    sh = (pf_show_t *)calloc(1, sizeof *sh);
    if (!sh) return NULL;
    sh->boot_since = -1;
    sh->shown_id = -1;
    sh->shown_slot = -1;
    for (i = 0; i < 3; i++) sh->slot[i].id = -1;
    if (dir && dir[0]) {
        items = (pf_cat_photo_t *)calloc(256, sizeof *items);
        if (!items) {
            free(sh);
            return NULL;
        }
        if (pf_catalog_load(dir, items, 256, &n) != 0) n = 0;
    }
    if (n < 0) n = 0;
    sh->n = n;
    sh->slide = pf_slide_new(n);
    if (!sh->slide) {
        free(items);
        free(sh);
        return NULL;
    }
    for (i = 0; i < n; i++) {
        pf_slide_set_meta(sh->slide, i, items[i].file, items[i].album);
        pf_slide_set_when(sh->slide, i, items[i].when);
        pf_slide_set_renditions(sh->slide, i, items[i].land, items[i].port);
    }
    free(items);
    if (!ops) ops = &pf_decoder_jpeg_ops;
    sh->worker = pf_worker_create(ops, 1280, 800);
    if (!sh->worker) {
        pf_slide_free(sh->slide);
        free(sh);
        return NULL;
    }
    return sh;
}

void pf_show_close(pf_show_t *sh) {
    if (!sh) return;
    pf_worker_destroy(sh->worker);
    pf_slide_free(sh->slide);
    /* shown and panel alias worker slots. The worker freed them. */
    free(sh);
}

pf_slide_t *pf_show_slide(pf_show_t *sh) { return sh ? sh->slide : NULL; }
int pf_show_count(const pf_show_t *sh) {
    if (!sh) return 0;
    if (sh->slide) return pf_slide_count(sh->slide);
    return sh->n;
}

void pf_show_set_samples(pf_show_t *sh, int on) {
    int i, n;
    if (!sh || !sh->slide) return;
    n = pf_slide_count(sh->slide);
    for (i = 0; i < n; i++) pf_slide_set_sample(sh->slide, i, on);
}

int pf_show_offer(pf_show_t *sh, const char *dir) {
    pf_cat_photo_t *items;
    int n = 0, i, added = 0;
    if (!sh || !sh->slide || !dir || !dir[0]) return 0;
    items = (pf_cat_photo_t *)calloc(256, sizeof *items);
    if (!items) return 0;
    if (pf_catalog_load(dir, items, 256, &n) != 0) n = 0;
    for (i = 0; i < n; i++) {
        int before = pf_slide_count(sh->slide);
        int id = pf_slide_add(sh->slide, items[i].file, items[i].album,
                              items[i].land, items[i].port, 0);
        if (id >= 0 && pf_slide_count(sh->slide) > before) {
            pf_slide_set_when(sh->slide, id, items[i].when);
            added++;
        }
    }
    sh->n = pf_slide_count(sh->slide);
    free(items);
    return added;
}

static int slot_path_live(const pf_show_t *sh, const char *path) {
    int i, n;
    if (!sh->slide || !path || !path[0]) return 0;
    n = pf_slide_count(sh->slide);
    for (i = 0; i < n; i++) {
        const char *land, *port;
        if (pf_slide_retired(sh->slide, i)) continue;
        land = pf_slide_path(sh->slide, i, 0);
        port = pf_slide_path(sh->slide, i, 1);
        if (same_path(path, land) || same_path(path, port)) return 1;
    }
    return 0;
}

static void clear_slot(pf_show_t *sh, int i) {
    int inflight = sh->slot[i].inflight;
    sh->slot[i].ready = 0;
    sh->slot[i].px = NULL;
    sh->slot[i].id = -1;
    sh->slot[i].failed = 0;
    sh->slot[i].w = 0;
    sh->slot[i].h = 0;
    sh->slot[i].path[0] = 0;
    sh->slot[i].panel = NULL;
    sh->slot[i].panel_ok = 0;
    sh->slot[i].inflight = inflight;
}

int pf_show_sync(pf_show_t *sh, const char *dir) {
    pf_cat_photo_t *items;
    const char *lands[256];
    int n = 0, i, changed;
    if (!sh || !sh->slide) return 0;
    items = (pf_cat_photo_t *)calloc(256, sizeof *items);
    if (!items) return 0;
    if (dir && dir[0] && pf_catalog_load(dir, items, 256, &n) != 0) n = 0;
    if (n < 0) n = 0;
    if (n > 256) n = 256;
    for (i = 0; i < n; i++) lands[i] = items[i].land;
    changed = pf_slide_reconcile(sh->slide, lands, n);
    for (i = 0; i < 3; i++) {
        if (!sh->slot[i].path[0]) continue;
        if (slot_path_live(sh, sh->slot[i].path)) continue;
        clear_slot(sh, i);
    }
    sh->n = pf_slide_count(sh->slide);
    free(items);
    return changed;
}

void pf_show_drop_lands(pf_show_t *sh, const char *const *lands, int nlands) {
    int i, j;
    const char *cur = NULL;
    int dropped_shown = 0;
    if (!sh) return;
    if (nlands < 0) nlands = 0;
    if (sh->slide) pf_slide_drop_lands(sh->slide, lands, nlands);
    for (i = 0; i < 3; i++) {
        int hit = 0;
        if (!sh->slot[i].path[0]) continue;
        for (j = 0; j < nlands; j++) {
            if (same_path(sh->slot[i].path, lands[j])) hit = 1;
        }
        if (hit || !slot_path_live(sh, sh->slot[i].path)) clear_slot(sh, i);
    }
    if (sh->slide && pf_slide_count(sh->slide) > 0)
        cur = pf_slide_path(sh->slide, pf_slide_shown(sh->slide), sh->portrait);
    for (j = 0; j < nlands; j++) {
        if (same_path(sh->shown_path, lands[j])) dropped_shown = 1;
    }
    if (dropped_shown || (sh->shown_path[0] && !same_path(sh->shown_path, cur))) {
        sh->have = 0;
        sh->shown = NULL;
        sh->panel = NULL;
        sh->panel_ready = 0;
        sh->shown_path[0] = 0;
        sh->shown_id = -1;
        sh->shown_w = 0;
        sh->shown_h = 0;
        sh->shown_stride = 0;
    }
    sh->n = sh->slide ? pf_slide_count(sh->slide) : 0;
}

int pf_show_index(const pf_show_t *sh) {
    return sh && sh->slide ? pf_slide_shown(sh->slide) : 0;
}

int pf_show_notify_fd(const pf_show_t *sh) {
    return sh && sh->worker ? pf_worker_notify_fd(sh->worker) : -1;
}

void pf_show_drain(pf_show_t *sh) {
    if (sh && sh->worker) pf_worker_drain(sh->worker);
}

int pf_show_wait(const pf_show_t *sh, int timeout_ms) {
    struct pollfd p;
    int fd = pf_show_notify_fd(sh);
    if (fd < 0) return -1;
    p.fd = fd;
    p.events = POLLIN;
    p.revents = 0;
    return poll(&p, 1, timeout_ms);
}

int pf_show_loading(const pf_show_t *sh, int64_t now) {
    if (!sh || !sh->slide || pf_slide_count(sh->slide) <= 0) return 0;
    if (pf_slide_loading(sh->slide, now)) return 1;
    if (!sh->have && sh->boot_since >= 0 && now - sh->boot_since >= 300 &&
        pf_slide_pending(sh->slide) < 0)
        return 1;
    return 0;
}

const char *pf_show_screen(const pf_show_t *sh, int64_t now) {
    if (!sh || !sh->slide || pf_slide_count(sh->slide) <= 0) return "20e-no-photos-yet";
    if (pf_slide_bar_up(sh->slide, now)) return pf_slide_screen(sh->slide, now);
    if (pf_show_loading(sh, now)) return "20l-loading";
    return pf_slide_screen(sh->slide, now);
}

uint32_t pf_show_next_ms(const pf_show_t *sh, int64_t now) {
    uint32_t w = UINT32_MAX;
    if (!sh || !sh->slide) return w;
    w = pf_slide_next_ms(sh->slide, now);
    /* Wake once for the loading chip. After that the worker eventfd finishes
       the frame. A past boot deadline must not keep the timerfd at 0. */
    if (!sh->have && sh->boot_since >= 0 && now < sh->boot_since + 300)
        w = sooner_at(w, sh->boot_since + 300, now);
    return w;
}

void pf_show_set_portrait(pf_show_t *sh, int portrait) {
    int i;
    if (!sh) return;
    portrait = portrait ? 1 : 0;
    if (sh->portrait == portrait) return;
    sh->portrait = portrait;
    if (sh->slide) pf_slide_set_portrait(sh->slide, portrait);
    for (i = 0; i < 3; i++) {
        sh->slot[i].ready = 0;
        sh->slot[i].inflight = 0;
        sh->slot[i].px = NULL;
        sh->slot[i].id = -1;
        sh->slot[i].failed = 0;
        sh->slot[i].path[0] = 0;
        sh->slot[i].panel = NULL;
        sh->slot[i].panel_ok = 0;
        sh->slot[i].w = 0;
        sh->slot[i].h = 0;
    }
    sh->have = 0;
    sh->panel_ready = 0;
    /* Keep shown_slot pinned so the in-flight orientation decode writes a
       different slot. The widget may still point at the old planes. */
    sh->shown_path[0] = 0;
    sh->boot_since = -1;
}

/* A step reuses slots, so the previous photo may still sit in slot 0. */
static int neighbour_panel(const pf_show_t *sh, int id) {
    int i;
    if (id < 0) return 0;
    for (i = 0; i < 3; i++) {
        if (sh->slot[i].id != id) continue;
        if (sh->slot[i].ready && sh->slot[i].panel_ok && sh->slot[i].panel) return 1;
    }
    return 0;
}

size_t pf_show_pixel_bytes(const pf_show_t *sh) {
    size_t n;
    int i, shown_extra, panel_extra;
    if (!sh) return 0;
    n = sh->worker ? pf_worker_allocated(sh->worker) : 0;
    shown_extra = sh->shown ? 1 : 0;
    panel_extra = sh->panel ? 1 : 0;
    for (i = 0; i < 3; i++) {
        if (sh->shown && sh->slot[i].px == sh->shown) shown_extra = 0;
        if (sh->panel && sh->slot[i].panel == sh->panel) panel_extra = 0;
    }
    /* A cleared shown slot still aliases the worker plane. */
    if (sh->shown_slot >= 0 && sh->shown_slot < 3) {
        shown_extra = 0;
        if (sh->panel) panel_extra = 0;
    }
    if (shown_extra) n += (size_t)PF_PHOTO_FRAME_BYTES;
    if (panel_extra) n += (size_t)PF_PHOTO_FRAME_BYTES;
    return n;
}

int pf_show_cache_bound(pf_show_t *sh) {
    int next, prev;
    size_t pixels;
    if (!sh || !sh->worker || !sh->slide) return 0;
    if (pf_worker_allocated(sh->worker) != (size_t)PF_PHOTO_CACHE_BUDGET) return 0;
    pixels = pf_show_pixel_bytes(sh);
    if (pixels != (size_t)PF_PHOTO_CACHE_BUDGET || pixels > (size_t)PF_PHOTO_PIXEL_MAX) return 0;
    if (pf_worker_scratch_held(sh->worker)) return 0;
    next = pf_slide_prefetch_auto(sh->slide);
    prev = pf_slide_prefetch_prev(sh->slide);
    /* Two photos make next and previous the same file. It is stored once. */
    if (next < 0 || !neighbour_panel(sh, next)) return 0;
    if (prev >= 0 && prev != next && !neighbour_panel(sh, prev)) return 0;
    return 1;
}

int pf_show_scratch_held(pf_show_t *sh) {
    if (!sh || !sh->worker) return 0;
    return pf_worker_scratch_held(sh->worker);
}

int pf_show_inflight(const pf_show_t *sh) {
    int i;
    if (!sh) return 0;
    for (i = 0; i < 3; i++)
        if (sh->slot[i].inflight) return 1;
    return 0;
}

int pf_show_frame(const pf_show_t *sh, const uint8_t **px, int *w, int *h, int *stride) {
    if (!sh || !sh->have || !sh->shown) return -1;
    if (px) *px = sh->shown;
    if (w) *w = sh->shown_w;
    if (h) *h = sh->shown_h;
    if (stride) *stride = sh->shown_stride;
    return 0;
}

int pf_show_panel(const pf_show_t *sh, const uint8_t **px, int *w, int *h, int *stride) {
    if (!sh || !sh->panel_ready || !sh->panel) return -1;
    if (px) *px = sh->panel;
    if (w) *w = 800;
    if (h) *h = 1280;
    if (stride) *stride = 800 * 4;
    return 0;
}

int pf_show_pump(pf_show_t *sh, int64_t now) {
    char before[64];
    int before_id, before_have, changed = 0, i;
    if (!sh) return 0;
    snprintf(before, sizeof before, "%s", pf_show_screen(sh, now));
    before_id = pf_show_index(sh);
    before_have = sh->have;
    if (sh->slide && pf_slide_tick(sh->slide, now)) changed = 1;
    adopt(sh);
    if (sh->worker) {
        for (i = 0; i < 3; i++) {
            pf_worker_frame_t fr;
            if (!pf_worker_take(sh->worker, i, &fr)) continue;
            if (apply_frame(sh, i, &fr, now)) changed = 1;
        }
    }
    issue(sh, now);
    adopt(sh);
    if (!sh->defer_present && sh->have && sh->slide) {
        const char *path = pf_slide_path(sh->slide, pf_slide_shown(sh->slide), sh->portrait);
        if (same_path(sh->shown_path, path))
            pf_slide_note_presented(sh->slide, now);
    }
    if (strcmp(before, pf_show_screen(sh, now)) != 0) changed = 1;
    if (before_id != pf_show_index(sh)) changed = 1;
    if (before_have != sh->have) changed = 1;
    return changed;
}

static void hold_if_deferred(pf_show_t *sh) {
    if (sh && sh->defer_present) sh->hold_prefetch = 1;
}

pf_tap_result_t pf_show_tap(pf_show_t *sh, int64_t now, int x, int y) {
    pf_tap_result_t r;
    if (!sh || !sh->slide) return PF_TAP_IGNORED;
    hold_if_deferred(sh);
    r = pf_slide_zone_tap(sh->slide, now, x, y);
    adopt(sh);
    /* The photo this gesture shows is requested here. Neighbour prefetch
       waits for pf_show_arm_prefetch when the present is deferred. */
    issue(sh, now);
    return r;
}

pf_tap_result_t pf_show_go(pf_show_t *sh, int64_t now, int dir) {
    pf_tap_result_t r;
    if (!sh || !sh->slide || dir == 0) return PF_TAP_IGNORED;
    hold_if_deferred(sh);
    /* Swipes share the side bounce. pf_slide_go itself does not, so a
       queue of go() calls a few milliseconds apart still counts. */
    if (pf_slide_side_dup(sh->slide, now, dir)) return PF_TAP_DROPPED;
    r = pf_slide_go(sh->slide, now, dir);
    if (r == PF_TAP_NEXT || r == PF_TAP_PREV) pf_slide_note_side(sh->slide, now, dir);
    adopt(sh);
    issue(sh, now);
    return r;
}

void pf_show_defer_present(pf_show_t *sh, int on) {
    if (!sh) return;
    sh->defer_present = on ? 1 : 0;
    sh->hold_prefetch = sh->defer_present;
}

void pf_show_arm_prefetch(pf_show_t *sh, int64_t now) {
    if (!sh) return;
    sh->hold_prefetch = 0;
    issue(sh, now);
}

void pf_show_presented(pf_show_t *sh, int64_t now) {
    const char *path;
    if (!sh || !sh->slide || !sh->have) return;
    path = pf_slide_path(sh->slide, pf_slide_shown(sh->slide), sh->portrait);
    if (!same_path(sh->shown_path, path)) return;
    pf_slide_note_presented(sh->slide, now);
}

unsigned pf_show_decode_requests(const pf_show_t *sh) {
    return sh ? sh->decodes : 0;
}

pf_tap_result_t pf_show_button(pf_show_t *sh, int64_t now, int which) {
    pf_tap_result_t r;
    if (!sh || !sh->slide) return PF_TAP_IGNORED;
    hold_if_deferred(sh);
    r = pf_slide_button(sh->slide, now, which);
    adopt(sh);
    issue(sh, now);
    return r;
}
