#ifndef PF_FLOW_PARSE_H
#define PF_FLOW_PARSE_H

#include <stddef.h>

#define FLOW_MAX 32
#define FLOW_COUNT 29
#define FLOW_STEPS 64
#define FLOW_ENDS 16

typedef struct {
    int step_no;
    int alt_from; /* 0 when this row is not an alt */
    int variant;
    int v69;
    int screen_tbd;
    int input_tbd;
    int expected_tbd;
    char screen[192];
    char input[768];
    char expected[1280];
} flow_step_t;

typedef struct {
    char id[8];
    char title[200];
    int title_v69;
    int nsteps;
    flow_step_t steps[FLOW_STEPS];
    int nend;
    char end_line[FLOW_ENDS][512];
    int end_tbd[FLOW_ENDS];
} flow_t;

/* Returns the number of flows, or -1 on a hard parse error. */
int flow_parse(const char *path, flow_t *out, int cap);

/* 1 when actual (or also) satisfies expected. stay_col is the screen column
   used when expected names no screen token. */
int flow_screen_ok(const char *expected, const char *actual, const char *also,
                   const char *stay_col);

/* Expected cell with a later-note tail removed. The screen check uses this. */
void flow_primary(const char *in, char *out, size_t cap);

int flow_has_tbd(const flow_t *f);
int flow_has_v69(const flow_t *f);

/* One `Fnn  reason` per line. Blank lines and '#' comments are allowed.
   Returns the count, or -1. err receives a short reason. ids may be NULL
   when only the check is wanted. */
int flow_known_load(const char *path, char ids[][8], int cap, char *err, size_t err_n,
                    const flow_t *flows, int nflows);

#endif
