#ifndef PF_INSTALLER_SCREENS_COPY_H
#define PF_INSTALLER_SCREENS_COPY_H

#include <stddef.h>

int pf_copy_step_count(void);
const char *pf_copy_step_key(int i);
const char *pf_copy_step_label(int i);
const char *pf_copy_step_time(int i);
int pf_copy_step_index(const char *key);
/* install or install:N:name. Writes the step sentence, or empty for bare
 * install. Returns -1 for any other token. */
int pf_copy_install_line(const char *step, char *dst, size_t n);

/* Unknown codes return the E-00 sentence. *fix_out is NULL when there is none. */
int pf_copy_error_count(void);
const char *pf_copy_error_code(int i);
const char *pf_copy_error_what(const char *code, const char **fix_out);

extern const char pf_copy_progress_title[];
extern const char pf_copy_keep_title[];
extern const char pf_copy_keep_body[];
extern const char pf_copy_keep_body_extract[];
extern const char pf_copy_now[];
extern const char pf_copy_done_word[];
extern const char pf_copy_error_title[];
extern const char pf_copy_error_safe[];
extern const char pf_copy_error_step0[];
extern const char pf_copy_error_step1[];
extern const char pf_copy_error_step2[];
extern const char pf_copy_qr_caption[];
extern const char pf_copy_c1_title[];
extern const char pf_copy_c1_lead[];
extern const char pf_copy_c1_row0[];
extern const char pf_copy_c1_row1[];
extern const char pf_copy_c1_row2[];
extern const char pf_copy_c1_path[];
extern const char pf_copy_c1_fw_ok[];
extern const char pf_copy_c1_priv_title[];
extern const char pf_copy_c1_priv_body[];
extern const char pf_copy_c1_next[];
extern const char pf_copy_c2_title[];
extern const char pf_copy_c2_question[];
extern const char pf_copy_c2_risk[];
extern const char pf_copy_c2_install[];
extern const char pf_copy_c2_notnow[];
extern const char pf_copy_confirm_title[];
extern const char pf_copy_confirm_body[];
extern const char pf_copy_confirm_yes[];
extern const char pf_copy_confirm_back[];

/* Checking-screen copy. Speeds are bytes per second at the measured card rate. */
#define PF_CHECK_GZ_BPS 17000000.0
#define PF_CHECK_RAW_BPS 22500000.0

extern const char pf_copy_check_title[];
extern const char pf_copy_check_lead[];
extern const char pf_copy_check_cap1[];
extern const char pf_copy_check_cap2[];
extern const char pf_copy_check_panel_title[];
extern const char pf_copy_check_panel_body[];
extern const char pf_copy_check_ok_title[];
extern const char pf_copy_check_ok_lead[];
extern const char pf_copy_check_ok_hint[];
extern const char pf_copy_check_hint_running_fmt[];
extern const char pf_copy_check_hint_done[];

/* N from the size rule. gz_bytes 0 uses raw only, with the 1.03 factor. */
int pf_copy_check_est_minutes(unsigned long long raw_bytes, unsigned long long gz_bytes);
/* phase 1 or 2 caps at 99. The done phase is 100. */
int pf_copy_check_show_pct(int phase_done, int pct);
/* est:N, left:N, left:1, almost, done. Returns 0 when the token is valid. */
int pf_copy_check_hint_text(char *dst, size_t n, const char *hint);
/* variant 0 = A, 1 = B minutes, 2 = B almost, 3 = C. */
void pf_copy_confirm_variant(char *dst, size_t n, int variant, int minutes);
/* Text dump for --checking. pct is the value already capped for display. */
int pf_installer_checking_text(char *buf, size_t cap, const char *phase,
    int pct, const char *hint);
extern const char pf_copy_notnow_title[];
extern const char pf_copy_notnow_body[];
extern const char pf_copy_notnow_later[];
extern const char pf_copy_unavail_title[];
extern const char pf_copy_unavail_body[];
extern const char pf_copy_unavail_next[];
extern const char pf_copy_done_title[];
extern const char pf_copy_done_body[];
extern const char pf_copy_done_next[];
extern const char pf_copy_done_keep[];
extern const char pf_copy_install_title[];
extern const char pf_copy_install_body[];
extern const char pf_copy_install_keep[];

#endif
