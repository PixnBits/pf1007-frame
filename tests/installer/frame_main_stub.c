/* Stand-in for the LVGL screen loop. Linked only by the frame-seam test.
 * The frame image links screens.c instead. */
#include "screens.h"

#include <stdio.h>
#include <string.h>

static void note(const char *name)
{
    fprintf(stderr, "STUB %s\n", name);
}

static void zbuf(char *buf, size_t cap)
{
    if (buf != NULL && cap > 0) {
        buf[0] = 0;
    }
}

void pf_installer_error_text(char *buf, size_t cap, const char *code,
    const char *what, const char *why, const char *need)
{
    (void)code;
    (void)what;
    (void)why;
    (void)need;
    zbuf(buf, cap);
}

void pf_installer_consent1_text(char *buf, size_t cap, const char *sha_short,
    const char *size_text, const char *gz_text, const char *fw_status)
{
    (void)sha_short;
    (void)size_text;
    (void)gz_text;
    (void)fw_status;
    zbuf(buf, cap);
}

void pf_installer_consent2_text(char *buf, size_t cap, const char *question,
    const char *risk)
{
    (void)question;
    (void)risk;
    zbuf(buf, cap);
}

void pf_installer_notnow_text(char *buf, size_t cap)
{
    zbuf(buf, cap);
}

void pf_installer_unavailable_text(char *buf, size_t cap)
{
    zbuf(buf, cap);
}

int pf_installer_run_error(const char *code, const char *what, const char *why,
    const char *need)
{
    (void)code;
    (void)what;
    (void)why;
    (void)need;
    note("run_error");
    return 0;
}

int pf_installer_run_consent(const char *sha_short, const char *size_text,
    const char *gz_text, const char *fw_status, const char *question,
    const char *risk, char *decision, size_t decision_cap)
{
    (void)sha_short;
    (void)size_text;
    (void)gz_text;
    (void)fw_status;
    (void)question;
    (void)risk;
    note("run_consent");
    if (decision == NULL || decision_cap == 0) {
        return 1;
    }
    snprintf(decision, decision_cap, "install-from-ui");
    return 0;
}

int pf_installer_run_progress(const char *step)
{
    fprintf(stderr, "STUB run_progress %s\n", step != NULL ? step : "");
    return 0;
}

void pf_installer_set_check_status(const char *path, unsigned long long raw_bytes,
    unsigned long long gz_bytes)
{
    (void)path;
    (void)raw_bytes;
    (void)gz_bytes;
}

int pf_installer_run_checking(const char *phase, int pct, const char *hint)
{
    fprintf(stderr, "STUB run_checking %s %d %s\n",
        phase != NULL ? phase : "", pct, hint != NULL ? hint : "");
    return 0;
}

int pf_installer_run_done(void)
{
    note("run_done");
    return 0;
}

int pf_installer_run_notnow(void)
{
    note("run_notnow");
    return 0;
}

int pf_installer_run_unavailable(void)
{
    note("run_unavailable");
    return 0;
}
