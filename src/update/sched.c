/* Rooted so a copied translation unit does not pick up the C library header. */
#include "src/update/sched.h"

#include <stdint.h>
#include <string.h>

static uint32_t load_u32(const unsigned char *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

/* v == 0 -> 0. v == 4294967295 -> span. Both ends are inside the span. */
static uint32_t jitter_span(uint32_t v, uint32_t span) {
    if (span == 0) return 0;
    return (uint32_t)(((uint64_t)v * (uint64_t)span) / 4294967295ull);
}

static int64_t sat_add(int64_t now, int64_t add) {
    if (add < 0) return now;
    if (now > INT64_MAX - add) return INT64_MAX;
    return now + add;
}

static void interval_of(const pf_upd_sched_in *in, const unsigned char *j, int64_t *base_out,
                        uint32_t *span_out) {
    int fc = in->state.fail_count;
    if (fc < 0) fc = 0;
    if (fc >= 4) {
        *base_out = PF_UPD_DAY_MS;
        *span_out = PF_UPD_DAY_JITTER_MS;
    } else if (fc == 3) {
        *base_out = PF_UPD_BACKOFF_6H_MS;
        *span_out = 0;
    } else if (fc == 2) {
        *base_out = PF_UPD_BACKOFF_1H_MS;
        *span_out = 0;
    } else if (fc == 1) {
        *base_out = PF_UPD_BACKOFF_15M_MS;
        *span_out = 0;
    } else if (in->state.last_check_wall == 0) {
        *base_out = PF_UPD_FIRST_MS;
        *span_out = PF_UPD_FIRST_JITTER_MS;
    } else {
        *base_out = PF_UPD_DAY_MS;
        *span_out = PF_UPD_DAY_JITTER_MS;
    }
    (void)j;
}

static int in_window(const pf_upd_sched_in *in, uint32_t boot) {
    int64_t day;
    uint32_t mix, start, mins;
    if (in->local_hour < 0 || in->local_hour > 23 || in->local_min < 0 || in->local_min > 59)
        return 0;
    if (in->now_wall < 0) day = 0;
    else day = in->now_wall / 86400;
    mix = (uint32_t)day ^ (uint32_t)((uint64_t)day >> 32) ^ boot;
    start = 2u * 60u + (mix % 60u);
    mins = (uint32_t)in->local_hour * 60u + (uint32_t)in->local_min;
    return mins >= start && mins < start + 120u;
}

void pf_upd_sched(const pf_upd_sched_in *in, pf_upd_sched_out *out) {
    unsigned char zeros[8];
    const unsigned char *j;
    int64_t base = 0;
    uint32_t span = 0;
    int64_t interval;
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->action = PF_UPD_WAIT;
    if (!in) return;
    memset(zeros, 0, sizeof zeros);
    j = in->jitter ? in->jitter : zeros;
    interval_of(in, j, &base, &span);
    interval = base + (int64_t)jitter_span(load_u32(j), span);
    out->interval_ms = interval;
    out->next_check_mono = in->state.next_check_mono;

    /* A tap installs a staged update whenever the UI is idle. It does
       not wait for the window, the clock, the link, or check_on. */
    if (in->tap && in->ui_idle && in->state.staged_ready) {
        out->action = PF_UPD_INSTALL_NOW;
        out->wait_ms = 0;
        return;
    }
    if (in->tap && !in->ui_idle) return;
    if (!in->settings.check_on) {
        if (!in->check_now) return; /* off-check-now */
        /* A manual check while Off still needs the clock, the link, and an idle UI.
           A staged update is offered. Checking does not install it. */
        if (!in->clock_trusted || !in->link_up || in->sync_busy || !in->ui_idle) return;
        if (in->state.staged_ready) {
            out->action = PF_UPD_OFFER_ONLY;
            out->wait_ms = 0;
            return;
        }
        if (in->need_download) {
            out->action = PF_UPD_DOWNLOAD;
            out->wait_ms = 0;
            return;
        }
        out->action = PF_UPD_CHECK;
        out->wait_ms = 0;
        return;
    }

    if (in->state.staged_ready && in->ui_idle && in->clock_trusted) {
        if (!in->settings.tap_only && in_window(in, load_u32(j + 4)) &&
            /* mutation-anchor: touch-blocks-install */
            in->ms_since_input >= (int64_t)PF_UPD_TOUCH_IDLE_MS) {
            /* mutation-anchor: touch-blocks-install-end */
            out->action = PF_UPD_INSTALL_NOW;
            out->wait_ms = 0;
            return;
        }
        out->action = PF_UPD_OFFER_ONLY;
        out->wait_ms = 0;
        return;
    }

    if (!in->clock_trusted || !in->link_up || in->sync_busy || !in->ui_idle) return;

    if (in->need_download && !in->state.staged_ready) {
        out->action = PF_UPD_DOWNLOAD;
        out->wait_ms = 0;
        return;
    }

    if (!in->check_now && in->state.next_check_mono == 0) {
        out->wait_ms = interval;
        out->next_check_mono = sat_add(in->now_mono_ms, interval);
        return;
    }
    if (!in->check_now && in->now_mono_ms < in->state.next_check_mono) {
        out->wait_ms = in->state.next_check_mono - in->now_mono_ms;
        return;
    }
    out->action = PF_UPD_CHECK;
    out->wait_ms = 0;
}
