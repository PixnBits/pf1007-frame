#ifndef PF_UPDATE_STATE_H
#define PF_UPDATE_STATE_H

#include <stddef.h>
#include <stdint.h>

/* Paths come from the caller. update_dir holds last_check, backoff,
   rejected, apply.attempts, rollback_ack, and staged/. floor_dir holds
   update.floor, bad_build, rollback_notice, pending_build,
   pending_issued_at, update.issued_at, keyset, keyset.sig, and
   keyset.signer. The UI reads the floor directory and writes only files
   in update_dir (ack, last_check, backoff, rejected, apply.attempts).
   Root writes every floor file. Save does not write update.floor,
   bad_build, update.issued_at, pending_issued_at, rollback_notice, or
   the keyset files. build_file is the pf1007-build text (PF_BUILD_NUM).
   NULL build_file is running build 0. Missing files are zeros. A
   garbage counter or floor file returns -1 and does not write *out. A
   non-canonical rollback_notice is not pending and is not a load error.
   Decimals are canonical: no leading zero except a single 0, no sign,
   and a trailing LF. rejected is 64 lowercase hex digits plus LF. An
   empty hash unlinks rejected on save. apply.attempts is
   "<count> <64 lowercase hex>" plus LF, keyed to that manifest hash. A
   one-number file, the previous format, counts as 0 for an unknown
   hash. A count stored for a different hash counts as 0. The notice is
   pending only when it exists, parses, and differs from rollback_ack.
   A matching ack dismisses the notice without a floor write. Root
   later removes both files. Save does not create or remove
   rollback_notice. Save writes rollback_ack when have_rollback_build
   is set and rollback_notice is 0. Save does not create staged/READY
   and does not write the build file. */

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
    uint32_t rollback_build;
    int have_rollback_build;
    int apply_attempts;
    unsigned char attempts_sha[32];
    int have_attempts_sha;
    int staged_ready;
    unsigned char staged_manifest_sha[32];
    int have_manifest_sha;
    uint32_t floor;
    uint32_t bad_build;
    uint32_t running_build;
    uint64_t issued_at;
} pf_upd_state;

int pf_upd_state_load(const pf_upd_state_paths *p, pf_upd_state *out);
int pf_upd_state_save(const pf_upd_state_paths *p, const pf_upd_state *in);

/* Open a regular file for reading without blocking on a FIFO or waiting
   on a writer. open(O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC), fstat
   S_ISREG, then clear O_NONBLOCK. Returns fd >= 0. ENOENT sets
   *missing to 1 and returns -1. A non-regular path, a symlink, and any
   other refusal return -1 with *missing 0. missing may be NULL. */
int pf_upd_open_reg(const char *path, int *missing);

/* Read at most cap bytes of a regular file through pf_upd_open_reg.
   Missing is 0 with *n 0. A non-regular path, a file larger than cap,
   and a short read are -1 with *missing 0. */
int pf_upd_read_reg(const char *path, unsigned char *buf, size_t cap, size_t *n, int *missing);

/* Directory is opened O_DIRECTORY|O_NOFOLLOW. The temp leaf is
   ".<name>.tmp", created O_CREAT|O_EXCL|O_NOFOLLOW. A symlink directory,
   target, or temp name fails closed and writes nothing. */
int pf_upd_write_atomic(const char *dir, const char *name, const void *data, size_t n);

/* PF_VERSION and PF_BUILD_NUM from a build file. A missing file is an empty
   version, build 0, and 0. A bad version line leaves ver empty and still
   returns the build. A duplicate of either key, or a bad build line, is -1. */
int pf_upd_build_file_read(const char *path, char *ver, size_t nver, uint32_t *build);

#endif
