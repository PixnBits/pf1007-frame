#ifndef PF_DEV_HOOK_UI_H
#define PF_DEV_HOOK_UI_H

/* LVGL pointer wired to the dev-hook socket. Dev builds only.
   The simulator passes the directory it already created.
   Frame-dev calls prepare, then open_prepared, from fbdev_main.c. */

/* When PF_RUN_DIR is unset, mkdtemp a private directory (mode 0700) and set it.
   When it is set, require an existing euid-owned mode-0700 directory that is
   not a symlink. A missing directory is not created. */
int pf_dev_hook_ui_prepare(void);
int pf_dev_hook_ui_open(const char *dir);
int pf_dev_hook_ui_open_prepared(void);
void pf_dev_hook_ui_pump(void);
void pf_dev_hook_ui_close(void);
/* One layout-point tap: gesture contact, then the hook pointer. */
int pf_dev_hook_ui_pixel(int x, int y);

#endif
