#ifndef PF_STORE_H
#define PF_STORE_H

#include "backend.h"

int pf_store_init(const char *dir);
void pf_store_prefs_defaults(be_prefs_t *prefs);
int pf_store_prefs_get(be_prefs_t *prefs);
int pf_store_prefs_set(const be_prefs_t *prefs);
int pf_store_sources(be_source_t *out, int cap, int *n);
int pf_store_source_upsert(const be_source_t *src);
int pf_store_source_find(const char *id, be_source_t *out);
int pf_store_source_remove(const char *id);
/* New rows start at 1. A re-add of an existing id bumps the stored value.
   -1 when a leftover tombstone for this id cannot be removed. */
int pf_store_source_touch_gen(be_source_t *src);
int pf_store_secret_put(const char *prefix, const char *id, const char *value);
int pf_store_secret_del(const char *prefix, const char *id);

#endif
