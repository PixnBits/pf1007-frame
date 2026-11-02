#ifndef PF_SOURCE_PHOTOS_H
#define PF_SOURCE_PHOTOS_H

/* Image files for one source live in <photo>/sources/<id>/.
   A fetcher may also store the same component in the photo root.
   <photo>/sources/index lists "id<TAB>name" lines. name is one component.
   The id "kept" leaves that source's copy and the photo-root copy in place.
   Another source's line leaves only the photo-root copy.
   A tombstone begins with PFSP, version 1, the source id, and generation. */

struct pf_show;

/* 0 when the line is stored. Rejects an unsafe id or name. */
int pf_source_photos_add(const char *photo_dir, const char *id, const char *name);
/* Record name as a kept photo. The file is not unlinked for another source. */
int pf_source_photos_keep(const char *photo_dir, const char *name);
/* Mark every indexed name of id as kept. 0 when there is no photo dir. */
int pf_source_photos_keep_source(const char *id);
/* 1 when a complete index line names this component. */
int pf_source_photos_named(const char *photo_dir, const char *name);
/* Record a name the fake fetcher writes so a photo-root copy is owned. */
void pf_source_photos_note_root(const char *id, const char *name);
/* Finish a valid pending tombstone for id, then drop leftover tomb names
   and a sy-root mark. 0 when there is nothing to finish or the names are gone. */
int pf_source_photos_clear_tomb(const char *id);
/* When id is the configured Synology source, record that this remove may
   delete photo-root sy- files. 0 when id is not that source or the mark is stored. */
int pf_source_photos_arm_sy_root(const char *id);

/* Delete id's files. 0 done, 1 paused for a later init,
   -1 before a durable tombstone, -2 when the name table is full. */
int pf_source_photos_remove(const char *id);
/* Finish a valid tombstone left by an interrupted remove.
   The hook, when set, performs the full source drop for that id. */
void pf_source_photos_set_recover(void (*fn)(const char *id));
void pf_source_photos_recover(void);

/* The open show drops landscape paths as soon as the index loses them.
   NULL clears the binding. */
void pf_source_photos_bind_show(struct pf_show *sh);

#ifdef PF_TEST
/* 0 off. 1 returns after the tombstone is durable. 2 returns after the
   first exclusive unlink. The frame build has no hook. */
void pf_source_photos_test_stop(int phase);
/* 0 restores the build cap. A smaller positive value is the test cap. */
void pf_source_photos_test_cap(int n);
#endif

#endif
