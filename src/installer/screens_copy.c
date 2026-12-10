/* On-screen installer copy. Dump text stays in screens.c. */
#include "screens.h"
#include "screens_copy.h"

#include <stdio.h>
#include <string.h>

int pf_err_code_ok(const char *code)
{
    if (code == NULL || code[0] != 'E' || code[1] != '-') {
        return 0;
    }
    if (code[2] < '0' || code[2] > '9' || code[3] < '0' || code[3] > '9') {
        return 0;
    }
    if (code[4] == 0) {
        return 1;
    }
    if (code[4] != '.') {
        return 0;
    }
    if (code[5] < '0' || code[5] > '9' || code[6] < '0' || code[6] > '9') {
        return 0;
    }
    return code[7] == 0;
}

void pf_err_family(char *dst, size_t n, const char *code)
{
    if (dst == NULL || n == 0) {
        return;
    }
    if (!pf_err_code_ok(code)) {
        snprintf(dst, n, "%s", "E-00");
        return;
    }
    dst[0] = 'E';
    dst[1] = '-';
    dst[2] = code[2];
    dst[3] = code[3];
    if (n > 4) {
        dst[4] = 0;
    }
}

void pf_err_qr_url(char *dst, size_t n, const char *code)
{
    // # mutation-anchor: err-qr-title
    if (dst == NULL || n == 0) {
        return;
    }
    if (pf_err_code_ok(code)) {
        snprintf(dst, n, "%s&title=%s", PF_INSTALL_URL, code);
        return;
    }
    snprintf(dst, n, "%s", PF_INSTALL_URL);
    // # mutation-anchor: err-qr-title-end
}

/* Timed frame run (backup speed branch): ready 28 s, pass 1 11 min 54 s,
 * pass 2 23 min 45 s, verify 11 min 44 s, manifest 36 s, and extract
 * 2 min 52 s; 51 min 41 s in all. The hints round up from that run.
 * Step 1 is identify, layout, and formatting. The five hints sum to
 * about 52 minutes; the keep line says about 55 to leave a margin. */
static const char *const k_step_key[] = {
    "ready",
    "pass1",
    "pass2",
    "verify",
    "extract",
};
static const char *const k_step_label[] = {
    "Getting ready",
    "Reading the original software",
    "Saving the backup to the card",
    "Checking the backup",
    "Copying Wi-Fi and touch files",
};
static const char *const k_step_time[] = {
    "About 1 min",
    "About 12 min",
    "About 24 min",
    "About 12 min",
    "About 3 min",
};

int pf_copy_step_count(void) { return 5; }
const char *pf_copy_step_key(int i) { return (i >= 0 && i < 5) ? k_step_key[i] : ""; }
const char *pf_copy_step_label(int i) { return (i >= 0 && i < 5) ? k_step_label[i] : ""; }
const char *pf_copy_step_time(int i) { return (i >= 0 && i < 5) ? k_step_time[i] : ""; }
int pf_copy_step_index(const char *key) {
    int i;
    if (key == NULL) return -1;
    for (i = 0; i < 5; i++) {
        if (strcmp(key, k_step_key[i]) == 0) return i;
    }
    return -1;
}

static const struct {
    const char *key;
    const char *text;
} k_install_phase[] = {
    { "1:preflight", "Step 1 of 8: Checking internal storage" },
    { "2:stage", "Step 2 of 8: Preparing files" },
    { "3:zero", "Step 3 of 8: Clearing internal storage" },
    { "4:parts", "Step 4 of 8: Writing the new software" },
    { "5:head", "Step 5 of 8: Writing the disk start" },
    { "6:readback", "Step 6 of 8: Checking the copy" },
    { "7:boot0", "Step 7 of 8: Writing the startup files" },
    { "8:done", "Step 8 of 8: Finishing" },
};

