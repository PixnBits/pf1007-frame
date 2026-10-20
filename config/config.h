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
/* Like read, but refuses before copying bytes when the file is group/other
   accessible or owned by someone else. Returns -2 and leaves buf untouched. */
int pf_config_read_private(const char *relpath, char *buf, size_t cap, size_t *out_len);
int pf_config_remove(const char *relpath);

/* Bulk photo cache. Not /config: that directory holds small prefs and secrets. */
const char *pf_photo_dir_default(void);
/* Precedence: non-empty cli, then the photo_dir file in the config directory, then the default.
   The file is one line, the path. A missing or blank file is skipped. */
int pf_config_resolve_photo_dir(const char *cli, char *out, size_t n);

/* Test hook: the next write fails after the temp file is fsynced, before rename. */
void pf_config_debug_fail(int enable);

/* 1 when the config directory is missing (first boot) or can be opened.
   0 when it exists but cannot be read, or the unreadable hook is set.
   Missing is not a failure: SPEC T5 goes to screen 01. */
int pf_config_readable(void);
void pf_config_debug_unreadable(int enable);

#endif
