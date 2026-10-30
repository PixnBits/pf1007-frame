#ifndef PF_DEV_HOOK_H
#define PF_DEV_HOOK_H

#include <stddef.h>
#include <stdint.h>

/* Dev-build input socket. The frame image does not compile this.
   Socket: $PF_RUN_DIR/dev-hook.sock (the directory passed to start).
   Where SO_PEERCRED exists, accept closes a peer whose uid is not the euid.
   text is a queue. hold, hold2, fault, seed, and release are dev-hook commands. */

int pf_dev_hook_start(const char *dir);
void pf_dev_hook_stop(void);

/* Unset PF_RUN_DIR: mkdtemp a private directory (mode 0700) and set
   PF_RUN_DIR to it. When XDG_RUNTIME_DIR is set, that parent must already
   be a real directory owned by the euid, mode 0700, and not a symlink.
   A bad parent is refused and is not replaced with /tmp. Otherwise the
   directory is under /tmp. After mkdtemp, lstat must show a real directory
   owned by the euid and mode 0700. A set PF_RUN_DIR must already exist, be
   a directory owned by the euid, mode 0700, and not a symlink (lstat).
   It is not created. 0 on success, -1 on refusal. */
int pf_dev_hook_prepare_run(void);
/* Read any client line and reply. Does not inject queued keys or a hold. */
void pf_dev_hook_pump(void);

/* Same parser the socket uses. reply is one line without a newline.
   0 ok, -1 error. */
int pf_dev_hook_exec(const char *line, char *reply, size_t cap);

void pf_dev_hook_set_tap(void (*fn)(int x, int y));
/* Accepted and ignored. text is queued; it is not delivered here. */
void pf_dev_hook_set_text(void (*fn)(const char *utf8));
void pf_dev_hook_set_key(void (*fn)(const char *how));
void pf_dev_hook_set_screen(const char *(*fn)(void));

typedef struct pf_dev_hook_wifi_row {
    char ssid[64];
    int sec; /* 0 open, 1 secured */
} pf_dev_hook_wifi_row_t;

/* Visible rows in display order. Return how many were written. */
typedef int (*pf_dev_hook_wifi_fn)(pf_dev_hook_wifi_row_t *out, int cap);
void pf_dev_hook_set_wifi(pf_dev_hook_wifi_fn fn);

/* Queued text bytes. peek does not remove the byte. */
int pf_dev_hook_text_pending(void);
int pf_dev_hook_text_peek(unsigned char *c);
void pf_dev_hook_text_pop(void);

/* 50 ms while text or a hold is outstanding, otherwise 80 ms. */
uint32_t pf_dev_hook_poll_ms(void);

/* n is 1 (hold) or 2 (hold2). down 1 presses, down 0 releases.
   xs/ys are logical pixels. now_ms is the clock the caller is using. */
typedef void (*pf_dev_hook_hold_fn)(int n, const int *xs, const int *ys,
                                    int down, int64_t now_ms);
void pf_dev_hook_set_hold(pf_dev_hook_hold_fn fn);
int pf_dev_hook_hold_pending(void);
void pf_dev_hook_hold_service(int64_t now_ms);

enum {
    PF_DEV_WIFI_NONE = 0,
    PF_DEV_WIFI_DOWN = 1,
    PF_DEV_WIFI_RADIO = 2,
    PF_DEV_WIFI_EMPTY = 3,
    PF_DEV_WIFI_OPEN = 4,
    PF_DEV_WIFI_HIDDEN = 5,
    PF_DEV_WIFI_NO_DHCP = 6,
    PF_DEV_WIFI_NO_NTP = 7,
    /* Joined without a wpa handshake. Dev builds only. */
    PF_DEV_WIFI_JOINED = 8,
    /* One visible WPA2 row. Coexists with joined. Dev builds only. */
    PF_DEV_WIFI_SECURED = 9
};

int pf_dev_fault_wifi(void);

enum {
    PF_DEV_CONN_OFF = 0,
    PF_DEV_CONN_OK = 1,
    PF_DEV_CONN_WRONG = 2,
    PF_DEV_CONN_UNREACHABLE = 3
};

/* `fault wifi connect ok|wrong|unreachable [MS]`. OFF when that mode is clear.
   It is independent of the scan and joined faults. MS is 0..30000, default 400. */
int pf_dev_fault_wifi_connect(void);
int pf_dev_fault_wifi_connect_ms(void);
/* Drops the dev-hook fake association, including a link that already came up. */
void be_wifi_fake_reset(void);
/* 1 while `seed boothold` is held. `release` clears it. */
int pf_dev_boot_hold(void);
/* 1 when `fault wifi joined` is armed, including while a secured row is
   also armed. Copies the SSID when ssid is set. */
int pf_dev_fault_wifi_joined(char *ssid, size_t cap);
/* 1 when a scan fault replaces the result. *n is 0 or 1.
   *sec is a be_sec_t value. A secured row is one visible WPA2 AP. */
int pf_dev_fault_wifi_scan(char *ssid, size_t cap, int *sec, int *hidden, int *n);
/* 1 when a syno or clock-closed fault replaces the link result.
   *link is a be_link_result_t value. Writes or removes synology.state
   when the config directory already exists. */
int pf_dev_fault_take_link(int *link);
/* 1 when a seeded source has no explicit syno fault. The state file may
   still say the fetcher failed. Production builds do not compile this. */
int pf_dev_seed_healthy(void);
/* 1 force the sync chip, 0 force it down, -1 read synology.state.
   An armed non-ok fault is 1 even when fail_count is 0. */
int pf_dev_fault_sync_problem(void);
int pf_dev_fault_clock_closed(void);
int pf_dev_fault_clock_night(void);

/* Apply PF_DEV_SEED. 0 when unset or every line applied. -1 when a line failed
   or a seed file is refused. A seed file is opened with O_NOFOLLOW. fstat of
   that fd refuses a non-regular file, a file not owned by the euid, or a
   group- or world-writable file. Does not create a missing config directory
   and does not abort the process. */
int pf_dev_hook_apply_env_seed(void);

#ifdef PF_TEST
#include <sys/types.h>
/* NULL uses SO_PEERCRED where it exists. fn returns 0 and writes the uid
   to check, or -1 to fail the check. Not in the frame binary. */
void pf_dev_hook_test_set_peer_uid(int (*fn)(uid_t *uid));
/* 0 keeps the socket default. A positive value is SO_SNDBUF on accept,
   so a test can fill the send buffer. Not in the frame binary. */
void pf_dev_hook_test_set_sndbuf(int bytes);
/* 0 sends each reply at the caller's length. A positive value caps one
   send() so a test can fill a unix socket. Not in the frame binary. */
void pf_dev_hook_test_set_send_max(int bytes);
/* 0 is off. A positive value sleeps that many milliseconds at the start
   of each pf_dev_hook_exec, so CLOCK_MONOTONIC moves while the action
   runs. Not in the frame binary. */
void pf_dev_hook_test_set_exec_delay_ms(int ms);
#endif

#endif
