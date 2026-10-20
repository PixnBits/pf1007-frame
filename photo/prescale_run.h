#ifndef PF_PRESCALE_RUN_H
#define PF_PRESCALE_RUN_H

#include <stdint.h>

/* One prescale of one file, off the UI process on the frame.
   bin NULL is /usr/bin/pf1007-prescale. stem set runs --file.
   stem NULL and arg set runs `bin arg` (tests pass /bin/sleep and "30").
   stem NULL and arg NULL runs `bin` alone (/bin/false, /bin/true).
   timeout_ms 0 is 60 s. mem_bytes 0 is 128 MiB. nice_val 0 is 10.
   ui_cpu < 0 uses the decode thread's recorded UI CPU, or skips affinity. */

typedef struct {
    const char *bin;
    const char *src;
    const char *out_dir;
    const char *stem;
    const char *album;
    const char *arg;
    int timeout_ms;
    uint64_t mem_bytes;
    int ui_cpu;
    int nice_val;
} pf_prescale_job_t;

typedef struct {
    int exit_code;
    int timed_out;
    int failed;
    int unsupported;
} pf_prescale_job_result_t;

/* 0 when out is filled. -1 on a bad argument or a fork failure. */
int pf_prescale_job(const pf_prescale_job_t *job, pf_prescale_job_result_t *out);

/* Child-only. Address cap, nice, and affinity off ui_cpu when more than one CPU is up. */
int pf_prescale_apply_limits(uint64_t mem_bytes, int ui_cpu, int nice_val);

#endif
