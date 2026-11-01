#ifndef PF_SOURCE_PHOTOS_H
#define PF_SOURCE_PHOTOS_H

/* Image files for one source live in <photo>/sources/<id>/.
   <photo>/sources/index lists "id<TAB>name" lines. name is one component.
   The id "kept" is a reference that remove does not delete. */

struct pf_show;

/* 0 when the line is stored. Rejects an unsafe id or name. */
int pf_source_photos_add(const char *photo_dir, const char *id, const char *name);
/* Record name as a kept photo. The file is not unlinked for another source. */
int pf_source_photos_keep(const char *photo_dir, const char *name);
/* 1 when any index line names this component. */
int pf_source_photos_named(const char *photo_dir, const char *name);

/* Delete id's files. 0 done, 1 paused for a later init, -1 before a tombstone. */
int pf_source_photos_remove(const char *id);
/* Finish a tombstone left by an interrupted remove. */
void pf_source_photos_recover(void);

/* The open show drops landscape paths as soon as the index loses them.
   NULL clears the binding. */
void pf_source_photos_bind_show(struct pf_show *sh);

#ifdef PF_TEST
/* 0 off. 1 returns after the tombstone is durable. 2 returns after the
   first exclusive unlink. The frame build has no hook. */
void pf_source_photos_test_stop(int phase);
#endif

#endif
