#ifndef PF_UI_LOG_H
#define PF_UI_LOG_H

/* Installer UI breadcrumbs. stderr, PF_TRACE_SPOOL, and PF_UI_LOG_PERSIST.
 * No /dev node. The click helpers return whether the existing guard allows
 * the action. Callers keep the same side effects as before. */

void pf_ui_log_init(void);
void pf_ui_log(const char *event, const char *kv, int spool_fsync);
void pf_ui_screen(const char *name, const char *kv);
void pf_ui_confirm_lock(const char *state);
void pf_ui_yes_hold(int unlocked);
void pf_ui_decision(const char *value);
int pf_ui_guarded_click(const char *button, int armed, unsigned elapsed_ms);
int pf_ui_yes_click(int unlocked, int yes_armed);

#ifdef PF_INSTALLER_TEST
int pf_ui_events_script(void);
int pf_ui_spam(int n, int clicks_only);
#endif

#endif
