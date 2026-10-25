#ifndef PF_FAKE_WPA_H
#define PF_FAKE_WPA_H

/* Host stand-in for wpa_supplicant's control socket. Unix datagram, the
   same command words the UI sends. Not linked into the frame image. */

#define FAKE_WPA_PSK_LOG "Line 0: ASCII passphrase not supported"

enum {
    FAKE_WPA_OK = 0,
    FAKE_WPA_WRONG = 1,
    FAKE_WPA_NO_DHCP = 2,
    FAKE_WPA_SILENT = 3,
    FAKE_WPA_EMPTY = 4,
    FAKE_WPA_RADIO = 5
};

typedef struct fake_wpa fake_wpa_t;

/* ctrl is the socket path (PF_WPA_CTRL). conf and reapply may be NULL. */
fake_wpa_t *fake_wpa_open(const char *ctrl, const char *conf, const char *reapply);
void fake_wpa_set_mode(fake_wpa_t *w, int mode);
/* While held, SCAN replies OK and does not emit SCAN-RESULTS. */
void fake_wpa_hold_scan(fake_wpa_t *w, int hold);
int fake_wpa_mode(const fake_wpa_t *w);
/* Reply to every datagram already queued. A new wpa-reapply mtime reloads
   wifi.conf. A loaded block is associated and CTRL-EVENT-CONNECTED is sent
   (the single-apply client joins on that event). No loaded block drops the
   association. FAKE_WPA_WRONG emits WRONG_KEY once instead of connecting. */
void fake_wpa_serve(fake_wpa_t *w);
/* Test-only. One raw monitor datagram. -1 when the client has not attached. */
int fake_wpa_inject(fake_wpa_t *w, const char *line);
/* 1 once after a CONNECTED event is sent. */
int fake_wpa_take_connected(fake_wpa_t *w);
const char *fake_wpa_log(const fake_wpa_t *w);
int fake_wpa_loaded(const fake_wpa_t *w);
const char *fake_wpa_loaded_ssid(const fake_wpa_t *w, int index);
void fake_wpa_disconnect(fake_wpa_t *w);
/* Fresh supplicant: reload wifi.conf. No saved block drops the link. */
void fake_wpa_reboot(fake_wpa_t *w);
void fake_wpa_close(fake_wpa_t *w);

#endif
