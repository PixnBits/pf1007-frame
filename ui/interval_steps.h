#ifndef PF_INTERVAL_STEPS_H
#define PF_INTERVAL_STEPS_H

/* "Change photo every": 12 steps. Default is 60 (1 minute), not an end. */
int pf_interval_count(void);
int pf_interval_at(int index);
const char *pf_interval_label(int index);
/* Nearest step. Ties keep the earlier step. */
int pf_interval_index(int seconds);
/* dir < 0 is the minus end, dir > 0 is the plus end. */
int pf_interval_at_end(int seconds, int dir);

#endif
