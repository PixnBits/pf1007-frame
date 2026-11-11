#ifndef PF_UPDATE_MANIFEST_H
#define PF_UPDATE_MANIFEST_H

#include <stddef.h>
#include <stdint.h>

/* Signed text manifest. 48 MiB is the per-file ceiling. 96 MiB is the
   total. The signature is a DER ECDSA-Sig-Value of at most 80 bytes. */
#define PF_UPD_MANIFEST_MAX 4096
#define PF_UPD_KEYSET_MAX 4096
#define PF_UPD_SIG_MAX 80
#define PF_UPD_FILE_MAX (48u * 1024u * 1024u)
#define PF_UPD_TOTAL_MAX (96u * 1024u * 1024u)
#define PF_UPD_BUILD_JUMP_MAX 10000
/* Two years in seconds. Covers any sane release cadence and rejects a
   millisecond-for-second issued_at (those jump by ~1e12). */
#define PF_UPD_ISSUED_JUMP_MAX 63072000ull
/* When no issued_at is stored, refuse a value above 2100-01-01 00:00:00 UTC. */
#define PF_UPD_ISSUED_CEILING 4102444800ull
/* Device model. Not PF_UPD_BOARD: that enumerator is the mismatch code. */
#define PF_UPD_MODEL "pf1007"
/* Newest issued_at is a canonical decimal in this range. 0 means none. */
#define PF_UPD_ISSUED_MAX 9223372036854775807ull

enum {
    PF_UPD_OK = 0,
    PF_UPD_NOKEY = 1,
    PF_UPD_NOFILE = 2,
    PF_UPD_BADSIG = 3,
    PF_UPD_PARSE = 4,
    PF_UPD_BOARD = 5,
    PF_UPD_TAG = 6,
    PF_UPD_OLD = 7,
    PF_UPD_FLOOR = 8,
    PF_UPD_BAD = 9,
    PF_UPD_MINFROM = 10,
    PF_UPD_UNNUMBERED = 11,
    PF_UPD_JUMP = 12,
    PF_UPD_STALE = 13,
    PF_UPD_KEYSET = 14,
    PF_UPD_ISSUED = 15
};

typedef struct pf_upd_key pf_upd_key;

typedef struct {
    char name[64];
    char asset[80];
    uint64_t size;
    unsigned char sha256[32];
} pf_upd_file;

typedef struct {
    char board[33];
    char version[33];
    char tag[34];
    uint32_t build;
    uint64_t issued_at;
    int have_sde;
    uint64_t sde;
    uint32_t min_from;
    int have_keyset;
    uint32_t keyset;
    pf_upd_file file[3];
} pf_upd_manifest;

/* Local numbers the signed manifest is compared with. floor 0 is no
   floor. bad_build 0 is none. running_build below 1 is unnumbered.
   issued_at 0 is no stored issued_at. It is not a clock reading. */
typedef struct {
    uint32_t running_build;
    uint32_t floor;
    uint32_t bad_build;
    uint64_t issued_at;
} pf_upd_decide;

/* 0 on a strict parse. Does not check a signature. */
int pf_upd_manifest_parse(const void *manifest, size_t manifest_len, pf_upd_manifest *out);

/* Verify the slot-bound digest, then parse, then decide. *out is zeroed
   first. A successful parse is copied to *out even when the decision
   refuses. BADSIG, NOKEY, and a parse failure leave *out zeroed.
   dec NULL is PARSE. slot is 'a' or 'b'; anything else is BADSIG.
   The digest is SHA-256 of "PF1007-UPDATE-V2\\n", "slot=<slot>\\n", and
   the manifest bytes. COMPLETE still hashes the manifest bytes alone. */
int pf_upd_manifest_check(const pf_upd_key *key, const void *manifest, size_t manifest_len,
                          const void *sig, size_t sig_len, char slot, const pf_upd_decide *dec,
                          pf_upd_manifest *out);

/* 1 when file index has this size and sha256. */
int pf_upd_file_match(const pf_upd_manifest *m, int index, const unsigned char digest[32],
                      uint64_t nbytes);

const char *pf_upd_err_str(int err);

#ifdef PF_TEST
/* Test hook. The issued_at check does not call it. */
void pf_update_test_time_hook(void (*fn)(void));
#endif

#endif
