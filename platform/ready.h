#ifndef PF_READY_H
#define PF_READY_H

/* Ready signal for the supervisor. One file, written once, after the first
   present that follows the B0/B1/B2 handoff. Not a listening socket.
   $NOTIFY_SOCKET is not read.

   Path: $PF_RUN_DIR/pf1007-ui.ready, or /run/pf1007/pf1007-ui.ready.
   The directory must already exist. This code does not create it.
   --screen and the screenshot binary do not write it. */

void pf_ready_set_dir(const char *dir);
void pf_ready_set_dev_only(int on);
const char *pf_ready_build_sha(void);

/* past_handoff is 1 after the splash has left. Returns 1 when this call
   creates the file, 0 when it does not write, -1 when the write fails. */
int pf_ready_on_present(int past_handoff);

/* Unlink the ready file. A missing file is success. */
void pf_ready_on_exit(void);

#endif