int pf_copy_install_line(const char *step, char *dst, size_t n)
{
    const char *rest;
    size_t i;
    if (dst == NULL || n == 0) {
        return -1;
    }
    dst[0] = '\0';
    if (step == NULL) {
        return -1;
    }
    if (strcmp(step, "install") == 0) {
        return 0;
    }
    if (strncmp(step, "install:", 8) != 0) {
        return -1;
    }
    rest = step + 8;
    for (i = 0; i < sizeof k_install_phase / sizeof k_install_phase[0]; i++) {
        if (strcmp(rest, k_install_phase[i].key) == 0) {
            snprintf(dst, n, "%s", k_install_phase[i].text);
            return 0;
        }
    }
    return -1;
}

static const struct { const char *code; const char *what; const char *fix; } k_err[] = {
    { "E-01", "The frame\u2019s built-in storage wasn\u2019t found. This card may not be meant for this frame.", NULL },
    { "E-02", "The frame\u2019s built-in storage isn\u2019t laid out the way the installer expects, so it stopped to be safe.", NULL },
    { "E-03", "This card is too small to hold the backup.", "Use a bigger card and start again." },
    { "E-04", "This card isn\u2019t a fresh installer card.", "Write the installer onto the card again, then start again." },
    { "E-05", "The frame\u2019s built-in storage couldn\u2019t be read.", NULL },
    { "E-06", "The two copies of the backup didn\u2019t match, so the backup can\u2019t be trusted.", NULL },
    { "E-07", "Writing to the card failed, or the card is full.", "Try again with another card." },
    { "E-08", "The frame\u2019s original software wasn\u2019t where the installer expected it.", NULL },
    { "E-09", "The frame\u2019s Wi-Fi files weren\u2019t found in its original software.", NULL },
    { "E-10", "The frame\u2019s storage wasn\u2019t locked against changes, so the installer stopped before reading it.", NULL },
    { "E-11", "The installer couldn\u2019t tell which touch screen this frame has.", NULL },
    { "E-12", "The touch screen files couldn\u2019t be copied from the original software.", NULL },
    { "E-13", "The saved progress on the card failed its check twice.", "Write the installer onto the card again, then start again." },
    { "E-15", "The installer on this card is set up wrong.", "Write the installer onto the card again, then start again." },
    { "E-16", "The installer couldn\u2019t read the size of the card or of the frame\u2019s storage.", NULL },
    { "E-17", "The backup space on the card couldn\u2019t be found.", NULL },
    { "E-18", "The backup space on the card couldn\u2019t be prepared.", "Try again with another card." },
    { "E-31", "The touch screen didn\u2019t start, even after one restart.", NULL },
    { "E-32", "The touch or Wi-Fi files on the frame\u2019s internal storage could not be loaded.", "Leave the frame as it is and report this. The installer card can start it." },
    { "E-20", "The installer stopped before it finished writing to the frame\u2019s built-in storage.", NULL },
    { "E-21", "The backup on this card failed its last check.", "Write the installer onto the card again, then start again." },
    { "E-22", "The backup on this card is missing or incomplete.", "Write the installer onto the card again, then start again." },
    { "E-23", "The installer stopped during the boot-firmware step.", NULL },
    { "E-00", "Something unexpected stopped the installer.", NULL },
};

int pf_copy_error_count(void)
{
    return (int)(sizeof k_err / sizeof k_err[0]);
}

const char *pf_copy_error_code(int i)
{
    if (i < 0 || i >= pf_copy_error_count()) {
        return "";
    }
    return k_err[i].code;
}

