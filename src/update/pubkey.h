#ifndef PF_UPDATE_PUBKEY_H
#define PF_UPDATE_PUBKEY_H

#include "manifest.h"

/* Marker text. A file that contains this text is a placeholder set and
   is refused before any signature check. */
#define PF_UPD_KEY_PLACEHOLDER "PF1007-UPDATE-KEY-PLACEHOLDER"

/* Named-curve P-256 SubjectPublicKeyInfo length. */
#define PF_UPD_SPKI_P256_LEN 91

/* Write the 91-byte named-curve P-256 SubjectPublicKeyInfo. 0 on success.
   Declared only when PF_TEST is set. */
#ifdef PF_TEST
int pf_upd_key_spki_der(const pf_upd_key *k, unsigned char out[PF_UPD_SPKI_P256_LEN]);
#endif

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

/* Ordered set of one or two P-256 public keys. number 0 is the image set. */
typedef struct pf_upd_keyset pf_upd_keyset;

/* 0 and *out set. Placeholder anywhere in the file is a placeholder set.
   Zero keys, more than two, a non-P-256 key, or two identical keys is NOKEY.
   One key is allowed in the pinned image file. */
int pf_upd_keyset_load(const char *path, pf_upd_keyset **out);

/* Persisted floor keyset when all three files exist and fully verify.
   If any of keyset, keyset.sig, or keyset.signer exists and the set does
   not fully verify, NOKEY: no fallback to the image set. Only when none
   of the three exist does the image set apply. */
int pf_upd_keyset_load_effective(const char *pinned, const char *floor_dir, pf_upd_keyset **out);

/* Parse a key-set object. Does not check a signature. */
int pf_upd_keyset_parse(const void *text, size_t n, pf_upd_keyset **out);

/* A set that does not own key. Placeholder and unusable keys yield count 0. */
int pf_upd_keyset_borrow(const pf_upd_key *key, pf_upd_keyset **out);

void pf_upd_keyset_free(pf_upd_keyset *ks);
int pf_upd_keyset_usable(const pf_upd_keyset *ks);
int pf_upd_keyset_placeholder(const pf_upd_keyset *ks);
int pf_upd_keyset_count(const pf_upd_keyset *ks);
uint32_t pf_upd_keyset_number(const pf_upd_keyset *ks);
const pf_upd_key *pf_upd_keyset_primary(const pf_upd_keyset *ks);
const pf_upd_key *pf_upd_keyset_backup(const pf_upd_keyset *ks);

/* 1 when either key in the set verifies the hash. */
int pf_upd_keyset_sig_ok(const pf_upd_keyset *ks, const unsigned char hash[32], const void *sig,
                         size_t sig_len);

/* SHA-256("PF1007-UPDATE-V2\\n" + "slot=<a|b>\\n" + manifest). -1 on a bad slot. */
int pf_upd_hash_update(char slot, const void *manifest, size_t n, unsigned char out[32]);

/* SHA-256("PF1007-KEYSET-V1\\n" + keyset bytes). */
int pf_upd_hash_keyset(const void *text, size_t n, unsigned char out[32]);

/* Backup key of trust only. Then the number must be greater than trust. */
int pf_upd_keyset_object_ok(const pf_upd_keyset *trust, const void *text, size_t n,
                            const void *sig, size_t sig_len, pf_upd_keyset **out);

/* Write keyset.signer, keyset, then keyset.sig. Refuses a number that is
   not greater than the number already trusted on disk. */
int pf_upd_keyset_store(const char *pinned, const char *floor_dir, const pf_upd_keyset *trust,
                        const void *text, size_t n, const void *sig, size_t sig_len);

/* Same rules as pf_upd_manifest_check, for every key in the set. */
int pf_upd_manifest_check_set(const pf_upd_keyset *ks, const void *manifest, size_t manifest_len,
                              const void *sig, size_t sig_len, char slot, const pf_upd_decide *dec,
                              pf_upd_manifest *out);

#endif
