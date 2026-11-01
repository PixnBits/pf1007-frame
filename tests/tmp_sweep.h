#ifndef PF_TMP_SWEEP_H
#define PF_TMP_SWEEP_H

#include <stddef.h>

/* Registry of pf1007-* paths this process created. The exit sweep deletes
   only those paths. It does not scan /tmp. */

/* Absolute directory new tests should use. TMPDIR when that is absolute,
   otherwise /tmp. */
const char *pf_tmp_root(void);

/* Write root/leaf into dst. leaf is a basename (a mkdtemp or mkstemp
   template). 0 on success. On failure dst is empty. */
int pf_tmp_template(char *dst, size_t n, const char *leaf);

/* Record a pf1007-* path this process asked a child to create (a shell
   redirect). Ignored unless the basename starts with pf1007-. */
void pf_tmp_note(const char *path);

/* How many paths are recorded. */
int pf_tmp_sweep_mark(void);

/* Delete paths recorded at index >= mark. Earlier paths stay. */
void pf_tmp_sweep_since(int mark);

/* Delete every recorded path. atexit calls this in the registering process. */
void pf_tmp_sweep_run(void);

#endif
