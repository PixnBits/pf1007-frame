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
} fake_net_t;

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

/* wifi.conf v=1 rules from docs/HOOKS.md. A bad block is logged and skipped. */
static void reload_conf(fake_wpa_t *w) {
    FILE *f;
    char line[256];
    int saw_ver = 0;
    int in_block = 0;
    int block_no = 0;
    int bad = 0;
    char why[16];
    char ssid_hex[80];
    char key_mgmt[32];
    char psk[80];
    int have_ssid = 0, have_mgmt = 0, have_psk = 0;

    w->loaded = 0;
    if (!w->conf[0]) return;
    f = fopen(w->conf, "r");
    if (!f) return;
    why[0] = 0;
    ssid_hex[0] = key_mgmt[0] = psk[0] = 0;

    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        char *eq;
        if (nl) *nl = 0;
        if (nl && line[0] && line[strlen(line)] == 0) {
            /* drop CR */
        }
        if (line[0] && line[strlen(line) - 1] == '\r') line[strlen(line) - 1] = 0;
        if (!saw_ver) {
            if (line[0] == 0) continue;
            saw_ver = 1;
            if (strcmp(line, "v=1") != 0) break;
            continue;
        }
        if (!in_block) {
            if (line[0] == 0) continue;
            if (strcmp(line, "network") == 0) {
                in_block = 1;
                block_no++;
                bad = 0;
                why[0] = 0;
                ssid_hex[0] = key_mgmt[0] = psk[0] = 0;
                have_ssid = have_mgmt = have_psk = 0;
            }
            continue;
        }
        if (strcmp(line, "network") == 0 || line[0] == 0) {
            /* close */
            if (!bad) {
                if (!have_ssid || !ssid_ok(ssid_hex)) {
                    bad = 1;
                    snprintf(why, sizeof why, "ssid_hex");
                } else if (!have_mgmt || (strcmp(key_mgmt, "NONE") != 0 && strcmp(key_mgmt, "WPA-PSK") != 0)) {
                    bad = 1;
                    snprintf(why, sizeof why, "key_mgmt");
                } else if (strcmp(key_mgmt, "WPA-PSK") == 0 && (!have_psk || !psk_ok(psk))) {
                    bad = 1;
                    snprintf(why, sizeof why, "psk");
                } else if (strcmp(key_mgmt, "NONE") == 0 && have_psk) {
                    bad = 1;
                    snprintf(why, sizeof why, "psk");
                }
            }
            if (bad) {
                char msg[64];
                snprintf(msg, sizeof msg, "wpa-gen skip block %d %s", block_no, why[0] ? why : "extra");
                log_line(w, msg);
            } else if (w->loaded < FAKE_NETS) {
                decode_ssid(w->loaded_ssid[w->loaded], sizeof w->loaded_ssid[0], ssid_hex);
                w->loaded++;
            }
            if (line[0] == 0) {
                in_block = 0;
                continue;
            }
            in_block = 1;
            block_no++;
            bad = 0;
            why[0] = 0;
            ssid_hex[0] = key_mgmt[0] = psk[0] = 0;
            have_ssid = have_mgmt = have_psk = 0;
            continue;
        }
        eq = strchr(line, '=');
        if (!eq) {
            bad = 1;
            if (!why[0]) snprintf(why, sizeof why, "extra");
            continue;
        }
        *eq = 0;
        if (strcmp(line, "ssid_hex") != 0 && strcmp(line, "key_mgmt") != 0 && strcmp(line, "psk") != 0) {
            bad = 1;
            if (!why[0]) snprintf(why, sizeof why, "extra");
            continue;
        }
        if ((strcmp(line, "ssid_hex") == 0 && have_ssid) ||
            (strcmp(line, "key_mgmt") == 0 && have_mgmt) ||
            (strcmp(line, "psk") == 0 && have_psk)) {
            bad = 1;
            if (!why[0]) snprintf(why, sizeof why, "duplicate");
            continue;
        }
        if (strcmp(line, "ssid_hex") == 0) {
            have_ssid = 1;
            snprintf(ssid_hex, sizeof ssid_hex, "%s", eq + 1);
        } else if (strcmp(line, "key_mgmt") == 0) {
            have_mgmt = 1;
            snprintf(key_mgmt, sizeof key_mgmt, "%s", eq + 1);
        } else {
            have_psk = 1;
            snprintf(psk, sizeof psk, "%s", eq + 1);
        }
    }
    if (in_block) {
        if (!bad) {
            if (!have_ssid || !ssid_ok(ssid_hex)) {
                bad = 1;
                snprintf(why, sizeof why, "ssid_hex");
            } else if (!have_mgmt || (strcmp(key_mgmt, "NONE") != 0 && strcmp(key_mgmt, "WPA-PSK") != 0)) {
                bad = 1;
                snprintf(why, sizeof why, "key_mgmt");
            } else if (strcmp(key_mgmt, "WPA-PSK") == 0 && (!have_psk || !psk_ok(psk))) {
                bad = 1;
                snprintf(why, sizeof why, "psk");
            } else if (strcmp(key_mgmt, "NONE") == 0 && have_psk) {
                bad = 1;
                snprintf(why, sizeof why, "psk");
            }
        }
        if (bad) {
            char msg[64];
            snprintf(msg, sizeof msg, "wpa-gen skip block %d %s", block_no, why[0] ? why : "extra");
            log_line(w, msg);
        } else if (w->loaded < FAKE_NETS) {
            decode_ssid(w->loaded_ssid[w->loaded], sizeof w->loaded_ssid[0], ssid_hex);
            w->loaded++;
        }
    }
    fclose(f);
}