const char *pf_copy_error_what(const char *code, const char **fix_out) {
    int i;
    char fam[8];
    const char *use = code;
    if (fix_out) *fix_out = NULL;
    if (use == NULL || use[0] == 0) use = "E-00";
    /* E-20.07 uses the E-20 sentence. */
    if (use[0] == 'E' && use[1] == '-'
            && use[2] >= '0' && use[2] <= '9'
            && use[3] >= '0' && use[3] <= '9'
            && use[4] == '.') {
        fam[0] = 'E';
        fam[1] = '-';
        fam[2] = use[2];
        fam[3] = use[3];
        fam[4] = 0;
        use = fam;
    }
    for (i = 0; i < (int)(sizeof k_err / sizeof k_err[0]); i++) {
        if (strcmp(k_err[i].code, use) == 0) {
            if (fix_out) *fix_out = k_err[i].fix;
            return k_err[i].what;
        }
    }
    for (i = 0; i < (int)(sizeof k_err / sizeof k_err[0]); i++) {
        if (strcmp(k_err[i].code, "E-00") == 0) {
            if (fix_out) *fix_out = k_err[i].fix;
            return k_err[i].what;
        }
    }
    return "";
}

const char pf_copy_progress_title[] = "Backing up your frame";

const char pf_copy_keep_title[] = "Keep it plugged in, with the card in.";

const char pf_copy_keep_body[] = "About 55 minutes in all. You don\u2019t need to touch anything. If the power goes off, turn the frame on again with the card in: it carries on where it stopped.";

// # mutation-anchor: check-extract-copy
const char pf_copy_keep_body_extract[] = "Next, it will ask before installing. The frame may restart once by itself; that\u2019s normal. If the power goes off, turn it back on with the card in.";
// # mutation-anchor: check-extract-copy-end

const char pf_copy_now[] = "Now";

const char pf_copy_done_word[] = "Done";

const char pf_copy_error_title[] = "Installation stopped";

const char pf_copy_error_safe[] = "Nothing on the frame was changed.";

const char pf_copy_error_step0[] = "Hold the power button until the screen goes dark, then take out the card.";

const char pf_copy_error_step1[] = "On a computer, open the card\u2019s PFREPORT drive and copy the file pf1007-report.txt.";

const char pf_copy_error_step2[] = "Report the problem at\ngithub.com/PixnBits/pf1007-frame/issues and attach only that file, never the backup: it can contain Wi-Fi passwords.";

const char pf_copy_qr_caption[] = "Scan to report";

const char pf_copy_c1_title[] = "Backup complete";

const char pf_copy_c1_lead[] = "The original software is saved on this card and checked twice.";

const char pf_copy_c1_row0[] = "Backup size";

const char pf_copy_c1_row1[] = "Wi-Fi and touch files";

const char pf_copy_c1_row2[] = "Saved at";

const char pf_copy_c1_path[] = "/backup/emmc-user.img.gz";

const char pf_copy_c1_fw_ok[] = "Copied";

const char pf_copy_c1_priv_title[] = "Keep this card private";

const char pf_copy_c1_priv_body[] = "The backup is a full copy of the frame\u2019s storage. It may include saved Wi-Fi passwords and account details. It stays on this card and is never uploaded. Anyone with the card can read it: keep it safe.";

const char pf_copy_c1_next[] = "Next";

const char pf_copy_c2_title[] = "Install PF1007?";

const char pf_copy_c2_question[] = "This replaces the frame\u2019s original software with PF1007. The original can only come back from the backup on this card. Afterwards the frame starts without the card.";

const char pf_copy_c2_risk[] = "Keep the card: it\u2019s your backup. If anything goes wrong, it can bring the frame back.";

const char pf_copy_c2_install[] = "Install\u2026";

const char pf_copy_c2_notnow[] = "Not now";

const char pf_copy_confirm_title[] = "Install now?";

const char pf_copy_confirm_body[] = "The frame\u2019s original software will be replaced. Keep the frame plugged in until it says it\u2019s done.";

const char pf_copy_confirm_yes[] = "Yes, install now";

const char pf_copy_confirm_back[] = "Go back";

const char pf_copy_notnow_title[] = "Nothing was changed";

const char pf_copy_notnow_body[] = "To use the frame as before, hold the power button until the screen goes dark, take out the card, then turn the frame on.";

