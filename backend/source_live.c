#define _GNU_SOURCE
#include "source_live.h"

#include "config.h"
#ifdef PF_DEV_HOOK
#include "dev_hook.h"
#endif
#include "share_link.h"
#include "share_secret.h"
#include "src/net/clock.h"
#include "src/net/tls.h"
#include "status.h"
#include "source_photos.h"
#include "store.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_t g_th;
static int g_have_th;
static atomic_int g_done;
static atomic_int g_cancel;
static atomic_int g_result_i;
static char g_pend_url[257];
static char g_pend_pw[65];
static char g_pend_id[64];
static char g_pend_host[254];
static char g_photo[512];
static int g_trust_self;
static char g_trust_id[64];
static char g_fact_presented[96];
static int g_fact_photos = -1;
#ifdef PF_TEST
static pf_sy_cfg g_point;
static int g_have_point;
#endif

static void wipe_mem(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}

static const char *result_name(be_link_result_t r) {
    switch (r) {
    case BE_LINK_OK: return "ok";
    case BE_LINK_NOT_SHARE: return "not_share_link";
    case BE_LINK_UNSUPPORTED: return "unsupported";
    case BE_LINK_BAD_PASSWORD: return "bad_password";
    case BE_LINK_INVALID: return "link_invalid_or_expired";
    case BE_LINK_RELAY: return "relay_unavailable";
    case BE_LINK_CERT: return "cert_invalid";
    case BE_LINK_NO_WIFI: return "no_wifi";
    case BE_LINK_UNREACHABLE: return "unreachable";
    case BE_LINK_SELFSIGNED: return "selfsigned";
    case BE_LINK_CLOCK: return "clock_closed";
    default: return "none";
    }
}

static void log_result(be_link_result_t r, const char *host) {
    fprintf(stderr, "pf1007: source result=%s host=%s\n", result_name(r),
            host && host[0] ? host : "-");
}

static int cancel_cb(void) { return atomic_load(&g_cancel) != 0; }

static be_link_result_t map_sy(int st) {
    if (st == PF_SY_OK || st == PF_SY_STORAGE_FULL) return BE_LINK_OK;
    if (st == PF_SY_WRONG_PASSWORD) return BE_LINK_BAD_PASSWORD;
    if (st == PF_SY_AUTH_FAILED) return BE_LINK_INVALID;
    if (st == PF_SY_TLS_FAILED)
        return pf_tls_verify_was_selfsigned() ? BE_LINK_SELFSIGNED : BE_LINK_CERT;
    if (st == PF_SY_NO_RESOLVER) return BE_LINK_NO_WIFI;
    if (st == PF_SY_NOT_SUPPORTED) return BE_LINK_UNSUPPORTED;
    if (st == PF_SY_GOFILE || st == PF_SY_BAD_CONFIG) return BE_LINK_NOT_SHARE;
    if (st == PF_SY_RELAY) return BE_LINK_RELAY;
    if (st == PF_SY_CLOCK_CLOSED) return BE_LINK_CLOCK;
    return BE_LINK_UNREACHABLE;
}

static void *worker(void *arg) {
    pf_sy_cfg *cfg = arg;
    int st;
    be_link_result_t mapped;
    pf_config_remove("synology.state");
    st = pf_synology_sync_once(cfg);
    mapped = map_sy(st);
    g_fact_photos = pf_synology_last_total();
    if (pf_tls_leaf_grouped(g_fact_presented, sizeof g_fact_presented) != 0)
        g_fact_presented[0] = 0;
    free(cfg);
    atomic_store(&g_result_i, (int)mapped);
    atomic_store(&g_done, 1);
    return NULL;
}

static void join_th(void) {
    if (!g_have_th) return;
    pthread_join(g_th, NULL);
    g_have_th = 0;
}

static void finish_immediate(be_link_result_t r, const char *host) {
    atomic_store(&g_cancel, 0);
    atomic_store(&g_result_i, (int)r);
    atomic_store(&g_done, 1);
    log_result(r, host);
}

