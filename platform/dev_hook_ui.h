#ifndef PF_DEV_HOOK_UI_H
#define PF_DEV_HOOK_UI_H

/* LVGL pointer wired to the dev-hook socket. Dev builds only.
   The simulator passes the directory it already created.
   Frame-dev calls prepare, then open_prepared, from fbdev_main.c. */

/* When PF_RUN_DIR is unset, create /tmp/pf1007-run (mode 0700) and set it.
   When it is set, create that directory if it is missing. */
int pf_dev_hook_ui_prepare(void);
int pf_dev_hook_ui_open(const char *dir);
int pf_dev_hook_ui_open_prepared(void);
void pf_dev_hook_ui_pump(void);
void pf_dev_hook_ui_close(void);

#endif