const char pf_copy_notnow_later[] = "If you start the frame with this card again, it will ask again.";

const char pf_copy_unavail_title[] = "Install isn\u2019t ready yet";

const char pf_copy_unavail_body[] = "This version of the card can only make the backup. Nothing on the frame was changed.";

const char pf_copy_unavail_next[] = "Hold the power button until the screen goes dark, then take out the card. Keep it: it holds your backup.";

const char pf_copy_done_title[] = "PF1007 is installed";

const char pf_copy_done_body[] = "Before you use it, turn the frame off and take out the card.";

const char pf_copy_done_next[] = "Hold the power button until the screen goes dark, take out the card, then turn the frame on.";

const char pf_copy_done_keep[] = "Keep the card somewhere safe: it holds the backup and can bring the original software back.";

const char pf_copy_install_title[] = "Installing\u2026";

const char pf_copy_install_body[] = "The frame\u2019s original software is being replaced. Keep the frame plugged in, with the card in.";

const char pf_copy_install_keep[] = "If the power goes off, turn the frame on again with the card in: it carries on where it stopped.";

const char pf_copy_check_title[] = "Checking your backup";

const char pf_copy_check_lead[] = "Nothing on the frame has changed yet. We\u2019re making sure your backup is complete before we install.";

const char pf_copy_check_cap1[] = "Reading the backup file";

const char pf_copy_check_cap2[] = "Checking everything inside it";

// # mutation-anchor: no-unplug-claim
const char pf_copy_check_panel_title[] = "You don\u2019t need to do anything.";
// # mutation-anchor: no-unplug-claim-end

const char pf_copy_check_panel_body[] = "Nothing on the frame is being changed. The screen moves on by itself when the check is done.";

const char pf_copy_check_ok_title[] = "Backup checked";

const char pf_copy_check_ok_lead[] = "Your backup is complete and can be read back exactly.";

const char pf_copy_check_ok_hint[] = "Done";

const char pf_copy_check_hint_running_fmt[] = "Checking your backup \u00b7 %d%%";

const char pf_copy_check_hint_done[] = "Backup checked";

int pf_copy_check_est_minutes(unsigned long long raw_bytes, unsigned long long gz_bytes)
{
    double work;
    double m;
    long n;

    if (gz_bytes == 0) {
        work = ((double)raw_bytes / PF_CHECK_RAW_BPS) * 1.03;
    } else {
        work = (double)gz_bytes / PF_CHECK_GZ_BPS + (double)raw_bytes / PF_CHECK_RAW_BPS;
    }
    m = work / 60.0;
    if (m < 20.0) {
        n = (long)(m + 0.5);
    } else {
        n = 5 * (long)((m / 5.0) + 0.5);
    }
    if (n < 1) {
        n = 1;
    }
    if (n > 999) {
        n = 999;
    }
    return (int)n;
}

int pf_copy_check_show_pct(int phase_done, int pct)
{
    if (phase_done) {
        return 100;
    }
    if (pct < 0) {
        return 0;
    }
    // # mutation-anchor: check-pct-cap
    if (pct > 99) {
        return 99;
    }
    // # mutation-anchor: check-pct-cap-end
    return pct;
}