#ifdef PF_TEST
static void apply_point(pf_sy_cfg *cfg) {
    if (!g_have_point) return;
    if (g_point.qc_host[0])
        snprintf(cfg->qc_host, sizeof cfg->qc_host, "%s", g_point.qc_host);
    if (g_point.relay_host[0])
        snprintf(cfg->relay_host, sizeof cfg->relay_host, "%s", g_point.relay_host);
    if (g_point.https_port > 0) cfg->https_port = g_point.https_port;
    if (g_point.ntp_port > 0) cfg->ntp_port = g_point.ntp_port;
    if (g_point.resolv_path[0])
        snprintf(cfg->resolv_path, sizeof cfg->resolv_path, "%s", g_point.resolv_path);
    if (g_point.photo_dir[0])
        snprintf(cfg->photo_dir, sizeof cfg->photo_dir, "%s", g_point.photo_dir);
}
#endif

static void choose_photo(pf_sy_cfg *cfg) {
    if (cfg->photo_dir[0]) return;
    if (pf_synology_copy_photo_dir(cfg->photo_dir, sizeof cfg->photo_dir) == 0 &&
        cfg->photo_dir[0])
        return;
    pf_config_resolve_photo_dir(NULL, cfg->photo_dir, sizeof cfg->photo_dir);
}

#ifdef PF_TEST
void pf_source_live_test_point(const pf_sy_cfg *over) {
    memset(&g_point, 0, sizeof g_point);
    g_have_point = 0;
    if (!over) return;
    g_point = *over;
    wipe_mem(g_point.password, sizeof g_point.password);
    g_have_point = 1;
}
#endif

static void id_file(char *dst, size_t n, const char *id) {
    char safe[64];
    size_t i = 0;
    const char *p = id ? id : "";
    for (; *p && i + 1 < sizeof safe; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        safe[i++] = ok ? c : '_';
    }
    safe[i] = 0;
    snprintf(dst, n, "secrets/synology-%s.conf", safe);
}

static int secret_blocked(void) {
    char buf[8];
    int rc = pf_share_secret_read("secrets/synology.conf", buf, sizeof buf, NULL);
    wipe_mem(buf, sizeof buf);
    return rc == -2;
}

static int secret_qc(char *id, size_t n) {
    char buf[512];
    char *line;
    char *nl;
    pf_share_link_t link;
    size_t len = 0;
    int rc = pf_share_secret_read("secrets/synology.conf", buf, sizeof buf, &len);
    if (rc != 0) return rc;
    line = strstr(buf, "share_url=");
    if (!line) {
        wipe_mem(buf, sizeof buf);
        return -1;
    }
    line += 10;
    nl = strchr(line, '\n');
    if (nl) *nl = 0;
    if (pf_share_link_normalize(line, &link) != PF_LINK_OK) {
        wipe_mem(buf, sizeof buf);
        return -1;
    }
    snprintf(id, n, "%s", link.qc_id);
    wipe_mem(buf, sizeof buf);
    return 0;
}

