#ifndef PF_SINGLE_H
#define PF_SINGLE_H

/* One pf1007-ui. The lock file is /run/pf1007/ui.lock. It does not
   follow PF_RUN_DIR or the ready directory. This code does not create
   the directory. A missing directory is a refusal.

   The open is O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW, mode 0600. fstat
   refuses a descriptor that is not a regular file or whose owner is not
   the effective uid. flock(LOCK_EX|LOCK_NB) is the authority. The pid
   line written after that is diagnostic. The descriptor stays open until
   the process exits. The kernel drops the lock when the holder dies, so
   a leftover file does not block the next start.

   Returns 0, or PF_EXIT_RUNNING after exactly one stderr line.
   On refusal the caller must not open the framebuffer, an input node,
   or the dev-hook socket. */

int pf_single_acquire(void);

#ifdef PF_TEST
/* Production wait is 3000 ms. A test may shorten it. ms < 0 is 0. */
void pf_single_test_set_wait_ms(int ms);
/* Full path of the lock file. NULL or empty restores /run/pf1007/ui.lock.
   A path that does not fit is ignored and the fixed path is restored.
   Absent from shipping and frame-dev binaries. */
void pf_single_test_set_lock_path(const char *path);
/* Close the lock fd so a later fork does not inherit it. */
void pf_single_test_release(void);
void pf_single_test_reset(void);
#endif

#endif
