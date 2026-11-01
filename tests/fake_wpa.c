#define _GNU_SOURCE
#include "fake_wpa.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { FAKE_NETS = 16, FAKE_LOG = 4096 };

typedef struct {
    int id;
    int used;
    char ssid[64];
    char psk[80];
    int open_net;
    int disabled;
    int dbm;
    int prio;
} fake_net_t;

typedef struct {
    int used;
    char ssid[64];
    int dbm;
} fake_dbm_t;

typedef struct {
    int used;
    char ssid[64];
    int visible;
} fake_vis_t;

struct fake_wpa {
    int fd;
    char path[108];
    char conf[384];
    char reapply[384];
    int have_re;
    time_t re_sec;
    long re_nsec;
    int mode;
    /* WRONG or SILENT applies to the next reapply only. The revert touch
       after that attempt loads the restored file. */
    int fault_fresh;
    int hold_scan;
    int scan_waiting;
    int next_id;
    fake_net_t nets[FAKE_NETS];
    int nnets;
    int completed;
    int stay_down;
    char cur_ssid[64];
    int announced;
    struct sockaddr_un cmd_peer;
    socklen_t cmd_len;
    int have_cmd;
    struct sockaddr_un mon_peer;
    socklen_t mon_len;
    int have_mon;
    char log[FAKE_LOG];
    int loaded;
    char loaded_ssid[FAKE_NETS][64];
    int loaded_prio[FAKE_NETS];
    /* Test signal. Equal priority follows this, then the scan table, else -80. */
    fake_dbm_t dbm_over[8];
    /* 0 hides the AP. No entry means visible. Hidden is not disabled. */
    fake_vis_t vis[8];
    /* 1: the next reapply ignores the marker and ignores chosen priority. */
    int ignore_marker;
};

static const char k_scan[] =
    "bssid / frequency / signal level / flags / ssid\n"
    "02:00:00:00:00:01\t2412\t-30\t[WPA2-PSK-CCMP][ESS]\tSmith Home\n"
    "02:00:00:00:00:02\t5180\t-40\t[WPA2-PSK-CCMP][ESS]\tSmith Home 5G\n"
    "02:00:00:00:00:03\t2412\t-50\t[WPA2-SAE-CCMP][ESS]\tNguyen-WPA3\n"
    "02:00:00:00:00:04\t2437\t-55\t[WPA2-PSK-CCMP][ESS]\tNETGEAR-42\n"
    "02:00:00:00:00:05\t2412\t-60\t[ESS]\tOpen Guest\n"
    "02:00:00:00:00:06\t2412\t-65\t[WPA2-PSK-CCMP][ESS]\tCabin\n"
    "02:00:00:00:00:07\t2462\t-70\t[WPA2-PSK-CCMP][ESS]\tOffice\n"
    "02:00:00:00:00:08\t5180\t-75\t[WPA2-PSK-CCMP][ESS]\tLab\n";

static void log_line(fake_wpa_t *w, const char *line) {
    size_t n;
    if (!w || !line) return;
    n = strlen(w->log);
    if (n + 1 >= sizeof w->log) return;
    snprintf(w->log + n, sizeof w->log - n, "%s\n", line);
}

static void send_to(fake_wpa_t *w, const struct sockaddr_un *peer, socklen_t len, const char *text) {
    if (!w || w->fd < 0 || !peer || !text || len == 0) return;
    sendto(w->fd, text, strlen(text), 0, (struct sockaddr *)peer, len);
}

static void reply(fake_wpa_t *w, const char *text) {
    if (w->have_cmd) send_to(w, &w->cmd_peer, w->cmd_len, text);
}

static void event(fake_wpa_t *w, const char *text) {
    if (w->have_mon) send_to(w, &w->mon_peer, w->mon_len, text);
    else if (w->have_cmd) send_to(w, &w->cmd_peer, w->cmd_len, text);
}

