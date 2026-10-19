#ifndef PF_SOURCE_FLOW_H
#define PF_SOURCE_FLOW_H

/* Screen ids for the share-link setup flow. No LVGL. */

const char *pf_source_add_screen(void);
const char *pf_source_outcome_screen(int result);
const char *pf_source_remove_screen(int n);
const char *pf_source_after_remove(int n, int settings);
const char *pf_source_list_screen(int settings, int any_syncing);
const char *pf_source_detail_screen(int sync);

#endif
