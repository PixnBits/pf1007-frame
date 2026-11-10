#ifndef PF_UPDATE_PUBKEY_H
#define PF_UPDATE_PUBKEY_H

#include "manifest.h"

/* The shipped slot. It is not a PEM key. A file that contains this text
   is refused before any signature check. */
#define PF_UPD_KEY_PLACEHOLDER "PF1007-UPDATE-KEY-PLACEHOLDER"

/* 0 and *out set: a usable key, or the placeholder (usable is 0).
   PF_UPD_NOFILE when the path does not exist. PF_UPD_NOKEY for every
   other refusal, with *out NULL. */
int pf_upd_key_load(const char *path, pf_upd_key **out);
int pf_upd_key_usable(const pf_upd_key *k);
int pf_upd_key_placeholder(const pf_upd_key *k);
void pf_upd_key_free(pf_upd_key *k);

/* 1 when sig is a valid signature over the 32-byte SHA-256. */
int pf_upd_sig_ok(const pf_upd_key *key, const unsigned char hash[32], const void *sig,
                  size_t sig_len);

#endif
