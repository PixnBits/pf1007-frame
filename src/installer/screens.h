#ifndef PF_INSTALLER_SCREENS_H
#define PF_INSTALLER_SCREENS_H

#include <stddef.h>

#define PF_INSTALL_URL \
    "https://github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml"

/* True when code is E-NN or E-NN.MM. Anything else is not a subcode and
 * must not go in the QR payload. */
int pf_err_code_ok(const char *code);
/* Copy E-NN from E-NN.MM into dst. Invalid or empty becomes E-00. */
void pf_err_family(char *dst, size_t n, const char *code);
/* PF_INSTALL_URL, plus &title=CODE when code is a valid subcode/family. */
void pf_err_qr_url(char *dst, size_t n, const char *code);

void pf_installer_error_text(char *buf, size_t cap, const char *code,
    const char *what, const char *why, const char *need);
void pf_installer_consent1_text(char *buf, size_t cap, const char *sha_short,
    const char *size_text, const char *gz_text, const char *fw_status);
void pf_installer_consent2_text(char *buf, size_t cap, const char *question,
    const char *risk);
void pf_installer_notnow_text(char *buf, size_t cap);
void pf_installer_unavailable_text(char *buf, size_t cap);

#ifndef PF_INSTALLER_TEST
int pf_installer_run_error(const char *code, const char *what, const char *why,
    const char *need);
int pf_installer_run_consent(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status, const char *question,
    const char *risk, char *decision, size_t decision_cap);
int pf_installer_run_progress(const char *step);
int pf_installer_run_checking(const char *phase, int pct, const char *hint);
int pf_installer_run_done(void);
int pf_installer_run_notnow(void);
int pf_installer_run_unavailable(void);
/* Draw once onto its own screen. run_* calls these. */
void pf_installer_draw_text(const char *text);
void pf_installer_draw_error(const char *code, const char *what, const char *why,
    const char *need);
void pf_installer_draw_progress(const char *step);
void pf_installer_draw_checking(const char *phase, int pct, const char *hint);
/* path NULL turns the consent check off. Sizes feed the first estimate. */
void pf_installer_set_check_status(const char *path, unsigned long long raw_bytes,
    unsigned long long gz_bytes);
void pf_installer_draw_consent(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status, const char *question,
    const char *risk);
void pf_installer_draw_consent1(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status);
void pf_installer_draw_consent2(const char *question, const char *risk);
void pf_installer_draw_confirm(int locked);
void pf_installer_draw_notnow(void);
void pf_installer_draw_unavailable(void);
void pf_installer_draw_done(void);
void pf_installer_draw_install(void);
void pf_installer_draw_install_step(const char *step);
/* 1 when the QR ink is centered in its box, 0 when it is not, -1 if none. */
int pf_installer_debug_qr_centered(void);
/* Yes stays locked for this long after the confirm screen is shown. */
#define PF_CONFIRM_LOCK_MS 1000
/* Host screenshot tests read the consent loop. The frame loop does not. */
const char *pf_installer_debug_decision(void);
int pf_installer_debug_next(void);
void pf_installer_debug_reset(void);
/* Arm the confirm unlock timer. The real loop draws locked, then arms. */
void pf_installer_debug_arm_confirm(void);
int pf_installer_debug_unlocked(void);
int pf_installer_debug_yes_armed(void);
int pf_installer_debug_click_armed(void);
int pf_installer_debug_press_pending(void);
void pf_installer_debug_clear_decision(void);
#ifndef PF_TARGET_FRAME
void pf_installer_set_pump(void (*fn)(int phase));
void pf_installer_debug_pointer(int down, int x, int y);
int pf_installer_debug_button_center(const char *label, int *x, int *y);
const char *pf_installer_debug_view(void);
int pf_installer_debug_hint_at_present(void);
void pf_installer_debug_force_decision(const char *text);
#endif
#endif

#endif