be_status_t pf_source_live_check_link(const char *url, const char *password) {
    pf_share_link_t link;
    pf_link_status_t fmt;
    pf_sy_cfg *cfg;
    size_t pw_n;
    if (!url) return BE_BAD_INPUT;
    if (!password) password = "";
    pw_n = strlen(password);
    if (pw_n > 64) return BE_BAD_INPUT;
    atomic_store(&g_cancel, 1);
    join_th();
    atomic_store(&g_cancel, 0);
    atomic_store(&g_done, 0);
    atomic_store(&g_result_i, (int)BE_LINK_NONE);
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    g_pend_url[0] = 0;
    g_pend_id[0] = 0;
    g_pend_host[0] = 0;
    g_fact_presented[0] = 0;
    g_fact_photos = -1;
    fmt = pf_share_link_normalize(url, &link);
    if (fmt != PF_LINK_OK) {
        be_link_result_t r =
            (fmt == PF_LINK_NOT_SUPPORTED) ? BE_LINK_UNSUPPORTED : BE_LINK_NOT_SHARE;
        finish_immediate(r, "-");
        return BE_OK;
    }
    snprintf(g_pend_url, sizeof g_pend_url, "%s", link.url);
    memcpy(g_pend_pw, password, pw_n + 1);
    snprintf(g_pend_id, sizeof g_pend_id, "%s", link.qc_id);
    snprintf(g_pend_host, sizeof g_pend_host, "%s", link.host);
    if (be_wifi_drives_link() && !be_wifi_link_up()) {
        finish_immediate(BE_LINK_NO_WIFI, g_pend_host);
        return BE_OK;
    }
    cfg = calloc(1, sizeof *cfg);
    if (!cfg) {
        finish_immediate(BE_LINK_UNREACHABLE, g_pend_host);
        return BE_OK;
    }
    snprintf(cfg->qc_id, sizeof cfg->qc_id, "%s", link.qc_id);
    snprintf(cfg->sharing_id, sizeof cfg->sharing_id, "%s", link.code);
    memcpy(cfg->password, password, pw_n + 1);
    cfg->refresh_s = 900;
    cfg->cancel = cancel_cb;
#ifdef PF_TEST
    apply_point(cfg);
#endif
    choose_photo(cfg);
    snprintf(g_photo, sizeof g_photo, "%s", cfg->photo_dir);
#ifdef PF_DEV_HOOK
    {
        int link = 0;
        if (pf_dev_fault_take_link(&link)) {
            wipe_mem(cfg->password, sizeof cfg->password);
            free(cfg);
            finish_immediate((be_link_result_t)link, g_pend_host);
            return BE_OK;
        }
    }
#endif
    if (pthread_create(&g_th, NULL, worker, cfg) != 0) {
        wipe_mem(cfg->password, sizeof cfg->password);
        free(cfg);
        finish_immediate(BE_LINK_UNREACHABLE, g_pend_host);
        return BE_OK;
    }
    g_have_th = 1;
    return BE_OK;
}

int pf_source_live_check_poll(int64_t now_ms, be_link_result_t *result) {
    (void)now_ms;
    if (!atomic_load(&g_done)) return 0;
    if (g_have_th) {
        pthread_join(g_th, NULL);
        g_have_th = 0;
        log_result((be_link_result_t)atomic_load(&g_result_i), g_pend_host);
    }
    if (result) *result = (be_link_result_t)atomic_load(&g_result_i);
    if ((be_link_result_t)atomic_load(&g_result_i) != BE_LINK_OK)
        wipe_mem(g_pend_pw, sizeof g_pend_pw);
    return 1;
}

void pf_source_live_link_facts(be_link_facts_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->photos = -1;
    if (g_pend_host[0]) snprintf(out->host, sizeof out->host, "%s", g_pend_host);
    if (g_fact_photos >= 0) out->photos = g_fact_photos;
    if (g_fact_presented[0])
        snprintf(out->presented, sizeof out->presented, "%s", g_fact_presented);
}

int pf_source_live_test_pw_clear(void) {
    size_t i;
    for (i = 0; i < sizeof g_pend_pw; i++) {
        if (g_pend_pw[i]) return 0;
    }
    return 1;
}

void pf_source_live_check_cancel(void) {
    atomic_store(&g_cancel, 1);
    join_th();
    atomic_store(&g_done, 0);
    atomic_store(&g_result_i, (int)BE_LINK_NONE);
    atomic_store(&g_cancel, 0);
    wipe_mem(g_pend_url, sizeof g_pend_url);
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    g_pend_id[0] = 0;
    g_pend_host[0] = 0;
}

