#ifndef PF_UPDATE_UI_H
#define PF_UPDATE_UI_H

#include <stddef.h>
#include <stdint.h>

/* Pure About & updates mapping. The app passes the last status copy.
   Screenshots link the weak stand-ins at the bottom of update_ui.c.
   The frame's service symbols replace those. */

enum {
    PF_UPD_UI_BTN_NONE = 0,
    PF_UPD_UI_BTN_CHECK = 1,
    PF_UPD_UI_BTN_CHECK_OFF = 2,
    PF_UPD_UI_BTN_INSTALL = 3,
    PF_UPD_UI_BTN_TRY = 4,
    PF_UPD_UI_BTN_OK = 5
};

enum {
    PF_UPD_UI_SOUND_NONE = 0,
    PF_UPD_UI_SOUND_SUCCESS = 1,
    PF_UPD_UI_SOUND_FAILURE = 2,
    PF_UPD_UI_SOUND_RESTART = 3
};

enum {
    PF_UPD_UI_KIND_PLAIN = 0,
    PF_UPD_UI_KIND_BUSY = 1,
    PF_UPD_UI_KIND_ALERT = 2
};

enum {
    PF_UPD_UI_GATE_OK = 0,
    PF_UPD_UI_GATE_NOWIFI = 1,
    PF_UPD_UI_GATE_CLOCK = 2
};

enum {
    PF_UPD_UI_PHASE_BROWSE = 0,
    PF_UPD_UI_PHASE_INSTALLING = 1,
    PF_UPD_UI_PHASE_RESTART_FAILED = 2,
    PF_UPD_UI_PHASE_NOTICE = 3
};

/* A user check that is still CHECKING shows the timeout once this passes.
   A stuck INSTALLING shows 32x once the install session's 60 s passes. */
#define PF_UPD_UI_CHECK_MS 90000
#define PF_UPD_UI_INSTALL_MS 60000
#define PF_UPD_UI_DRAIN_MS 1140
#define PF_UPD_UI_VER_MAX 12

typedef struct {
    int state;
    char offer[40];
    int64_t last_check;
    int error;
    int link_up;
    int clock_trusted;
    int check_on;
    int tap_only;
    char run_ver[40];
    uint32_t run_build;
    int show_updated;
    int user; /* this snapshot is the end of a check the user started, still on 32 */
    int user_pending;
    int64_t user_t0;
    int64_t now_mono_ms;
    int64_t deadline_mono;
    int phase;
    int opening;
    int ack_done;
    int precheck; /* PF_UPD_UI_GATE_* from the tap, or OK */
    int format_24;
    int64_t now_wall;
    const char *zone;
    int portrait;
} pf_upd_ui_in;

typedef struct {
    char key[32];
    char screen[48];
    int button;
    char button_label[24];
    int sound;
    int kind;
    int updates_hidden;
    int mode; /* 0 Automatic, 1 Ask first, 2 Off */
    char mode_value[48];
    char text[192];
    char line[3][96];
    int lines;
    char about_value[64];
    char settings30[64];
    char title[40];
    char headline[40];
    char body[5][120];
    int body_n;
} pf_upd_ui_out;

void pf_upd_ui_view(const pf_upd_ui_in *in, pf_upd_ui_out *out);

/* 1 when the caller should write *out_check and *out_tap. A tap on the
   selected option returns 0. tapped is 0 Automatic, 1 Ask first, 2 Off. */
int pf_upd_ui_option_write(int check_on, int tap_only, int tapped, int *out_check, int *out_tap);

/* 0 and a phrase in buf. last <= 0 returns -1. */
int pf_upd_ui_when(const char *zone, int64_t last, int64_t now, int format_24, char *buf, size_t n);

int pf_upd_ui_check_gate(int link_up, int clock_trusted);

/* Template with {new} {run} {when} still in place. applyfail is included
   and is not a row the view shows. NULL when the key is unknown. */
const char *pf_upd_ui_copy(const char *key);

/* Greedy wrap at 13.7 px a character. The count is the lines the string needs. */
int pf_upd_ui_lines_fit(const char *text, int width_px);

/* Status text origin for the live copy of the layout. line is 0..2. */
void pf_upd_ui_status_geom(int portrait, int kind, int lines, int button, int updates_hidden,
                           int line, int *x, int *y, int *w);
void pf_upd_ui_mark_geom(int portrait, int kind, int lines, int *x, int *y);

typedef struct {
    int active;
    int quiet;
    int delay_ms;
    int restart_sound;
    int64_t begin_mono;
    int requested;
    int64_t request_mono;
    int failed;
    int failure_sound;
    int requests;
} pf_upd_ui_inst;

/* player_ok is 1 only when a restart chime will actually play. Quiet or a
   missing player passes 0 and adds no delay. */
void pf_upd_ui_inst_begin(pf_upd_ui_inst *s, int64_t now, int quiet, int player_ok);
/* 1 once, when the caller should call pf_update_request_install. */
int pf_upd_ui_inst_poll(pf_upd_ui_inst *s, int64_t now);
/* 1 once, when 32x should show and failure should play. */
int pf_upd_ui_inst_expired(pf_upd_ui_inst *s, int64_t now);
/* 1 only for the OK tap. Back is 0. */
int pf_upd_ui_ack(int ok_tapped);

/* 0 when the named chime actually played. #81 is absent on this tree, so
   the weak body returns -1 and the caller adds no drain. */
int pf_sound_play(const char *name);

#endif
