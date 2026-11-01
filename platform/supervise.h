#ifndef PF_SUPERVISE_H
#define PF_SUPERVISE_H

#include <stdint.h>

/* Exit codes for pf1007-ui. 0 is not a supervisor failure.
   There is no reboot-requested code: that request is not built. */
enum {
    PF_EXIT_OK = 0,
    PF_EXIT_USAGE = 1,
    PF_EXIT_CONFIG = 2,
    PF_EXIT_DISPLAY = 3,
    PF_EXIT_TOUCH = 4,
    PF_EXIT_FATAL = 5,
    /* Another UI holds the lock, or the lock file cannot be taken. */
    PF_EXIT_RUNNING = 6
};

enum {
    PF_FAULT_NONE = 0,
    PF_FAULT_CONFIG = 1,
    PF_FAULT_DISPLAY = 2,
    PF_FAULT_TOUCH = 3,
    PF_FAULT_INTERNAL = 4
};

/* Heartbeat file period, watchdog stale limit, healthy window.
   The stale limit is CLOCK_MONOTONIC. Healthy uses CLOCK_BOOTTIME. */
enum {
    PF_HEARTBEAT_MS = 5000,
    PF_WATCH_STALE_MS = 10000,
    PF_HEALTHY_MS = 120000,
    PF_WATCH_TICK_MS = 200
};

void pf_fault_set(int fault);
int pf_fault_get(void);

/* First closed gate wins. A fault hook closes that gate even when the
   matching flag is 1. 0 means every gate is open. */
int pf_startup_status(int config_ok, int display_ok, int touch_ok, int internal_ok);
const char *pf_exit_line(int code);

typedef struct pf_supervise pf_supervise_t;

pf_supervise_t *pf_supervise_new(void);
void pf_supervise_free(pf_supervise_t *s);

/* Unlink heartbeat and healthy. A missing file is success.
   The directory is the ready directory. Does not create it. */
void pf_supervise_clear_files(void);

/* Main loop only. ready_up is 1 after the ready file exists.
   The block hook freezes the beat. Returns 1 when this call creates healthy.
   The heartbeat file records beat, mono_ms (CLOCK_MONOTONIC), and boot_ms
   (CLOCK_BOOTTIME). The in-memory stale check stays on CLOCK_MONOTONIC. */
int pf_supervise_pump(pf_supervise_t *s, int64_t mono_ms, int64_t boot_ms, int ready_up);

/* 0, or PF_EXIT_FATAL. Does not exit. One line is stored for the caller. */
int pf_supervise_check(pf_supervise_t *s, int64_t mono_ms);
const char *pf_supervise_fault_line(const pf_supervise_t *s);

int pf_supervise_beat_count(const pf_supervise_t *s);
int pf_supervise_healthy(const pf_supervise_t *s);
int pf_supervise_tripped(const pf_supervise_t *s);

void pf_supervise_request_stop(pf_supervise_t *s);
int pf_supervise_stopping(const pf_supervise_t *s);

/* Watchdog thread. shutdown joins it. An abort hook records the code and
   stops the thread. With no hook the thread logs one line and _exit. */
int pf_supervise_start(pf_supervise_t *s);
int pf_supervise_shutdown(pf_supervise_t *s);
int pf_supervise_watch_joined(const pf_supervise_t *s);

void pf_supervise_test_block(int on);
int pf_supervise_test_blocked(void);
void pf_supervise_test_on_abort(void (*fn)(int code));
/* NULL is CLOCK_MONOTONIC inside the watchdog thread. */
void pf_supervise_test_set_mono(int64_t (*fn)(void));
void pf_supervise_test_reset(void);

#endif
