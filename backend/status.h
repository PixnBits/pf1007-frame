#ifndef PF_STATUS_H
#define PF_STATUS_H

#include <stddef.h>
#include <stdint.h>
#include <time.h>

/* Read-only view of <config>/synology.state. The fetcher writes it.
   The six keys below are the contract. Optional keys may follow
   photo_problem. A file that only has the six still parses. */

enum {
    PF_STATUS_MISSING = 0,
    PF_STATUS_PARTIAL,
    PF_STATUS_CORRUPT,
    PF_STATUS_STALE,
    PF_STATUS_OK
};

typedef struct {
    int kind;
    char state[32];
    /* Unix seconds. time_t stays 64-bit on the frame (-D_TIME_BITS=64).
       ILP32 long wraps these in 2038. */
    time_t backoff_until;
    int fail_count;
    int skip_n;
    time_t skip_since;
    int photo_problem;
    time_t last_ok;   /* 0 when absent */
    int in_progress;  /* -1 when absent */
    int total;        /* -1 when absent */
    int syncing;
    time_t bad_since; /* 0 when absent */
    int sync_fails;
    int unsupported;
} pf_sync_file_t;

/* now is unix time, used only to mark a complete file stale (6 h). */
int pf_sync_file_parse(const char *text, size_t n, time_t now, pf_sync_file_t *out);
int pf_sync_file_load(const char *path, time_t now, pf_sync_file_t *out);

/* 1 when 20s may show. storage_full, a missing or corrupt file, and a
   single fresh failure stay quiet. recent_fails >= 3 is the decode hour. */
int pf_status_chip_problem(const pf_sync_file_t *f, int recent_fails, time_t now);

typedef struct {
    int ready;
    int pending;
    int failed;
    int unsupported;
} pf_lib_counts_t;

/* ready: both renditions and a json with no error.
   pending: index row, not ready, fail count under 3.
   failed: error json, or an index fail count of 3 or more.
   unsupported: .heic / .heif names in the directory. */
int pf_lib_counts(const char *photo_dir, pf_lib_counts_t *out);

typedef struct {
    uint64_t avail;
    uint64_t total;
    uint64_t used;
    int full; /* 1 when a new item does not fit (SPEC 07z) */
} pf_space_t;

int pf_space_read(const char *photo_dir, pf_space_t *out);
/* Host tests. Ignored in the frame binary. on=0 uses statvfs again. */
void pf_space_test_hook(int on, uint64_t avail, uint64_t total, uint64_t used);

/* Lines the source screens draw. Empty out when the inputs cannot fill it. */
void pf_status_syncing_line(int done, int total, char *out, size_t n);
void pf_status_ready_line(int photos, time_t last_ok, time_t now, int skipped,
                          char *out, size_t n);
void pf_status_full_photos_line(int on_frame, int total, char *out, size_t n);
void pf_status_full_status(char *out, size_t n);
void pf_status_progress_count(int done, int total, char *out, size_t n);
/* -1 when total is unknown. 12 of 48 is 250. */
int pf_status_progress_permille(int done, int total);

#endif