static fake_net_t *net_by_id(fake_wpa_t *w, int id) {
    int i;
    for (i = 0; i < w->nnets; i++) {
        if (w->nets[i].used && w->nets[i].id == id) return &w->nets[i];
    }
    return NULL;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int hex64(const char *s) {
    int i;
    if (!s) return 0;
    for (i = 0; i < 64; i++) if (hex_nibble(s[i]) < 0) return 0;
    return s[64] == 0 || s[64] == '\n' || s[64] == '\r' || s[64] == ' ';
}

static void decode_ssid(char *dst, size_t cap, const char *hex) {
    size_t n = 0;
    if (!dst || cap == 0) return;
    dst[0] = 0;
    if (!hex) return;
    while (hex[0] && hex[1] && n + 1 < cap) {
        int a = hex_nibble(hex[0]);
        int b = hex_nibble(hex[1]);
        if (a < 0 || b < 0) break;
        dst[n++] = (char)((a << 4) | b);
        hex += 2;
    }
    dst[n] = 0;
}

static int field_bad(const char *v) {
    if (!v) return 1;
    if (strchr(v, '"') || strchr(v, '}') || strchr(v, '#') || strpbrk(v, " \t")) return 1;
    return 0;
}

static int ssid_ok(const char *v) {
    size_t n;
    size_t i;
    if (!v || field_bad(v)) return 0;
    n = strlen(v);
    if (n < 2 || n > 64 || (n % 2) != 0) return 0;
    for (i = 0; i < n; i++) {
        char c = v[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

static int psk_ok(const char *v) {
    size_t i;
    if (!v || strlen(v) != 64 || field_bad(v)) return 0;
    for (i = 0; i < 64; i++) {
        char c = v[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    return 1;
}

typedef struct {
    int bad;
    char why[16];
    char ssid_hex[80];
    char key_mgmt[32];
    char psk[80];
    char chosen[80];
    int have_ssid;
    int have_mgmt;
    int have_psk;
    int have_chosen;
} fake_blk_t;

static void blk_clear(fake_blk_t *b) {
    memset(b, 0, sizeof *b);
}

/* A good block lands in the temp set. Two chosen=1 blocks refuse the file. */
static void commit_block(fake_wpa_t *w, fake_blk_t *b, int block_no,
                         char tmp_ssid[][64], int *tmp_prio, int *tmp_n,
                         int *chosen_n, int *refused) {
    if (!b->bad) {
        if (!b->have_ssid || !ssid_ok(b->ssid_hex)) {
            b->bad = 1;
            snprintf(b->why, sizeof b->why, "ssid_hex");
        } else if (!b->have_mgmt ||
                   (strcmp(b->key_mgmt, "NONE") != 0 && strcmp(b->key_mgmt, "WPA-PSK") != 0)) {
            b->bad = 1;
            snprintf(b->why, sizeof b->why, "key_mgmt");
        } else if (strcmp(b->key_mgmt, "WPA-PSK") == 0 && (!b->have_psk || !psk_ok(b->psk))) {
            b->bad = 1;
            snprintf(b->why, sizeof b->why, "psk");
        } else if (strcmp(b->key_mgmt, "NONE") == 0 && b->have_psk) {
            b->bad = 1;
            snprintf(b->why, sizeof b->why, "psk");
        } else if (b->have_chosen && strcmp(b->chosen, "1") != 0) {
            b->bad = 1;
            snprintf(b->why, sizeof b->why, "chosen");
        }
    }
    if (b->bad) {
        char msg[64];
        snprintf(msg, sizeof msg, "wpa-gen skip block %d %s", block_no, b->why[0] ? b->why : "extra");
        log_line(w, msg);
        return;
    }
    if (b->have_chosen) {
        (*chosen_n)++;
        if (*chosen_n > 1) *refused = 1;
    }
    if (*refused || *tmp_n >= FAKE_NETS) return;
    decode_ssid(tmp_ssid[*tmp_n], sizeof tmp_ssid[0], b->ssid_hex);
    tmp_prio[*tmp_n] = b->have_chosen ? 2 : 1;
    (*tmp_n)++;
}

/* wifi.conf v=1 rules from docs/HOOKS.md. A bad block is logged and skipped.
   0 commits the temp set (a bad header or a missing file commits empty).
   -1 is duplicate chosen=1: the loaded set is left as it was. */
static int reload_conf(fake_wpa_t *w) {
    FILE *f;
    char line[256];
    int saw_ver = 0;
    int in_block = 0;
    int block_no = 0;
    int bad_header = 0;
    int refused = 0;
    int chosen_n = 0;
    int tmp_n = 0;
    char tmp_ssid[FAKE_NETS][64];
    int tmp_prio[FAKE_NETS];
    fake_blk_t blk;
    int i;

    if (!w->conf[0]) {
        w->loaded = 0;
        return 0;
    }
    f = fopen(w->conf, "r");
    if (!f) {
        w->loaded = 0;
        return 0;
    }
    blk_clear(&blk);
    memset(tmp_ssid, 0, sizeof tmp_ssid);
    memset(tmp_prio, 0, sizeof tmp_prio);

    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        char *eq;
        if (nl) *nl = 0;
        if (line[0] && line[strlen(line) - 1] == '\r') line[strlen(line) - 1] = 0;
        if (!saw_ver) {
            if (line[0] == 0) continue;
            saw_ver = 1;
            if (strcmp(line, "v=1") != 0) {
                bad_header = 1;
                break;
            }
            continue;
        }
        if (!in_block) {
            if (line[0] == 0) continue;
            if (strcmp(line, "network") == 0) {
                in_block = 1;
                block_no++;
                blk_clear(&blk);
            }
            continue;
        }
        if (strcmp(line, "network") == 0 || line[0] == 0) {
            commit_block(w, &blk, block_no, tmp_ssid, tmp_prio, &tmp_n, &chosen_n, &refused);
            if (line[0] == 0) {
                in_block = 0;
                continue;
            }
            in_block = 1;
            block_no++;
            blk_clear(&blk);
            continue;
        }
        eq = strchr(line, '=');
        if (!eq) {
            blk.bad = 1;
            if (!blk.why[0]) snprintf(blk.why, sizeof blk.why, "extra");
            continue;
        }
        *eq = 0;
        if (strcmp(line, "ssid_hex") != 0 && strcmp(line, "key_mgmt") != 0 &&
            strcmp(line, "psk") != 0 && strcmp(line, "chosen") != 0) {
            blk.bad = 1;
            if (!blk.why[0]) snprintf(blk.why, sizeof blk.why, "extra");
            continue;
        }
        if ((strcmp(line, "ssid_hex") == 0 && blk.have_ssid) ||
            (strcmp(line, "key_mgmt") == 0 && blk.have_mgmt) ||
            (strcmp(line, "psk") == 0 && blk.have_psk) ||
            (strcmp(line, "chosen") == 0 && blk.have_chosen)) {
            blk.bad = 1;
            if (!blk.why[0]) snprintf(blk.why, sizeof blk.why, "duplicate");
            continue;
        }
        if (strcmp(line, "ssid_hex") == 0) {
            blk.have_ssid = 1;
            snprintf(blk.ssid_hex, sizeof blk.ssid_hex, "%s", eq + 1);
        } else if (strcmp(line, "key_mgmt") == 0) {
            blk.have_mgmt = 1;
            snprintf(blk.key_mgmt, sizeof blk.key_mgmt, "%s", eq + 1);
        } else if (strcmp(line, "psk") == 0) {
            blk.have_psk = 1;
            snprintf(blk.psk, sizeof blk.psk, "%s", eq + 1);
        } else {
            blk.have_chosen = 1;
            snprintf(blk.chosen, sizeof blk.chosen, "%s", eq + 1);
        }
    }
    if (in_block && !bad_header)
        commit_block(w, &blk, block_no, tmp_ssid, tmp_prio, &tmp_n, &chosen_n, &refused);
    fclose(f);
    if (bad_header) {
        w->loaded = 0;
        return 0;
    }
    if (refused || chosen_n > 1) {
        log_line(w, "wpa-gen refuse duplicate-chosen");
        return -1;
    }
    w->loaded = tmp_n;
    for (i = 0; i < tmp_n; i++) {
        snprintf(w->loaded_ssid[i], sizeof w->loaded_ssid[i], "%s", tmp_ssid[i]);
        w->loaded_prio[i] = tmp_prio[i];
    }
    return 0;
}

/* Signal from the canned scan. Unknown names are -80. A higher number is stronger. */
static int scan_dbm(const char *ssid) {
    const char *p;
    size_t nlen;
    if (!ssid || !ssid[0]) return -80;
    nlen = strlen(ssid);
    p = k_scan;
    while ((p = strchr(p, '\n')) != NULL) {
        const char *line = p + 1;
        const char *tab;
        int field = 0;
        const char *sig = NULL;
        const char *name = NULL;
        if (!*line) break;
        for (tab = line; *tab && *tab != '\n'; tab++) {
            if (*tab == '\t') {
                field++;
                if (field == 2) sig = tab + 1;
                if (field == 4) name = tab + 1;
            }
        }
        if (name && sig) {
            size_t n = strcspn(name, "\n");
            if (n == nlen && memcmp(name, ssid, n) == 0) return atoi(sig);
        }
        p = line;
    }
    return -80;
}

static int net_dbm(const fake_wpa_t *w, const char *ssid) {
    int i;
    if (!w || !ssid) return -80;
    for (i = 0; i < 8; i++) {
        if (w->dbm_over[i].used && strcmp(w->dbm_over[i].ssid, ssid) == 0)
            return w->dbm_over[i].dbm;
    }
    return scan_dbm(ssid);
}

/* Digits, then end or whitespace. 0abc and x0 are not ids. */
static int decimal_id(const char *s, int *id) {
    int v = 0;
    if (!s || !id || *s < '0' || *s > '9') return 0;
    while (*s >= '0' && *s <= '9') {
        if (v > 1000000) return 0;
        v = v * 10 + (*s - '0');
        s++;
    }
    if (*s != 0 && *s != ' ' && *s != '\t') return 0;
    *id = v;
    return 1;
}

/* Marker is one line ssid_hex=<lowercase hex of 1..32 bytes>, or absent. */
static int marker_ssid(fake_wpa_t *w, char *dst, size_t cap) {
    FILE *f;
    char line[160];
    const char *hex;
    size_t n = 0;
    size_t i;
    if (dst && cap) dst[0] = 0;
    if (!w || w->ignore_marker || !w->reapply[0] || !dst || cap < 2) return 0;
    f = fopen(w->reapply, "r");
    if (!f) return 0;
    if (!fgets(line, sizeof line, f)) {
        fclose(f);
        return 0;
    }
    fclose(f);
    if (strncmp(line, "ssid_hex=", 9) != 0) return 0;
    hex = line + 9;
    while (hex[n] && hex[n] != '\n' && hex[n] != '\r') n++;
    if (n < 2 || n > 64 || (n % 2) != 0) return 0;
    for (i = 0; i < n; i++) {
        char c = hex[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return 0;
    }
    decode_ssid(dst, cap, hex);
    return strlen(dst) == n / 2;
}

static int loaded_has(const fake_wpa_t *w, const char *ssid) {
    int i;
    if (!w || !ssid) return 0;
    for (i = 0; i < w->loaded; i++) {
        if (strcmp(w->loaded_ssid[i], ssid) == 0) return 1;
    }
    return 0;
}

/* Reloading the file enables every block. Ids follow file order. */
static void rebuild_enabled(fake_wpa_t *w) {
    int i;
    w->nnets = 0;
    w->next_id = 0;
    for (i = 0; i < w->loaded && w->nnets < FAKE_NETS; i++) {
        fake_net_t *n = &w->nets[w->nnets];
        memset(n, 0, sizeof *n);
        n->id = w->next_id++;
        n->used = 1;
        n->disabled = 0;
        n->prio = w->loaded_prio[i] ? w->loaded_prio[i] : 1;
        snprintf(n->ssid, sizeof n->ssid, "%s", w->loaded_ssid[i]);
        n->dbm = net_dbm(w, n->ssid);
        w->nnets++;
    }
}

/* No entry is visible. Hidden is not the same as disabled. */
static int net_visible(const fake_wpa_t *w, const char *ssid) {
    int i;
    if (!w || !ssid) return 0;
    for (i = 0; i < 8; i++) {
        if (w->vis[i].used && strcmp(w->vis[i].ssid, ssid) == 0)
            return w->vis[i].visible ? 1 : 0;
    }
    return 1;
}

/* by_prio: highest priority, then stronger dBm, then lowest id.
   Otherwise signal only. Disabled and hidden networks are never picked. */
static fake_net_t *best_enabled(fake_wpa_t *w, int by_prio) {
    int i;
    fake_net_t *best = NULL;
    for (i = 0; i < w->nnets; i++) {
        fake_net_t *n = &w->nets[i];
        if (!n->used || n->disabled || !net_visible(w, n->ssid)) continue;
        if (!best) {
            best = n;
            continue;
        }
        if (by_prio && n->prio != best->prio) {
            if (n->prio > best->prio) best = n;
            continue;
        }
        if (n->dbm > best->dbm || (n->dbm == best->dbm && n->id < best->id))
            best = n;
    }
    return best;
}

static void disable_others(fake_wpa_t *w, const fake_net_t *keep) {
    int i;
    for (i = 0; i < w->nnets; i++) {
        if (!w->nets[i].used) continue;
        w->nets[i].disabled = (&w->nets[i] != keep);
    }
}

static void note_assoc(fake_wpa_t *w, const char *ssid, int announce) {
    if (!w) return;
    if (!ssid || !ssid[0]) {
        int was = w->completed;
        w->completed = 0;
        w->cur_ssid[0] = 0;
        if (announce && was)
            event(w, "<3>CTRL-EVENT-DISCONNECTED\n");
        return;
    }
    snprintf(w->cur_ssid, sizeof w->cur_ssid, "%s", ssid);
    w->completed = 1;
    if (!announce) return;
    event(w, "<3>CTRL-EVENT-CONNECTED - Connection to 02:00:00:00:00:01 completed\n");
    w->announced = 1;
}

/* announce=1 is the watcher. announce=0 is a fresh supplicant: no marker, no event.
   Highest priority among visible enabled networks wins. Equal priority follows
   the stronger signal. The marker does not select and does not disable.
   ignore_marker on a reapply also ignores chosen priority and picks by signal.
   The same SSID already completed and still loaded is the shell skip: no rebuild. */
static void apply_loaded(fake_wpa_t *w, int announce) {
    char mark[64];
    int have_mark = 0;
    int by_prio = 1;
    fake_net_t *hit;
    if (!w || w->stay_down) return;
    if (announce && w->fault_fresh && w->mode == FAKE_WPA_WRONG) {
        w->fault_fresh = 0;
        event(w, "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Smith Home\" auth_failures=1 duration=10 reason=WRONG_KEY\n");
        return;
    }
    if (announce && w->fault_fresh && w->mode == FAKE_WPA_SILENT) {
        w->fault_fresh = 0;
        return;
    }
    if (announce && w->ignore_marker) by_prio = 0;
    if (announce) have_mark = marker_ssid(w, mark, sizeof mark);
    if (have_mark && w->completed && strcmp(mark, w->cur_ssid) == 0 && loaded_has(w, w->cur_ssid))
        return;
    rebuild_enabled(w);
    hit = best_enabled(w, by_prio);
    note_assoc(w, hit ? hit->ssid : NULL, announce);
}

static void poll_reapply(fake_wpa_t *w) {
    struct stat st;
    if (!w->reapply[0]) return;
    if (stat(w->reapply, &st) != 0) return;
    if (w->have_re && st.st_mtime == w->re_sec && st.st_mtim.tv_nsec == w->re_nsec) return;
    w->have_re = 1;
    w->re_sec = st.st_mtime;
    w->re_nsec = st.st_mtim.tv_nsec;
    if (reload_conf(w) != 0) return;
    apply_loaded(w, 1);
}

/* The current AP is gone or hidden. Move to the best remaining enabled
   network, or drop the link when none is left. Disabled networks stay out. */
static void roam_if_needed(fake_wpa_t *w) {
    int i;
    fake_net_t *best;
    if (!w || w->stay_down) return;
    if (!w->completed || !w->cur_ssid[0]) return;
    for (i = 0; i < w->nnets; i++) {
        fake_net_t *n = &w->nets[i];
        if (!n->used || n->disabled) continue;
        if (strcmp(n->ssid, w->cur_ssid) != 0) continue;
        if (!net_visible(w, n->ssid)) continue;
        return;
    }
    best = best_enabled(w, 1);
    note_assoc(w, best ? best->ssid : NULL, 1);
}

static void on_cmd(fake_wpa_t *w, char *buf) {
    if (strncmp(buf, "SAVE_CONFIG", 11) == 0) {
        reply(w, "FAIL\n");
        return;
    }
    if (strncmp(buf, "ATTACH", 6) == 0) {
        send_to(w, &w->mon_peer, w->mon_len, "OK\n");
        return;
    }
    if (strncmp(buf, "PING", 4) == 0) {
        reply(w, "PONG\n");
        return;
    }
    if (strncmp(buf, "GET_CAPABILITY", 14) == 0) {
        reply(w, "NONE WPA-PSK WPA-EAP SAE\n");
        return;
    }
    if (strncmp(buf, "SCAN_RESULTS", 12) == 0) {
        if (w->mode == FAKE_WPA_EMPTY || w->mode == FAKE_WPA_RADIO)
            reply(w, "bssid / frequency / signal level / flags / ssid\n");
        else
            reply(w, k_scan);
        return;
    }
    if (strncmp(buf, "SCAN", 4) == 0) {
        if (w->mode == FAKE_WPA_RADIO) {
            reply(w, "FAIL\n");
            return;
        }
        reply(w, "OK\n");
        if (w->hold_scan) w->scan_waiting = 1;
        else event(w, "<3>CTRL-EVENT-SCAN-RESULTS\n");
        return;
    }
    if (strncmp(buf, "ADD_NETWORK", 11) == 0) {
        char idbuf[16];
        if (w->nnets >= FAKE_NETS) {
            reply(w, "FAIL\n");
            return;
        }
        memset(&w->nets[w->nnets], 0, sizeof w->nets[0]);
        w->nets[w->nnets].id = w->next_id;
        w->nets[w->nnets].used = 1;
        snprintf(idbuf, sizeof idbuf, "%d\n", w->next_id);
        w->next_id++;
        w->nnets++;
        reply(w, idbuf);
        return;
    }
    if (strncmp(buf, "SET_NETWORK", 11) == 0) {
        int id = -1;
        const char *p;
        fake_net_t *net;
        sscanf(buf, "SET_NETWORK %d", &id);
        net = net_by_id(w, id);
        p = strstr(buf, " sae_password ");
        if (p) {
            reply(w, "OK\n");
            return;
        }
        p = strstr(buf, " psk ");
        if (p) {
            p += 5;
            while (*p == ' ') p++;
            if (*p == '"') {
                log_line(w, FAKE_WPA_PSK_LOG);
                reply(w, "FAIL\n");
                return;
            }
            if (!hex64(p)) {
                reply(w, "FAIL\n");
                return;
            }
            if (net) snprintf(net->psk, sizeof net->psk, "%.64s", p);
            reply(w, "OK\n");
            return;
        }
        p = strstr(buf, " ssid ");
        if (p && net) {
            p += 6;
            while (*p == ' ') p++;
            decode_ssid(net->ssid, sizeof net->ssid, p);
        }
        p = strstr(buf, " key_mgmt ");
        if (p && net && strstr(p, "NONE")) net->open_net = 1;
        reply(w, "OK\n");
        return;
    }
    if (strncmp(buf, "SELECT_NETWORK", 14) == 0) {
        const char *p = buf + 14;
        int id = 0;
        fake_net_t *net;
        while (*p == ' ') p++;
        if (!decimal_id(p, &id)) {
            reply(w, "FAIL\n");
            return;
        }
        net = net_by_id(w, id);
        if (!net || !net->ssid[0]) {
            reply(w, "FAIL\n");
            return;
        }
        reply(w, "OK\n");
        if (w->stay_down) return;
        if (w->mode == FAKE_WPA_WRONG) {
            event(w, "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Smith Home\" auth_failures=1 duration=10 reason=WRONG_KEY\n");
            w->completed = 0;
            w->cur_ssid[0] = 0;
            return;
        }
        if (w->mode == FAKE_WPA_SILENT) return;
        disable_others(w, net);
        note_assoc(w, net->ssid, 1);
        return;
    }
    if (strncmp(buf, "RECONFIGURE", 11) == 0) {
        reply(w, "OK\n");
        if (w->stay_down) return;
        if (reload_conf(w) != 0) return;
        rebuild_enabled(w);
        {
            fake_net_t *best = best_enabled(w, 1);
            note_assoc(w, best ? best->ssid : NULL, 1);
        }
        return;
    }
    if (strncmp(buf, "ENABLE_NETWORK", 14) == 0) {
        const char *p = buf + 14;
        int id = 0;
        int i;
        while (*p == ' ') p++;
        if (strncmp(p, "all", 3) == 0 && (p[3] == 0 || p[3] == ' ' || p[3] == '\t')) {
            for (i = 0; i < w->nnets; i++)
                if (w->nets[i].used) w->nets[i].disabled = 0;
            reply(w, "OK\n");
            return;
        }
        if (!decimal_id(p, &id) || !net_by_id(w, id)) {
            reply(w, "FAIL\n");
            return;
        }
        net_by_id(w, id)->disabled = 0;
        reply(w, "OK\n");
        return;
    }
    if (strncmp(buf, "STATUS", 6) == 0) {
        char msg[128];
        if (w->stay_down) {
            reply(w, "wpa_state=DISCONNECTED\n");
            return;
        }
        if (w->completed && w->cur_ssid[0]) {
            snprintf(msg, sizeof msg, "wpa_state=COMPLETED\nssid=%s\nid=0\n", w->cur_ssid);
            reply(w, msg);
        } else {
            reply(w, "wpa_state=DISCONNECTED\n");
        }
        return;
    }
    if (strncmp(buf, "REMOVE_NETWORK", 14) == 0 ||
        strncmp(buf, "DISABLE_NETWORK", 15) == 0 || strncmp(buf, "DISCONNECT", 10) == 0) {
        if (strncmp(buf, "DISCONNECT", 10) == 0 || strncmp(buf, "REMOVE_NETWORK", 14) == 0) {
            w->completed = 0;
            w->cur_ssid[0] = 0;
        }
        reply(w, "OK\n");
        return;
    }
    reply(w, "FAIL\n");
}

fake_wpa_t *fake_wpa_open(const char *ctrl, const char *conf, const char *reapply) {
    fake_wpa_t *w;
    struct sockaddr_un addr;
    if (!ctrl || !ctrl[0] || strlen(ctrl) >= sizeof addr.sun_path) return NULL;
    w = calloc(1, sizeof *w);
    if (!w) return NULL;
    w->fd = -1;
    w->mode = FAKE_WPA_OK;
    snprintf(w->path, sizeof w->path, "%s", ctrl);
    if (conf) snprintf(w->conf, sizeof w->conf, "%s", conf);
    if (reapply) snprintf(w->reapply, sizeof w->reapply, "%s", reapply);
    w->fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (w->fd < 0) {
        free(w);
        return NULL;
    }
    unlink(ctrl);
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", ctrl);
    if (bind(w->fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(w->fd);
        free(w);
        return NULL;
    }
    chmod(ctrl, 0600);
    return w;
}

void fake_wpa_set_mode(fake_wpa_t *w, int mode) {
    if (!w) return;
    w->mode = mode;
    /* A chosen mode is a new association. A held drop must not survive it. */
    w->stay_down = 0;
    w->fault_fresh = (mode == FAKE_WPA_WRONG || mode == FAKE_WPA_SILENT);
}

void fake_wpa_hold_scan(fake_wpa_t *w, int hold) {
    if (!w) return;
    w->hold_scan = hold ? 1 : 0;
    if (!w->hold_scan && w->scan_waiting) {
        w->scan_waiting = 0;
        event(w, "<3>CTRL-EVENT-SCAN-RESULTS\n");
    }
}

int fake_wpa_mode(const fake_wpa_t *w) { return w ? w->mode : FAKE_WPA_OK; }

int fake_wpa_inject(fake_wpa_t *w, const char *line) {
    if (!w || !line || !w->have_mon) return -1;
    event(w, line);
    return 0;
}

void fake_wpa_serve(fake_wpa_t *w) {
    char buf[1024];
    if (!w || w->fd < 0) return;
    poll_reapply(w);
    for (;;) {
        struct sockaddr_un peer;
        socklen_t plen = sizeof peer;
        ssize_t n = recvfrom(w->fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&peer, &plen);
        if (n < 0) break;
        buf[n] = 0;
        if (n > 0 && buf[n - 1] == '\n') buf[n - 1] = 0;
        if (strncmp(buf, "ATTACH", 6) == 0) {
            w->mon_peer = peer;
            w->mon_len = plen;
            w->have_mon = 1;
        } else {
            w->cmd_peer = peer;
            w->cmd_len = plen;
            w->have_cmd = 1;
        }
        on_cmd(w, buf);
    }
    roam_if_needed(w);
}

int fake_wpa_take_connected(fake_wpa_t *w) {
    int v;
    if (!w) return 0;
    v = w->announced;
    w->announced = 0;
    return v;
}

const char *fake_wpa_log(const fake_wpa_t *w) { return w ? w->log : ""; }

int fake_wpa_loaded(const fake_wpa_t *w) { return w ? w->loaded : 0; }

const char *fake_wpa_loaded_ssid(const fake_wpa_t *w, int index) {
    if (!w || index < 0 || index >= w->loaded) return "";
    return w->loaded_ssid[index];
}

void fake_wpa_disconnect(fake_wpa_t *w) {
    if (!w) return;
    w->completed = 0;
    w->cur_ssid[0] = 0;
    /* A reload or SELECT must not bring the link back during the chip. */
    w->stay_down = 1;
    event(w, "<3>CTRL-EVENT-DISCONNECTED\n");
}

void fake_wpa_reboot(fake_wpa_t *w) {
    if (!w) return;
    /* A new supplicant. A saved block comes back associated. No file does not.
       The marker is not read. Chosen priority wins even when ignore_marker is set.
       A refused file leaves the loaded set alone. */
    w->stay_down = 0;
    w->fault_fresh = 0;
    if (reload_conf(w) != 0) return;
    if (w->loaded > 0) {
        apply_loaded(w, 0);
        return;
    }
    w->completed = 0;
    w->cur_ssid[0] = 0;
    event(w, "<3>CTRL-EVENT-DISCONNECTED\n");
}

void fake_wpa_set_dbm(fake_wpa_t *w, const char *ssid, int dbm) {
    int i;
    int slot = -1;
    if (!w || !ssid || !ssid[0] || strlen(ssid) > 32) return;
    for (i = 0; i < 8; i++) {
        if (w->dbm_over[i].used && strcmp(w->dbm_over[i].ssid, ssid) == 0) {
            w->dbm_over[i].dbm = dbm;
            slot = i;
            break;
        }
        if (slot < 0 && !w->dbm_over[i].used) slot = i;
    }
    if (slot >= 0 && !w->dbm_over[slot].used) {
        w->dbm_over[slot].used = 1;
        snprintf(w->dbm_over[slot].ssid, sizeof w->dbm_over[slot].ssid, "%s", ssid);
        w->dbm_over[slot].dbm = dbm;
    }
    for (i = 0; i < w->nnets; i++) {
        if (w->nets[i].used && strcmp(w->nets[i].ssid, ssid) == 0)
            w->nets[i].dbm = dbm;
    }
}

void fake_wpa_set_visible(fake_wpa_t *w, const char *ssid, int visible) {
    int i;
    int slot = -1;
    if (!w || !ssid || !ssid[0] || strlen(ssid) > 32) return;
    for (i = 0; i < 8; i++) {
        if (w->vis[i].used && strcmp(w->vis[i].ssid, ssid) == 0) {
            w->vis[i].visible = visible ? 1 : 0;
            return;
        }
        if (slot < 0 && !w->vis[i].used) slot = i;
    }
    if (slot < 0) return;
    w->vis[slot].used = 1;
    w->vis[slot].visible = visible ? 1 : 0;
    snprintf(w->vis[slot].ssid, sizeof w->vis[slot].ssid, "%s", ssid);
}

void fake_wpa_ignore_marker(fake_wpa_t *w, int on) {
    if (!w) return;
    w->ignore_marker = on ? 1 : 0;
}

int fake_wpa_net_count(const fake_wpa_t *w) { return w ? w->nnets : 0; }

const char *fake_wpa_net_ssid(const fake_wpa_t *w, int index) {
    if (!w || index < 0 || index >= w->nnets || !w->nets[index].used) return "";
    return w->nets[index].ssid;
}

int fake_wpa_net_disabled(const fake_wpa_t *w, int index) {
    if (!w || index < 0 || index >= w->nnets || !w->nets[index].used) return 0;
    return w->nets[index].disabled ? 1 : 0;
}

const char *fake_wpa_current_ssid(const fake_wpa_t *w) {
    if (!w || !w->completed) return "";
    return w->cur_ssid;
}

void fake_wpa_close(fake_wpa_t *w) {
    if (!w) return;
    if (w->fd >= 0) close(w->fd);
    if (w->path[0]) unlink(w->path);
    free(w);
}
