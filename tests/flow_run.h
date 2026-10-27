#ifndef PF_FLOW_RUN_H
#define PF_FLOW_RUN_H

#include "flow_parse.h"

#include <stddef.h>

/* Branch 0 is the main path. Each alt or variant row is another branch. */
int flow_branch_count(const flow_t *f);

/* 0 pass, 1 fail, 2 pending. why is a short reason. */
int flow_run_one(const flow_t *f, int branch, char *why, size_t cap);

/* Wrong password reaches 04e. A later right password survives a stale burst. */
int flow_stale_key_ui(char *why, size_t cap);
/* A persistent association to another SSID uses the 04e screen with honest copy. */
int flow_other_network_ui(char *why, size_t cap);
/* A saved row that is not connected joins with the stored key. The connected row does not. */
int flow_saved_tap_ui(char *why, size_t cap);

#endif
