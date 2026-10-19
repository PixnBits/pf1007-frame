#ifndef PF_NET_TIMEPOL_H
#define PF_NET_TIMEPOL_H

#include <stdint.h>
#include <time.h>

/* Wall-clock step policy. The UI and the fetcher do not call clock_settime.
   pf1007-timeset is the only caller. */

#define PF_TIME_FLOOR_PATH "/var/lib/pf1007/clock.floor"
#define PF_TIMESET_PATH "/usr/lib/pf1007/pf1007-timeset"

/* Refuse a step more than this far behind the current clock. */
#define PF_TIME_SLACK 300
/* Refuse a step later than the build instant plus this many seconds (20*365 days). */
#define PF_TIME_HORIZON (20 * 365 * 24 * 3600)
/* Two samples agree when they differ by at most this many seconds. */
#define PF_TIME_AGREE_SEC 2

enum {
    PF_TIME_OK = 0,
    PF_TIME_BELOW_FLOOR = 1,
    PF_TIME_BACKWARD = 2,
    PF_TIME_ABOVE = 3
};

/* floor is the saved last-good time, or the build instant when no file exists.
   proposed == build + PF_TIME_HORIZON is accepted. A larger value is not. */
int pf_time_policy(time_t now, time_t proposed, time_t floor, time_t build);

/* Missing file yields the build instant. The stored value is raised to the
   build instant when it is older than that. */
int pf_time_floor_read(time_t *out);
/* 0 when t is written (a value equal to the stored floor is rewritten).
   1 when t is below the stored floor: the file is not written.
   -1 on error. Atomic replace. */
int pf_time_floor_write(time_t t);

/* Largest cluster within PF_TIME_AGREE_SEC. Median of that cluster.
   -1 when fewer than two samples agree. n is at most 3. */
int pf_time_cluster(const time_t *samples, int n, time_t *median);

/* Smallest NTP era whose unix time is >= floor and < floor + 2^32.
   ntp_sec is the 32-bit transmit seconds field. */
int pf_ntp_unix(uint32_t ntp_sec, time_t floor, time_t *out);

/* Helper process status. The step verb returns STEPPED, REFUSED, USAGE,
   or CLOCK_DENIED. The floor verb returns REFUSED, USAGE, FLOOR_FAILED,
   FLOOR_WRITTEN, or FLOOR_UNCHANGED. A step does not write the floor file.
   FLOOR_UNCHANGED means the value was below the stored floor, so nothing
   was written. */
enum {
    PF_TIMESET_STEPPED = 0,
    PF_TIMESET_REFUSED = 1,
    PF_TIMESET_USAGE = 2,
    PF_TIMESET_CLOCK_DENIED = 3,
    PF_TIMESET_FLOOR_FAILED = 4,
    PF_TIMESET_FLOOR_WRITTEN = 5,
    PF_TIMESET_FLOOR_UNCHANGED = 6
};

/* Run pf1007-timeset. The helper applies the policy and is the only
   clock_settime caller. Returns -1 when the helper does not exit
   PF_TIMESET_STEPPED. Does not write the floor file. */
int pf_time_exec(time_t proposed);

/* NTP result kept in this process until a verified handshake confirms it.
   Not written to disk. pf_time_restart drops it (a new process starts empty). */
void pf_time_pending_store(time_t t);
int pf_time_pending_get(time_t *out);
void pf_time_restart(void);

/* A pending step is confirmed only when ok is non-zero and not_before is
   the latest notBefore of the verified chain, at or before pf_clock_now,
   and inside the build instant and the build instant plus 20 years. That
   call clears the pending step first, then asks the helper to raise the
   floor to not_before. The floor file is not written while the step is
   still pending. The clock and an NTP sample are not accepted here.
   A not_before after the clock or outside those bounds does not confirm:
   the pending step stays and the floor file is not written. ok zero does
   not confirm and does not write. A helper status of floor written (5) or
   floor unchanged (6) both count as a completed raise. */
void pf_time_on_tls(int ok, time_t not_before);

/* Host tests. NULL restores the production path. Ignored on the frame.
   pf_time_test_verify(0) skips the floor helper inside pf_time_on_tls.
   The frame image always asks the helper. The test helper is built with
   PF_TIMESET_TEST and may take a floor-file path argument. The frame
   helper does not, and the frame caller does not pass one. */
void pf_time_test_floor_path(const char *path);
void pf_time_test_helper_path(const char *path);
void pf_time_test_verify(int enabled);

#endif
