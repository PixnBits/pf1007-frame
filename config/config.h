#ifndef PF_CONFIG_H
#define PF_CONFIG_H

#include <stddef.h>

/* Directory for config files. NULL keeps the current dir.
   Initial default is $PF_CONFIG_DIR or "/config". */
void pf_config_set_dir(const char *dir);
const char *pf_config_dir(void);

/* Atomic replace: temp file in the same directory, fsync, rename, fsync dir.
   secret != 0 creates the file with open(O_CREAT|O_EXCL, 0600), never chmod.
   On failure the previous file is left in place and the temp file is removed. */
int pf_config_write(const char *relpath, const void *data, size_t len, int secret);
int pf_config_read(const char *relpath, char *buf, size_t cap, size_t *out_len);
int pf_config_remove(const char *relpath);

/* Test hook: the next write fails after the temp file is fsynced, before rename. */
void pf_config_debug_fail(int enable);

#endif