/* The block this apply added is the join target. A reboot (no previous
   list) keeps the last saved block. An SSID that is still loaded and was
   not newly added stays associated. */
static const char *pick_ssid(const fake_wpa_t *w, char prev[][64], int nprev) {
    int i, j;
    const char *added = NULL;
    if (!w) return NULL;
    for (i = 0; i < w->loaded; i++) {
        int seen = 0;
        for (j = 0; j < nprev; j++) {
            if (strcmp(prev[j], w->loaded_ssid[i]) == 0) {
                seen = 1;
                break;
            }
        }
        if (!seen) added = w->loaded_ssid[i];
    }
    if (added) return added;
    if (w->cur_ssid[0]) {
        for (i = 0; i < w->loaded; i++) {
            if (strcmp(w->loaded_ssid[i], w->cur_ssid) == 0) return w->cur_ssid;
        }
    }
    if (w->loaded > 0) return w->loaded_ssid[w->loaded - 1];
    return NULL;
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

/* announce=1 is the watcher: the client is waiting on CTRL-EVENT-CONNECTED.
   announce=0 is a fresh supplicant. STATUS reports the association; no event. */
static void apply_loaded(fake_wpa_t *w, char prev[][64], int nprev, int announce) {
    const char *ssid;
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
    ssid = pick_ssid(w, prev, nprev);
    note_assoc(w, ssid, announce);
}

static void copy_loaded(const fake_wpa_t *w, char prev[][64], int *nprev) {
    int i;
    int n;
    if (!w || !nprev) return;
    n = w->loaded;
    if (n > FAKE_NETS) n = FAKE_NETS;
    for (i = 0; i < n; i++)
        snprintf(prev[i], 64, "%s", w->loaded_ssid[i]);
    *nprev = n;
}

static void poll_reapply(fake_wpa_t *w) {
    struct stat st;
    char prev[FAKE_NETS][64];
    int nprev = 0;
    if (!w->reapply[0]) return;
    if (stat(w->reapply, &st) != 0) return;
    if (w->have_re && st.st_mtime == w->re_sec && st.st_mtim.tv_nsec == w->re_nsec) return;
    w->have_re = 1;
    w->re_sec = st.st_mtime;
    w->re_nsec = st.st_mtim.tv_nsec;
    copy_loaded(w, prev, &nprev);
    reload_conf(w);
    apply_loaded(w, prev, nprev, 1);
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
        int id = -1;
        fake_net_t *net;
        sscanf(buf, "SELECT_NETWORK %d", &id);
        net = net_by_id(w, id);
        reply(w, "OK\n");
        if (w->stay_down) return;
        if (w->mode == FAKE_WPA_WRONG) {
            event(w, "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"Smith Home\" auth_failures=1 duration=10 reason=WRONG_KEY\n");
            w->completed = 0;
            w->cur_ssid[0] = 0;
            return;
        }
        if (w->mode == FAKE_WPA_SILENT) return;
        w->completed = 1;
        if (net && net->ssid[0]) snprintf(w->cur_ssid, sizeof w->cur_ssid, "%s", net->ssid);
        else snprintf(w->cur_ssid, sizeof w->cur_ssid, "Smith Home");
        event(w, "<3>CTRL-EVENT-CONNECTED - Connection to 02:00:00:00:00:01 completed\n");
        w->announced = 1;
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
    if (strncmp(buf, "REMOVE_NETWORK", 14) == 0 || strncmp(buf, "ENABLE_NETWORK", 14) == 0 ||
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
        if (n < 0) return;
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
    char prev[FAKE_NETS][64];
    int nprev = 0;
    if (!w) return;
    memset(prev, 0, sizeof prev);
    /* A new supplicant. A saved block comes back associated. No file does not. */
    w->stay_down = 0;
    w->fault_fresh = 0;
    reload_conf(w);
    if (w->loaded > 0) {
        apply_loaded(w, prev, nprev, 0);
        return;
    }
    w->completed = 0;
    w->cur_ssid[0] = 0;
    event(w, "<3>CTRL-EVENT-DISCONNECTED\n");
}

void fake_wpa_close(fake_wpa_t *w) {
    if (!w) return;
    if (w->fd >= 0) close(w->fd);
    if (w->path[0]) unlink(w->path);
    free(w);
}