be_status_t pf_source_live_add(const char *url, const char *password) {
    pf_share_link_t link;
    char extra[192];
    be_source_t row;
    be_link_result_t got;
    if (!url) return BE_ERR;
    if (!password) password = "";
    if (!atomic_load(&g_done)) return BE_ERR;
    got = (be_link_result_t)atomic_load(&g_result_i);
    if (got != BE_LINK_OK) return BE_ERR;
    if (pf_share_link_normalize(url, &link) != PF_LINK_OK) return BE_ERR;
    if (strcmp(link.url, g_pend_url) != 0 || strcmp(password, g_pend_pw) != 0) return BE_ERR;
    if (secret_blocked()) {
        fprintf(stderr, "pf1007: source secret refused\n");
        return BE_ERR;
    }
    if (pf_share_secret_write("secrets/synology.conf", link.url, password) != 0) return BE_ERR;
    id_file(extra, sizeof extra, link.qc_id);
    pf_config_remove(extra);
    memset(&row, 0, sizeof row);
    snprintf(row.id, sizeof row.id, "%s", link.qc_id);
    snprintf(row.kind, sizeof row.kind, "synology");
    snprintf(row.title, sizeof row.title, "%s", link.qc_id);
    snprintf(row.host, sizeof row.host, "%s", link.host);
    if (pf_store_source_touch_gen(&row) != 0) {
        pf_config_remove("secrets/synology.conf");
        return BE_ERR;
    }
    if (pf_store_source_upsert(&row) != 0) {
        pf_config_remove("secrets/synology.conf");
        return BE_ERR;
    }
    if (pf_share_cache_write(link.qc_id, "source\n") != 0) return BE_ERR;
    g_trust_self = 0;
    g_trust_id[0] = 0;
    wipe_mem(g_pend_pw, sizeof g_pend_pw);
    return BE_OK;
}

static void promote_next(void) {
    be_source_t list[32];
    char rel[192];
    char buf[512];
    size_t len = 0;
    int n = 0;
    int rc;
    if (pf_store_sources(list, 32, &n) != 0 || n < 1) return;
    id_file(rel, sizeof rel, list[0].id);
    rc = pf_share_secret_read(rel, buf, sizeof buf, &len);
    if (rc != 0) {
        wipe_mem(buf, sizeof buf);
        return;
    }
    if (pf_config_write("secrets/synology.conf", buf, len, 1) != 0) {
        wipe_mem(buf, sizeof buf);
        return;
    }
    wipe_mem(buf, sizeof buf);
    pf_config_remove(rel);
}

static void scrub_live_secrets(const char *id, int *owns_out) {
    char pid[64];
    char rel[192];
    int owns = 0;
    int rc = secret_qc(pid, sizeof pid);
    if (rc == -2) {
        fprintf(stderr, "pf1007: source secret refused\n");
        pf_config_remove("secrets/synology.conf");
        owns = 1;
        rc = -1;
    }
    if (rc == 0 && id && strcmp(pid, id) == 0) {
        owns = 1;
        pf_config_remove("secrets/synology.conf");
    }
    id_file(rel, sizeof rel, id);
    pf_config_remove(rel);
    pf_store_secret_del("src", id);
    if (owns_out) *owns_out = owns;
}

static void cache_mark_live(const char *id, int keep_photos) {
    char crel[128];
    char safe[64];
    size_t i = 0;
    const char *p = id ? id : "";
    for (; *p && i + 1 < sizeof safe; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '-' || c == '_';
        safe[i++] = ok ? c : '_';
    }
    safe[i] = 0;
    snprintf(crel, sizeof crel, "cache/%s", safe);
    if (keep_photos) pf_share_cache_write(id, "kept\n");
    else pf_config_remove(crel);
}

static void clear_trust(const char *id) {
    if (id && strcmp(g_trust_id, id) == 0) {
        g_trust_id[0] = 0;
        g_trust_self = 0;
    }
}

be_status_t pf_source_live_drop(const char *id, int keep_photos) {
    int owns = 0;
    int pr;
    if (!id || !id[0]) return BE_BAD_INPUT;
    if (pf_store_source_find(id, NULL) != 0) return BE_NOT_FOUND;
    if (!keep_photos && pf_source_photos_arm_sy_root(id) != 0) return BE_ERR;
    scrub_live_secrets(id, &owns);
    clear_trust(id);
    if (keep_photos) {
        if (pf_source_photos_keep_source(id) != 0) return BE_ERR;
        if (pf_store_source_remove(id) != 0) return BE_ERR;
        if (owns) promote_next();
        cache_mark_live(id, 1);
        return BE_OK;
    }
    pr = pf_source_photos_remove(id);
    cache_mark_live(id, 0);
    if (pr == 0) {
        if (pf_store_source_remove(id) != 0) return BE_ERR;
        if (owns) promote_next();
        return BE_OK;
    }
    if (pr == -2) return BE_LIMIT;
    if (pr < 0) return BE_ERR;
    return BE_OK;
}

