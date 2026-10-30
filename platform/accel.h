#ifndef PF_ACCEL_H
#define PF_ACCEL_H

#include <stdint.h>

/* Read-only sc7a20 accelerometer. The frame looks under /sys.
   Other builds stay absent. A test build can inject a sysfs root.
   That hook is not in the frame binary. root is not copied.
   NULL or "" means no device. */

#ifdef PF_TEST
void pf_accel_set_root(const char *root);
#endif

/* 1 when some iio:deviceN name file is exactly sc7a20. */
int pf_accel_present(void);

/* 0 and the three axes in milli-g. With no scale file, 1000 counts is
   1 g and the numbers are the raw counts. in_accel_*_scale converts
   first (per-axis overrides in_accel_scale). -1 on a missing device, a
   symlink, a bad read, or a value outside -4096..4096. Does not change
   orientation. */
int pf_accel_read(int *x, int *y, int *z);

/* 1 when this sample is a pose the UI can show. x/y/z are milli-g, which
   match raw counts when no scale file is present. *r90 is 0 for -X (R0)
   and 1 for -Y (R90). +X, +Y, a flat Z, a tie, and a weak axis return 0. */
int pf_accel_candidate(int x, int y, int z, int *r90);

typedef struct pf_accel_cls {
    int pose_r90;
    int cand_valid;
    int cand_r90;
    int64_t cand_ms;
    int64_t last_ms;
} pf_accel_cls_t;

void pf_accel_cls_init(pf_accel_cls_t *c, int pose_r90);
void pf_accel_cls_cancel(pf_accel_cls_t *c);

/* 1 when the stable candidate replaced the pose. Every sample in the
   1500 ms window must be that pose. A gap over 500 ms, a non-candidate,
   or blocked drops the window. The clock is the caller's. */
int pf_accel_cls_feed(pf_accel_cls_t *c, int x, int y, int z,
                      int64_t now_ms, int blocked);

#endif
