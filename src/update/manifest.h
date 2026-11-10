#ifndef PF_UPDATE_MANIFEST_H
#define PF_UPDATE_MANIFEST_H

#include <stddef.h>
#include <stdint.h>

/* Signed text manifest. 48 MiB is the per-file ceiling. 96 MiB is the
   total. The signature is a DER ECDSA-Sig-Value of at most 80 bytes. */
#define PF_UPD_MANIFEST_MAX 4096
#define PF_UPD_SIG_MAX 80
#define PF_UPD_FILE_MAX (48u * 1024u * 1024u)
#define PF_UPD_TOTAL_MAX (96u * 1024u * 1024u)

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
    PF_UPD_UNNUMBERED = 11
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
    int have_sde;
    uint64_t sde;
    uint32_t min_from;
    pf_upd_file file[3];
} pf_upd_manifest;

/* Local numbers the signed manifest is compared with. floor 0 is no
   floor. bad_build 0 is none. running_build below 1 is unnumbered. */
typedef struct {
    uint32_t running_build;
    uint32_t floor;
    uint32_t bad_build;
} pf_upd_decide;

/* Verify the exact bytes, then parse, then decide. *out is zeroed first.
   A successful parse is copied to *out even when the decision refuses.
   BADSIG, NOKEY, and a parse failure leave *out zeroed. dec NULL is
   PARSE. */
int pf_upd_manifest_check(const pf_upd_key *key, const void *manifest, size_t manifest_len,
                          const void *sig, size_t sig_len, const pf_upd_decide *dec,
                          pf_upd_manifest *out);

/* 1 when file index has this size and sha256. */
int pf_upd_file_match(const pf_upd_manifest *m, int index, const unsigned char digest[32],
                      uint64_t nbytes);

const char *pf_upd_err_str(int err);

#endif
