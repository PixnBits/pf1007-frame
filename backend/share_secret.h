#ifndef PF_SHARE_SECRET_H
#define PF_SHARE_SECRET_H

#include <stddef.h>

/* share_url= and password= lines. secret mode 0600 via pf_config_write.
   The password line is present even when the password is empty.
   Read refuses a group/other-accessible file or a file owned by someone
   else, and does not write into buf in that case (return -2). */

int pf_share_secret_write(const char *relpath, const char *url, const char *password);
int pf_share_secret_read(const char *relpath, char *buf, size_t cap, size_t *out_len);

/* cache/<id> holds "source" or "kept". Not a secret. */
int pf_share_cache_write(const char *id, const char *marker);
int pf_share_cache_read(const char *id, char *buf, size_t cap);

#endif
