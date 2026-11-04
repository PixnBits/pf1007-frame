#ifndef PF_INSTALLER_SCREENS_H
#define PF_INSTALLER_SCREENS_H

#include <stddef.h>

#define PF_INSTALL_URL \
    "https://github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml"

void pf_installer_error_text(char *buf, size_t cap, const char *code,
    const char *what, const char *why, const char *need);
void pf_installer_consent1_text(char *buf, size_t cap, const char *sha_short,
    const char *size_text, const char *fw_status);
void pf_installer_consent2_text(char *buf, size_t cap, const char *question,
    const char *risk);
void pf_installer_notnow_text(char *buf, size_t cap);
void pf_installer_unavailable_text(char *buf, size_t cap);

#ifndef PF_INSTALLER_TEST
int pf_installer_run_error(const char *code, const char *what, const char *why,
    const char *need);
int pf_installer_run_consent(const char *sha_short, const char *size_text,
    const char *fw_status, const char *question, const char *risk,
    char *decision, size_t decision_cap);
#endif

#endif