void pf_source_live_recover(const char *id) {
    if (!id || !id[0]) return;
    if (pf_store_source_find(id, NULL) == 0) {
        pf_source_live_drop(id, 0);
        return;
    }
    scrub_live_secrets(id, NULL);
    clear_trust(id);
    pf_source_photos_remove(id);
}

static void fill_tail(const char *url, char *dst, size_t n) {
    const char *s = url ? url : "";
    size_t len;
    if (strncmp(s, "https://", 8) == 0) s += 8;
    len = strlen(s);
    if (n == 0) return;
    if (len + 1 <= n) {
        snprintf(dst, n, "%s", s);
        return;
    }
    if (n < 4) {
        dst[0] = 0;
        return;
    }
    snprintf(dst, n, "…%s", s + (len - (n - 4)));
}

static int count_photos(const char *dir) {
    char path[700];
    FILE *f;
    char line[512];
    int n = 0;
    if (!dir || !dir[0]) return 0;
    snprintf(path, sizeof path, "%s/synology.index", dir);
    f = fopen(path, "rb");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "owner\t", 6) == 0) continue;
        if (strchr(line, '\t')) n++;
    }
    fclose(f);
    return n;
}

static void load_sync_file(pf_sync_file_t *f) {
    char path[700];
    const char *dir = pf_config_dir();
    memset(f, 0, sizeof *f);
    f->in_progress = -1;
    f->total = -1;
    f->kind = PF_STATUS_MISSING;
    if (!dir || !dir[0]) return;
    snprintf(path, sizeof path, "%s/synology.state", dir);
    pf_sync_file_load(path, pf_clock_now(), f);
}

static void read_link_tail(int *has_pw, char *tail, size_t tail_n) {
    char buf[512];
    char *u;
    char *p;
    char *nl;
    size_t len = 0;
    *has_pw = 0;
    if (tail && tail_n) tail[0] = 0;
    if (pf_share_secret_read("secrets/synology.conf", buf, sizeof buf, &len) != 0) return;
    u = strstr(buf, "share_url=");
    p = strstr(buf, "\npassword=");
    if (!p) p = strstr(buf, "password=");
    if (u && tail && tail_n) {
        u += 10;
        nl = strchr(u, '\n');
        if (nl) *nl = 0;
        fill_tail(u, tail, tail_n);
    }
    if (p) {
        if (*p == '\n') p++;
        if (strncmp(p, "password=", 9) == 0) p += 9;
        nl = strchr(p, '\n');
        if (nl) *nl = 0;
        *has_pw = p[0] ? 1 : 0;
    }
    wipe_mem(buf, sizeof buf);
}

