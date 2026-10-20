#ifndef PF_RESET_H
#define PF_RESET_H

#include <stddef.h>

/* Factory erase in the UI's own directories. Does not reboot and does not
   switch the boot slot. 0 finished (marker gone). 1 stopped at a test point
   with the marker still present. -1 a step failed. Each config file is either
   the previous file or the new file. */

#define PF_RESET_STOP_NONE 0
#define PF_RESET_STOP_AFTER_MARKER 1
#define PF_RESET_STOP_AFTER_CONFIG 2
#define PF_RESET_STOP_AFTER_UNLINK 3
#define PF_RESET_STOP_MID_CACHE 4
#define PF_RESET_STOP_AFTER_SYNC 5

void pf_reset_test_stop(int stop);
/* The prefs write fails before rename. The marker stays. The old prefs stay. */
void pf_reset_test_fail_config(int enable);
/* Photo cache to erase. NULL clears it and the photo_dir file is used. */
void pf_reset_set_photo_dir(const char *dir);

int pf_reset_run(int erase_sources);
/* Finish ui/reset.pending. Does not request a reboot. 0 if nothing was pending or it finished. */
int pf_reset_resume(void);
/* 1 after the new prefs file was renamed in this process. */
int pf_reset_config_saved(void);

/* 1 when ui/other_slot says valid=1 and slot is a or b. Copies the slot letter. */
int pf_reset_other_slot(char *slot, size_t n);

#endif
