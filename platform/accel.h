#ifndef PF_ACCEL_H
#define PF_ACCEL_H

#include <stdint.h>

/* Read-only sc7a20 accelerometer. The frame looks under /sys.
   Other builds stay absent. A test build can inject a sysfs root.
   That hook is not in the frame binary. root is not copied.
   NULL or "" means no device.

   A reader thread does the blocking raw reads. The main loop copies
   the latest sample. sampling_frequency is raised when the process
   can write it. A failure is one stderr line and is not fatal.
   The read time is published with the sample. A 1 Hz read is about
   6 s, so the freshness window below widens and Automatic still
   rotates. The main loop does not block on the read. */

/* One axis must lead by PF_ACCEL_STABLE_MS. Two samples about 1 s
   apart hold the window; the span still has to reach 1500 ms, so a
   1 s cadence turns in about 2 s. The freshness limit is
   PF_ACCEL_GAP_MS, or 2.5 times the measured read when that is
   longer, and never more than PF_ACCEL_GAP_CAP_MS. A wider gap
   starts the window again. A sample older than the limit does not
   rotate. The same sample, seen again inside the limit, keeps the
   candidate. At 1 Hz the read is about 6 s and samples are about
   6.8 s apart, so the second sample commits. Worst case is two
   periods, about 13.6 s. */
enum {
    PF_ACCEL_STABLE_MS = 1500,
    PF_ACCEL_GAP_MS = 2000,
    PF_ACCEL_GAP_CAP_MS = 30000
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
   has been published. The copy does not touch sysfs. read_ms is how
   long the blocking 3-axis read took. 0 means the read was not
   measured, and the freshness limit stays PF_ACCEL_GAP_MS. */
typedef struct pf_accel_sample {
    int x;
    int y;
    int z;
    int ok;
    int64_t ts_ms;
    int64_t read_ms;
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
    int64_t read_ms;
} pf_accel_cls_t;

/* pose is 0..3, matching pf_accel_candidate. */
void pf_accel_cls_init(pf_accel_cls_t *c, int pose);
void pf_accel_cls_cancel(pf_accel_cls_t *c);

/* Freshness window for a measured read. Floor PF_ACCEL_GAP_MS.
   2.5 times read_ms when that is larger. Cap PF_ACCEL_GAP_CAP_MS.
   A negative read uses the floor. */
int64_t pf_accel_gap_limit(int64_t read_ms);

/* Later feeds use this read time for the gap. A negative becomes 0. */
void pf_accel_cls_set_read_ms(pf_accel_cls_t *c, int64_t read_ms);

/* 1 when the stable candidate replaced the pose. Every sample in the
   open window must be that pose. The first sample only starts the
   window. Two samples commit once they span PF_ACCEL_STABLE_MS and
   each gap is inside the limit for the read time. A non-candidate
   or blocked drops the window. The clock is the caller's. */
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
/* As pf_accel_test_publish, with the measured 3-axis read time.
   0 keeps the 2000 ms floor. */
void pf_accel_test_publish_read(int x, int y, int z, int ok, int64_t ts_ms,
                                int64_t read_ms);
/* 1: pf_accel_read waits about 3 s on each axis, outside the device
   lock, until stop or unblock. */
void pf_accel_test_block(int on);
void pf_accel_test_reset_rate_log(void);
#endif

#endif
