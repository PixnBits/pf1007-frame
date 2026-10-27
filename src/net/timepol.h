#ifndef PF_NET_TIMEPOL_H
#define PF_NET_TIMEPOL_H

#include <stdint.h>
#include <sys/types.h>
#include <time.h>

/* Wall-clock step policy. The UI, the fetcher, and the clock runner do not
   call clock_settime. pf1007-timeset is the only caller. */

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

/* Missing file yields the build instant. Empty text, a sign, trailing
   garbage, overflow, and a value above the build instant plus 20 years
   are not accepted and yield the build instant. A stored value older
   than the build instant is raised to the build instant. */
int pf_time_floor_read(time_t *out);
/* 0 when t is written (a value equal to the stored floor is rewritten).
   1 when t is below the stored floor: the file is not written.
   -1 on error, including a directory fsync failure after rename.
   The directory is opened with an openat walk: O_NOFOLLOW|O_DIRECTORY
   on each component. A symlink is not followed. Each directory must be
   owned by uid 0, or by the expected uid on a test build, and must not
   be writable by group or other. A stale "<path>.tmp" is removed with
   unlinkat before the O_EXCL create. unlinkat does not follow a symlink.
   The temp file is O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC mode 0644.
   A symlink at the target is an error and is not followed. */
int pf_time_floor_write(time_t t);

/* 1 when this mode would pass the older sticky rule. euid 0 requires
   dir_uid 0. Group or other write requires the sticky bit.
   pf_time_floor_write does not use that exception. Its walk refuses
   group or other write on every component. */
int pf_time_floor_dir_ok(uid_t euid, uid_t dir_uid, unsigned mode);

/* Version-3 capability words passed to capset. Index 0 is caps 0..31.
   CAP_SYS_TIME is bit 25, so word 0 bit 0x02000000. */
typedef struct pf_time_capset {
    uint32_t effective[2];
    uint32_t permitted[2];
    uint32_t inheritable[2];
} pf_time_capset;

/* Permitted and effective hold only CAP_SYS_TIME. Inheritable is empty. */
void pf_time_cap_keep_sys_time(pf_time_capset *out);

/* Every cap in 0..last_cap except CAP_SYS_TIME. Returns the count, or -1
   if out is too small or last_cap is out of range. */
int pf_time_cap_bset_drops(int last_cap, int *out, int out_n);

/* Startup drops. NULL ops or a missing callback returns -1.
   prctl returns 0 or -1 and sets errno, the same as prctl(2).
   close_range returns 0 or -1 with errno (ENOSYS means try the fallback).
   bset drops that fail with the capability already absent are ignored
   when euid is not 0. The same failure with euid 0 returns -1.
   no_new_privs failure and a failed reopen of fd 0..2 return -1 for every uid. */
struct pf_time_harden_ops {
    uid_t (*euid)(void);
    int (*capset)(const pf_time_capset *caps);
    int (*prctl)(int op, unsigned long a2, unsigned long a3, unsigned long a4, unsigned long a5);
    int (*close_range)(unsigned int first, unsigned int last, int flags);
    int (*close_fallback)(void);
    int (*fd_is_open)(int fd);
    int (*open_devnull)(int fd);
    int (*last_cap)(int *out);
};

int pf_time_harden_with(const struct pf_time_harden_ops *ops);
/* Real capset, prctl, and close. 0, or -1 when the failure is fatal. */
int pf_time_harden(void);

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
/* (uid_t)-1 restores the default (the effective uid, plus uid 0).
   Any other value is the uid a test build accepts in addition to uid 0.
   The frame build ignores it. */
void pf_time_test_floor_owner(uid_t uid);
/* Non-zero: the next directory fsync in pf_time_floor_write fails.
   The frame build ignores it. */
void pf_time_test_fail_dir_fsync(int enable);

#endif
