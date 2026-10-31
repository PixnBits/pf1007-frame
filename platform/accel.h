#ifndef PF_ACCEL_H
#define PF_ACCEL_H

#include <stdint.h>

/* Read-only sc7a20 accelerometer. The frame looks under /sys.
   Other builds stay absent. A test build can inject a sysfs root.
   That hook is not in the frame binary. root is not copied.
   NULL or "" means no device.

   A reader thread does the blocking raw reads. The main loop copies
   the latest sample. sampling_frequency is raised when the process
   can write it. A failure is one stderr line and is not fatal. */

/* One axis must lead by this long, and samples must keep arriving.
   A gap over PF_ACCEL_GAP_MS restarts the window. Two samples at
   about 1 s still count. A sample older than the gap does not. */
enum {
    PF_ACCEL_STABLE_MS = 1500,
    PF_ACCEL_GAP_MS = 2000
};

#ifdef PF_TEST
void pf_accel_set_root(const char *root);
#endif

/* 1 when some iio:deviceN name file is exactly sc7a20.
   The answer is cached. A miss does not walk sysfs on every call.
   A failed read may be probed again after a few seconds. */
int pf_accel_present(void);

/* 0 and the three axes in milli-g. With no scale file, 1000 counts is
   1 g and the numbers are the raw counts. in_accel_*_scale converts
   first (per-axis overrides in_accel_scale). -1 on a missing device, a
   symlink, a bad read, or a value outside -4096..4096. Does not change
   orientation. Blocks in the kernel for a slow ODR. The UI thread
   calls pf_accel_latest instead. */
int pf_accel_read(int *x, int *y, int *z);

/* Latest published sample. 0 when seq is non-zero. -1 when nothing
   has been published. The copy does not touch sysfs. */
typedef struct pf_accel_sample {
    int x;
    int y;
    int z;
    int ok;
    int64_t ts_ms;
    uint64_t seq;
} pf_accel_sample_t;

int pf_accel_latest(pf_accel_sample_t *out);

/* 1 while Automatic should be sampling. The reader idles otherwise. */
void pf_accel_set_watch(int on);

/* Start is idempotent. Stop joins. Both are safe before start. */
void pf_accel_reader_start(void);
void pf_accel_reader_stop(void);

/* 1 when this sample is a pose the UI can show. x/y/z are milli-g.
   *rot is 0..3: -X R0, -Y R90, +X R180, +Y R270. A flat Z, a tie,
   and a weak axis return 0. */
int pf_accel_candidate(int x, int y, int z, int *rot);

typedef struct pf_accel_cls {
    int pose;
    int cand_valid;
    int cand;
    int64_t cand_ms;
    int64_t last_ms;
} pf_accel_cls_t;

/* pose is 0..3, matching pf_accel_candidate. */
void pf_accel_cls_init(pf_accel_cls_t *c, int pose);
void pf_accel_cls_cancel(pf_accel_cls_t *c);

/* 1 when the stable candidate replaced the pose. Every sample in the
   1500 ms window must be that pose. The first sample only starts the
   window. A gap over 2000 ms, a non-candidate, or blocked drops it.
   The clock is the caller's. */
int pf_accel_cls_feed(pf_accel_cls_t *c, int x, int y, int z,
                      int64_t now_ms, int blocked);

#ifdef PF_TEST
/* 1: the reader does not touch sysfs. accel_poll may publish scripted
   axes. 0: the reader performs real reads. Default is 1. */
void pf_accel_test_script(int on);
void pf_accel_test_set_axes(int x, int y, int z);
/* Publish the scripted axes at t when scripting and kick are on. */
void pf_accel_test_kick(int64_t t_ms);
void pf_accel_test_kick_enable(int on);
void pf_accel_test_publish(int x, int y, int z, int ok, int64_t ts_ms);
/* 1: pf_accel_read waits about 3 s on each axis, outside the device
   lock, until stop or unblock. */
void pf_accel_test_block(int on);
void pf_accel_test_reset_rate_log(void);
#endif

#endif
