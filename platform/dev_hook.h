#ifndef PF_DEV_HOOK_H
#define PF_DEV_HOOK_H

#include <stddef.h>

/* Dev-build input socket. The frame image does not compile this.
   Socket: $PF_RUN_DIR/dev-hook.sock (the directory passed to start). */

int pf_dev_hook_start(const char *dir);
void pf_dev_hook_stop(void);
/* Read any client line and reply. Safe to call when no client is waiting. */
void pf_dev_hook_pump(void);

/* Same parser the socket uses. reply is one line without a newline.
   0 ok, -1 error. */
int pf_dev_hook_exec(const char *line, char *reply, size_t cap);

void pf_dev_hook_set_tap(void (*fn)(int x, int y));
void pf_dev_hook_set_text(void (*fn)(const char *utf8));
void pf_dev_hook_set_key(void (*fn)(const char *how));
void pf_dev_hook_set_screen(const char *(*fn)(void));

#endif