int pf_copy_check_hint_text(char *dst, size_t n, const char *hint)
{
    int num = 0;
    const char *p;

    if (dst == NULL || n == 0) {
        return -1;
    }
    dst[0] = 0;
    if (hint == NULL || hint[0] == 0) {
        return -1;
    }
    if (strcmp(hint, "almost") == 0) {
        snprintf(dst, n, "Almost done");
        return 0;
    }
    if (strcmp(hint, "done") == 0) {
        snprintf(dst, n, "%s", pf_copy_check_ok_hint);
        return 0;
    }
    if (strncmp(hint, "est:", 4) == 0) {
        p = hint + 4;
    } else if (strncmp(hint, "left:", 5) == 0) {
        p = hint + 5;
    } else {
        return -1;
    }
    if (p[0] < '1' || p[0] > '9') {
        return -1;
    }
    for (; *p; p++) {
        if (*p < '0' || *p > '9') {
            return -1;
        }
        num = num * 10 + (*p - '0');
        if (num > 999) {
            return -1;
        }
    }
    if (num < 1) {
        return -1;
    }
    if (strncmp(hint, "est:", 4) == 0) {
        if (num == 1) {
            snprintf(dst, n, "Usually about 1 minute");
        } else {
            snprintf(dst, n, "Usually about %d minutes", num);
        }
        return 0;
    }
    if (num == 1) {
        snprintf(dst, n, "About 1 minute left");
    } else {
        snprintf(dst, n, "About %d minutes left", num);
    }
    return 0;
}

int pf_installer_checking_text(char *buf, size_t cap, const char *phase,
    int pct, const char *hint)
{
    char hint_text[128];
    int done;

    if (buf == NULL || cap == 0) {
        return -1;
    }
    buf[0] = 0;
    if (pf_copy_check_hint_text(hint_text, sizeof hint_text, hint) != 0) {
        return -1;
    }
    done = phase != NULL && strcmp(phase, "done") == 0;
    if (done) {
        snprintf(buf, cap,
            "SCREEN checking\nPHASE done\nPCT %d\nHINT %s\nHINTTEXT %s\n"
            "TITLE %s\nLEAD %s\n",
            pct, hint, hint_text,
            pf_copy_check_ok_title, pf_copy_check_ok_lead);
        return 0;
    }
    snprintf(buf, cap,
        "SCREEN checking\nPHASE %s\nPCT %d\nHINT %s\nHINTTEXT %s\n"
        "TITLE %s\nLEAD %s\nCAPTION %s\nPANEL %s\nBODY %s\n",
        phase ? phase : "", pct, hint, hint_text,
        pf_copy_check_title, pf_copy_check_lead,
        (phase && phase[0] == '2') ? pf_copy_check_cap2 : pf_copy_check_cap1,
        pf_copy_check_panel_title, pf_copy_check_panel_body);
    return 0;
}

void pf_copy_confirm_variant(char *dst, size_t n, int variant, int minutes)
{
    if (dst == NULL || n == 0) {
        return;
    }
    if (minutes < 1) {
        minutes = 1;
    }
    if (minutes > 999) {
        minutes = 999;
    }
    if (variant == 3) {
        snprintf(dst, n,
            "Your backup has been checked. The frame\u2019s original software will be replaced. "
            "Keep the frame plugged in until it says it\u2019s done.");
        return;
    }
    if (variant == 2) {
        snprintf(dst, n,
            "We\u2019re still checking your backup. That changes nothing and is almost done. "
            "Then the frame\u2019s original software is replaced: keep the frame plugged in until it says it\u2019s done.");
        return;
    }
    if (variant == 1) {
        if (minutes == 1) {
            snprintf(dst, n,
                "We\u2019re still checking your backup. That changes nothing and needs about 1 more minute. "
                "Then the frame\u2019s original software is replaced: keep the frame plugged in until it says it\u2019s done.");
        } else {
            snprintf(dst, n,
                "We\u2019re still checking your backup. That changes nothing and needs about %d more minutes. "
                "Then the frame\u2019s original software is replaced: keep the frame plugged in until it says it\u2019s done.",
                minutes);
        }
        return;
    }
    if (minutes == 1) {
        snprintf(dst, n,
            "First we check your backup. That takes about 1 minute and changes nothing. "
            "Then the frame\u2019s original software is replaced: keep the frame plugged in until it says it\u2019s done.");
    } else {
        snprintf(dst, n,
            "First we check your backup. That takes about %d minutes and changes nothing. "
            "Then the frame\u2019s original software is replaced: keep the frame plugged in until it says it\u2019s done.",
            minutes);
    }
}

