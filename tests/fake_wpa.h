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
   wifi.conf. The highest priority among visible enabled networks wins.
   Equal priority associates the stronger AP (higher dBm, then the lowest id).
   A marker does not select and does not disable. The same SSID already
   completed is left alone. No loaded block drops the association.
   FAKE_WPA_WRONG emits WRONG_KEY once instead of connecting. If the current
   AP is hidden or gone, the next serve moves to the best remaining enabled
   network. */
void fake_wpa_serve(fake_wpa_t *w);
/* Test-only. One raw monitor datagram. -1 when the client has not attached. */
int fake_wpa_inject(fake_wpa_t *w, const char *line);
/* 1 once after a CONNECTED event is sent. */
int fake_wpa_take_connected(fake_wpa_t *w);
const char *fake_wpa_log(const fake_wpa_t *w);
int fake_wpa_loaded(const fake_wpa_t *w);
const char *fake_wpa_loaded_ssid(const fake_wpa_t *w, int index);
void fake_wpa_disconnect(fake_wpa_t *w);
/* Fresh supplicant: reload wifi.conf. No saved block drops the link.
   Chosen priority wins, including when ignore_marker is set. */
void fake_wpa_reboot(fake_wpa_t *w);
/* Override scan dBm for equal-priority choice. Higher is stronger. */
void fake_wpa_set_dbm(fake_wpa_t *w, const char *ssid, int dbm);
/* 0 hides that SSID from association. The next serve roams if it was current.
   Hidden is not disabled. */
void fake_wpa_set_visible(fake_wpa_t *w, const char *ssid, int visible);
/* 1: the next reapply ignores the marker and ignores chosen priority. */
void fake_wpa_ignore_marker(fake_wpa_t *w, int on);
int fake_wpa_net_count(const fake_wpa_t *w);
const char *fake_wpa_net_ssid(const fake_wpa_t *w, int index);
int fake_wpa_net_disabled(const fake_wpa_t *w, int index);
const char *fake_wpa_current_ssid(const fake_wpa_t *w);
void fake_wpa_close(fake_wpa_t *w);

#endif