be_status_t pf_source_live_status(const char *id, be_source_status_t *out) {
    be_source_t row;
    pf_sync_file_t file;
    char pid[64];
    int has_pw = 0;
    int owns = 0;
    int checking;
    int photos = 0;
    int on_frame = 0;
    int known = 0;
    be_sync_t sync = BE_SYNC_READY;
    if (!id || !id[0] || !out) return BE_BAD_INPUT;
    memset(out, 0, sizeof *out);
    out->progress_permille = -1;
    if (pf_store_source_find(id, &row) != 0) return BE_NOT_FOUND;
    if (secret_qc(pid, sizeof pid) == 0 && strcmp(pid, id) == 0) owns = 1;
    memset(&file, 0, sizeof file);
    file.in_progress = -1;
    file.total = -1;
    file.kind = PF_STATUS_MISSING;
    if (owns) load_sync_file(&file);
    checking = g_have_th && !atomic_load(&g_done) && strcmp(id, g_pend_id) == 0;
    known = file.kind != PF_STATUS_MISSING && file.kind != PF_STATUS_CORRUPT;
    if (checking) sync = BE_SYNC_CHECKING;
    else if (owns && (pf_synology_pass_busy() || (known && file.syncing))) sync = BE_SYNC_SYNCING;
    else if (owns && known && strcmp(file.state, "storage_full") == 0) sync = BE_SYNC_FULL;
    else if (owns && known && strcmp(file.state, "ok") == 0 && file.photo_problem)
        sync = BE_SYNC_PROBLEM;
    else if (owns && file.kind == PF_STATUS_CORRUPT) sync = BE_SYNC_PROBLEM;
    else if (owns && known && strcmp(file.state, "ok") != 0 && file.state[0]) sync = BE_SYNC_PROBLEM;
    else sync = BE_SYNC_READY;
#ifdef PF_DEV_HOOK
    /* A seeded source with no fault stays Ready. An armed failure stays a
       problem even when the fetcher rewrites the file. */
    if (owns && pf_dev_seed_healthy()) sync = BE_SYNC_READY;
    else if (owns && pf_dev_fault_sync_problem() == 1) sync = BE_SYNC_PROBLEM;
#endif
    if (owns) read_link_tail(&has_pw, out->link_tail, sizeof out->link_tail);
    if (owns && g_photo[0] &&
        (sync == BE_SYNC_READY || sync == BE_SYNC_FULL || sync == BE_SYNC_PROBLEM ||
         sync == BE_SYNC_SYNCING)) {
        pf_lib_counts_t counts;
        photos = count_photos(g_photo);
        if (pf_lib_counts(g_photo, &counts) == 0) on_frame = counts.ready;
    }
    out->sync = sync;
    out->has_password = has_pw;
    snprintf(out->cert, sizeof out->cert, "%s",
             (g_trust_self && strcmp(g_trust_id, id) == 0) ? "Own certificate"
                                                           : "Valid · name matches");
    if (sync == BE_SYNC_CHECKING) snprintf(out->status_line, sizeof out->status_line, "Checking");
    else if (sync == BE_SYNC_SYNCING) snprintf(out->status_line, sizeof out->status_line, "Syncing");
    else if (sync == BE_SYNC_PROBLEM || sync == BE_SYNC_FULL)
        snprintf(out->status_line, sizeof out->status_line, "Problem");
    else snprintf(out->status_line, sizeof out->status_line, "Ready");
    if (sync == BE_SYNC_CHECKING) {
        snprintf(out->subtitle, sizeof out->subtitle, "Synology NAS · checking");
    } else if (sync == BE_SYNC_SYNCING) {
        pf_status_syncing_line(file.in_progress, file.total, out->subtitle, sizeof out->subtitle);
        snprintf(out->copy_line, sizeof out->copy_line, "%s", out->subtitle);
        if (file.in_progress >= 0 && file.total > 0) {
            pf_status_progress_count(file.in_progress, file.total, out->progress_count,
                                     sizeof out->progress_count);
            out->progress_permille = pf_status_progress_permille(file.in_progress, file.total);
        }
    } else if (sync == BE_SYNC_FULL) {
        pf_status_full_status(out->detail, sizeof out->detail);
        if (file.total > 0) {
            char mid[64];
            int shown = on_frame > 0 ? on_frame : photos;
            pf_status_full_photos_line(shown, file.total, out->photos_line, sizeof out->photos_line);
            pf_status_progress_count(shown, file.total, mid, sizeof mid);
            if (mid[0])
                snprintf(out->subtitle, sizeof out->subtitle, "Frame is full \xc2\xb7 %s", mid);
            else
                snprintf(out->subtitle, sizeof out->subtitle, "The frame is full");
        } else {
            snprintf(out->subtitle, sizeof out->subtitle, "The frame is full");
        }
    } else if (sync == BE_SYNC_PROBLEM) {
        if (file.photo_problem && file.last_ok > 0 && file.skip_n > 0)
            pf_status_ready_line(photos, file.last_ok, pf_clock_now(), file.skip_n,
                                 out->subtitle, sizeof out->subtitle);
        else
            snprintf(out->subtitle, sizeof out->subtitle, "Problem");
    } else if (file.last_ok > 0) {
        pf_status_ready_line(photos, file.last_ok, pf_clock_now(), 0, out->subtitle,
                             sizeof out->subtitle);
    } else {
        pf_status_ready_line(photos, 0, 0, 0, out->subtitle, sizeof out->subtitle);
    }
    (void)row;
    return BE_OK;
}
