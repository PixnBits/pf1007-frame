#ifndef PF_UPDATE_STATE_H
#define PF_UPDATE_STATE_H

#include <stdint.h>

/* Paths come from the caller. update_dir holds last_check, backoff,
   rejected, rollback_notice, apply.attempts, and staged/. floor_dir
   holds update.floor and bad_build. build_file is the pf1007-build
   text (PF_BUILD_NUM). NULL build_file is running build 0.
   Missing files are zeros. A garbage file returns -1 and does not
   write *out. Decimals are canonical: no leading zero except a single
   0, no sign, and a trailing LF. rejected is 64 lowercase hex digits
   plus LF. An empty hash unlinks rejected on save. Save does not
   create staged/READY and does not write the build file. */

typedef struct {
    const char *update_dir;
    const char *floor_dir;
    const char *build_file;
} pf_upd_state_paths;

typedef struct {
    int64_t last_check_wall;
    int64_t last_ok_wall;
    int fail_count;
    int64_t next_check_mono;
    char rejected_hex[65];
    int rollback_notice;
    int apply_attempts;
    int staged_ready;
    unsigned char staged_manifest_sha[32];
    int have_manifest_sha;
    uint32_t floor;
    uint32_t bad_build;
    uint32_t running_build;
} pf_upd_state;

int pf_upd_state_load(const pf_upd_state_paths *p, pf_upd_state *out);
int pf_upd_state_save(const pf_upd_state_paths *p, const pf_upd_state *in);

#endif
