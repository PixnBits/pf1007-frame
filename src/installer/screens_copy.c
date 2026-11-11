/* On-screen installer copy. Dump text stays in screens.c. */
#include "screens_copy.h"

#include <string.h>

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
    const char *use = code;
    if (fix_out) *fix_out = NULL;
    if (use == NULL || use[0] == 0) use = "E-00";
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

const char pf_copy_keep_body_extract[] = "Almost done. You don\u2019t need to touch anything. The frame may restart once by itself; that\u2019s normal. If the power goes off, turn it on again with the card in.";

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

