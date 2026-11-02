#define _GNU_SOURCE
#include "backend.h"
#include "catalog.h"
#include "config.h"
#include "share_secret.h"
#include "show.h"
#include "slide.h"
#include "source_photos.h"
#include "src/sources/synology.h"
#include "store.h"
#include "tmp_sweep.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    if (g_n) (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        if (g_fail) (*g_fail)++; \
    } \
} while (0)

static const char A_LAND[] = "aaa-land";
static const char A_PORT[] = "aaa-port-xx";
static const char M_LAND[] = "mmmm-land!";
static const char M_PORT[] = "mm";
static const char S_LAND[] = "shared-land";
static const char S_PORT[] = "shared-port";
static const char B_LAND[] = "beta-land";
static const char B_PORT[] = "beta-port";
static const char HELD[] = "kept-photo";
static const char TOP[] = "top-level";
static const char KFILE[] = "keep-file";
static const char OUTSIDE[] = "outside-bytes";
static const char SECRET[] = "secret-bytes";
static const char NESTED[] = "nested-bytes";
static const char KEEPME[] = "keepme-bytes";
static const char GONE[] = "gone-bytes";
static const char OUTSEC[] = "out-secret";

static int write_at(const char *path, const char *data) {
    size_t n = strlen(data);
    int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return -1;
    if (write(fd, data, n) != (ssize_t)n) {
        close(fd);
        return -1;
    }
    return close(fd) == 0 ? 0 : -1;
}

static int spath(char *dst, size_t n, const char *photo, const char *id, const char *name) {
    int w = snprintf(dst, n, "%s/sources/%s/%s", photo, id, name);
    return w > 0 && (size_t)w < n;
}

static int add_file(const char *photo, const char *id, const char *name, const char *data) {
    char path[768];
    if (pf_source_photos_add(photo, id, name) != 0) return -1;
    if (!spath(path, sizeof path, photo, id, name)) return -1;
    return write_at(path, data);
}

static int add_rendition(const char *photo, const char *id, const char *stem, const char *land,
                         const char *port) {
    char nland[96], nport[96], njson[96], js[80];
    snprintf(nland, sizeof nland, "%s.land.jpg", stem);
    snprintf(nport, sizeof nport, "%s.port.jpg", stem);
    snprintf(njson, sizeof njson, "%s.json", stem);
    snprintf(js, sizeof js, "{\"file\":\"%s\"}", stem);
    if (add_file(photo, id, nland, land) != 0) return -1;
    if (add_file(photo, id, nport, port) != 0) return -1;
    if (add_file(photo, id, njson, js) != 0) return -1;
    return 0;
}

static int same_text(const char *path, const char *data) {
    char buf[128];
    size_t want = strlen(data);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;
    if (fd < 0 || want >= sizeof buf) return 0;
    n = read(fd, buf, sizeof buf);
    close(fd);
    return n == (ssize_t)want && memcmp(buf, data, want) == 0;
}

static int is_reg(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int is_link(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
}

static int index_line(const char *photo, const char *id, const char *name) {
    char path[768];
    char want[320];
    FILE *f;
    char line[1024];
    int w = snprintf(path, sizeof path, "%s/sources/index", photo);
    int nw = snprintf(want, sizeof want, "%s\t%s\n", id, name);
    if (w < 0 || (size_t)w >= sizeof path || nw < 0 || (size_t)nw >= sizeof want) return 0;
    f = fopen(path, "rb");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (strcmp(line, want) == 0) {
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

static int index_has(const char *photo, const char *id) {
    char path[768];
    FILE *f;
    char line[1024];
    size_t n;
    int w = snprintf(path, sizeof path, "%s/sources/index", photo);
    if (w < 0 || (size_t)w >= sizeof path) return 0;
    f = fopen(path, "rb");
    if (!f) return 0;
    n = strlen(id);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, id, n) == 0 && line[n] == '\t') {
            fclose(f);
            return 1;
        }
    }
    fclose(f);
    return 0;
}

static int cat_has(const char *photo, const char *needle) {
    pf_cat_photo_t items[32];
    int n = 0, i, hit = 0;
    if (pf_catalog_load(photo, items, 32, &n) != 0) return -1;
    for (i = 0; i < n; i++) {
        if (strstr(items[i].land, needle)) hit = 1;
    }
    return hit;
}

static void expect_kept(const char *photo) {
    char path[768];
    CHECK(spath(path, sizeof path, photo, "alpha", "s.land.jpg"));
    CHECK(!is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "s.port.jpg"));
    CHECK(!is_reg(path));
    CHECK(spath(path, sizeof path, photo, "beta", "b.land.jpg"));
    CHECK(same_text(path, B_LAND));
    CHECK(spath(path, sizeof path, photo, "beta", "b.port.jpg"));
    CHECK(same_text(path, B_PORT));
    CHECK(spath(path, sizeof path, photo, "alpha", "held.dat"));
    CHECK(same_text(path, HELD));
    CHECK(spath(path, sizeof path, photo, "ksrc", "k.dat"));
    CHECK(same_text(path, KFILE));
    snprintf(path, sizeof path, "%s/top.dat", photo);
    CHECK(same_text(path, TOP));
    CHECK(index_has(photo, "beta"));
    CHECK(index_has(photo, "kept"));
    CHECK(pf_store_source_find("beta", NULL) == 0);
}

static int point_photo(const char *dir) {
    char line[640];
    int w = snprintf(line, sizeof line, "%s\n", dir);
    if (w < 0 || (size_t)w >= sizeof line) return -1;
    return pf_config_write("photo_dir", line, (size_t)w, 0);
}

static void test_line_complete_partial(const char *root) {
    char dir[640];
    char path[768];
    int w;
    int fd;
    const char partial[] = "zz\tpartial.dat";
    w = snprintf(dir, sizeof dir, "%s/lineph", root);
    CHECK(w > 0 && (size_t)w < sizeof dir);
    CHECK(mkdir(dir, 0755) == 0);
    w = snprintf(path, sizeof path, "%s/sources", dir);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(mkdir(path, 0755) == 0);
    w = snprintf(path, sizeof path, "%s/sources/index", dir);
    CHECK(w > 0 && (size_t)w < sizeof path);
    fd = open(path, O_CREAT | O_WRONLY | O_EXCL | O_CLOEXEC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, partial, sizeof partial - 1) == (ssize_t)(sizeof partial - 1));
        CHECK(close(fd) == 0);
    }
    CHECK(pf_source_photos_named(dir, "partial.dat") == 0);
    CHECK(write_at(path, "zz\tpartial.dat\n") == 0);
    CHECK(pf_source_photos_named(dir, "partial.dat") == 1);
}

static void test_clear_tomb_on_add(const char *root, const char *cfg, const char *main_photo) {
    char side[640];
    char path[768];
    int w;
    w = snprintf(side, sizeof side, "%s/tombph", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);
    w = snprintf(path, sizeof path, "%s/sources", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(mkdir(path, 0755) == 0);
    w = snprintf(path, sizeof path, "%s/sources/tombid", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(mkdir(path, 0755) == 0);
    w = snprintf(path, sizeof path, "%s/sources/tombid/keep.dat", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "keep-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "PFSP\t1\ttombid\t1\nkeep.dat\n") == 0);
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone.tmp", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "PFSP\t1\ttombid\t1\n") == 0);
    CHECK(pf_store_source_find("tombid", NULL) != 0);
    CHECK(be_source_add_synology("tombid", "viewer", "example-pass", "tomb.local") == BE_OK);
    w = snprintf(path, sizeof path, "%s/sources/tombid/keep.dat", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone.tmp", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    CHECK(pf_store_source_find("tombid", NULL) == 0);
    CHECK(be_init(cfg) == 0);
    CHECK(pf_store_source_find("tombid", NULL) == 0);
    w = snprintf(path, sizeof path, "%s/sources/tombid/keep.dat", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    {
        be_source_t row;
        memset(&row, 0, sizeof row);
        w = snprintf(path, sizeof path, "%s/sources/tombid/keep.dat", side);
        CHECK(w > 0 && (size_t)w < sizeof path);
        CHECK(write_at(path, "keep-bytes") == 0);
        w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone", side);
        CHECK(w > 0 && (size_t)w < sizeof path);
        CHECK(write_at(path, "PFSP\t1\ttombid\t2\nkeep.dat\n") == 0);
        w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone.tmp", side);
        CHECK(w > 0 && (size_t)w < sizeof path);
        CHECK(write_at(path, "PFSP\t1\ttombid\t2\n") == 0);
        CHECK(be_source_add_synology("tombid", "viewer", "example-pass", "tomb.local") == BE_OK);
        CHECK(pf_store_source_find("tombid", &row) == 0);
        CHECK(row.generation == 2);
    }
    w = snprintf(path, sizeof path, "%s/sources/tombid/keep.dat", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "keep-bytes"));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone.tmp", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    CHECK(be_init(cfg) == 0);
    CHECK(pf_store_source_find("tombid", NULL) == 0);
    w = snprintf(path, sizeof path, "%s/sources/tombid/keep.dat", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "keep-bytes"));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sources/tombid/tombstone.tmp", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    CHECK(point_photo(main_photo) == 0);
}

static void test_sy_root_configured_id(const char *root, const char *main_photo) {
    char side[640];
    char path[768];
    char secret[64];
    int w;
    w = snprintf(side, sizeof side, "%s/syroot", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);
    CHECK(be_source_add_synology("sycur", "viewer", "example-pass", "sycur.local") == BE_OK);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://sycur.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(add_file(side, "sycur", "sy-cur.land.jpg", "cur-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sy-cur.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "cur-root") == 0);
    w = snprintf(path, sizeof path, "%s/sy-loose.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "loose-root") == 0);
    CHECK(be_source_remove("sycur", 0) == BE_OK);
    CHECK(spath(path, sizeof path, side, "sycur", "sy-cur.land.jpg") && !is_reg(path));
    w = snprintf(path, sizeof path, "%s/sy-cur.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sy-loose.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "loose-root"));
    w = snprintf(path, sizeof path, "%s/sources/sycur/sy-root.mark", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    CHECK(pf_config_remove("secrets/synology.conf") == 0);

    CHECK(be_source_add_synology("sydrop", "viewer", "example-pass", "sydrop.local") == BE_OK);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://sydrop.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(add_file(side, "sydrop", "sy-drop.land.jpg", "drop-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sy-drop.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "drop-root") == 0);
    CHECK(be_source_drop("sydrop", 0) == BE_OK);
    CHECK(spath(path, sizeof path, side, "sydrop", "sy-drop.land.jpg") && !is_reg(path));
    w = snprintf(path, sizeof path, "%s/sy-drop.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    w = snprintf(path, sizeof path, "%s/sources/sydrop/sy-root.mark", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    CHECK(pf_config_read("secrets/synology.conf", secret, sizeof secret, NULL) != 0);

    CHECK(be_source_add_synology("syother", "viewer", "example-pass", "syother.local") == BE_OK);
    CHECK(add_file(side, "syother", "sy-other.land.jpg", "other-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sy-other.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "other-root") == 0);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://sycur.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(be_source_remove("syother", 0) == BE_OK);
    CHECK(pf_config_remove("secrets/synology.conf") == 0);
    CHECK(spath(path, sizeof path, side, "syother", "sy-other.land.jpg") && !is_reg(path));
    w = snprintf(path, sizeof path, "%s/sy-other.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "other-root"));
    CHECK(point_photo(main_photo) == 0);
}

static void test_shared_root_only(const char *root, const char *main_photo) {
    char side[640];
    char path[768];
    int w;
    w = snprintf(side, sizeof side, "%s/shroot", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);
    CHECK(be_source_add_synology("holder", "viewer", "example-pass", "holder.local") == BE_OK);
    CHECK(be_source_add_synology("owner", "viewer", "example-pass", "owner.local") == BE_OK);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://owner.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(add_file(side, "holder", "sy-sh.land.jpg", "holder-bytes") == 0);
    CHECK(add_file(side, "owner", "sy-sh.land.jpg", "owner-bytes") == 0);
    CHECK(index_line(side, "holder", "sy-sh.land.jpg"));
    CHECK(index_line(side, "owner", "sy-sh.land.jpg"));
    w = snprintf(path, sizeof path, "%s/sy-sh.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "root-sh") == 0);
    CHECK(be_source_remove("owner", 0) == BE_OK);
    CHECK(spath(path, sizeof path, side, "owner", "sy-sh.land.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, side, "holder", "sy-sh.land.jpg") && same_text(path, "holder-bytes"));
    w = snprintf(path, sizeof path, "%s/sy-sh.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "root-sh"));
    CHECK(index_line(side, "holder", "sy-sh.land.jpg"));
    CHECK(!index_line(side, "owner", "sy-sh.land.jpg"));
    CHECK(pf_config_remove("secrets/synology.conf") == 0);
    CHECK(point_photo(main_photo) == 0);
}

static void test_sy_backfill_own_remove(const char *root, const char *main_photo) {
    char side[640];
    char path[768];
    char secret[64];
    int w;
    w = snprintf(side, sizeof side, "%s/syback", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);
    CHECK(be_source_add_synology("early", "viewer", "example-pass", "early.local") == BE_OK);
    w = snprintf(path, sizeof path, "%s/sy-early.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "early-root") == 0);
    CHECK(pf_source_photos_add(side, "early", "sy-early.land.jpg") == 0);
    CHECK(be_source_drop("early", 1) == BE_OK);
    CHECK(index_line(side, "kept", "sy-early.land.jpg"));
    w = snprintf(path, sizeof path, "%s/sy-hand.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "hand-root") == 0);
    w = snprintf(path, sizeof path, "%s/sy-sync.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "sync-root") == 0);
    w = snprintf(path, sizeof path, "%s/synology.index", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "owner\townsy\nsync\tck\tsy-sync\t0\n") == 0);
    CHECK(be_source_add_synology("ownsy", "viewer", "example-pass", "ownsy.local") == BE_OK);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://ownsy.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(pf_synology_test_backfill(side, "ownsy") == 0);
    CHECK(index_line(side, "kept", "sy-early.land.jpg"));
    CHECK(index_line(side, "kept", "sy-hand.land.jpg"));
    CHECK(!index_line(side, "ownsy", "sy-early.land.jpg"));
    CHECK(!index_line(side, "ownsy", "sy-hand.land.jpg"));
    CHECK(index_line(side, "ownsy", "sy-sync.land.jpg"));
    CHECK(!index_line(side, "kept", "sy-sync.land.jpg"));
    CHECK(be_source_drop("ownsy", 0) == BE_OK);
    w = snprintf(path, sizeof path, "%s/sy-early.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "early-root"));
    w = snprintf(path, sizeof path, "%s/sy-hand.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "hand-root"));
    w = snprintf(path, sizeof path, "%s/sy-sync.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(!is_reg(path));
    CHECK(pf_store_source_find("ownsy", NULL) != 0);
    CHECK(pf_config_read("secrets/synology.conf", secret, sizeof secret, NULL) != 0);
    CHECK(point_photo(main_photo) == 0);
}

static void test_sy_backfill_other_owner(const char *root, const char *main_photo) {
    char side[640];
    char path[768];
    char secret[64];
    int w;
    w = snprintf(side, sizeof side, "%s/syotherown", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);
    w = snprintf(path, sizeof path, "%s/sy-foreign.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "foreign-root") == 0);
    w = snprintf(path, sizeof path, "%s/synology.index", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "owner\tothersy\nforeign\tck\tsy-foreign\t0\n") == 0);
    CHECK(be_source_add_synology("cursy", "viewer", "example-pass", "cursy.local") == BE_OK);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://cursy.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(pf_synology_test_backfill(side, "cursy") == 0);
    CHECK(index_line(side, "kept", "sy-foreign.land.jpg"));
    CHECK(!index_line(side, "cursy", "sy-foreign.land.jpg"));
    CHECK(be_source_drop("cursy", 0) == BE_OK);
    w = snprintf(path, sizeof path, "%s/sy-foreign.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "foreign-root"));
    CHECK(pf_store_source_find("cursy", NULL) != 0);
    CHECK(pf_config_read("secrets/synology.conf", secret, sizeof secret, NULL) != 0);
    CHECK(point_photo(main_photo) == 0);
}

static void test_sy_root_mark_verify(const char *root, const char *main_photo) {
    char side[640];
    char path[768];
    int w;
    w = snprintf(side, sizeof side, "%s/symark", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);

    CHECK(be_source_add_synology("mkempty", "viewer", "example-pass", "mkempty.local") == BE_OK);
    CHECK(add_file(side, "mkempty", "sy-e.land.jpg", "e-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sy-e.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "e-root") == 0);
    CHECK(spath(path, sizeof path, side, "mkempty", "sy-root.mark"));
    CHECK(write_at(path, "") == 0);
    CHECK(be_source_remove("mkempty", 0) == BE_OK);
    w = snprintf(path, sizeof path, "%s/sy-e.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "e-root"));

    CHECK(be_source_add_synology("mkid", "viewer", "example-pass", "mkid.local") == BE_OK);
    CHECK(add_file(side, "mkid", "sy-i.land.jpg", "i-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sy-i.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "i-root") == 0);
    CHECK(spath(path, sizeof path, side, "mkid", "sy-root.mark"));
    CHECK(write_at(path, "otherid\t1\n") == 0);
    CHECK(be_source_remove("mkid", 0) == BE_OK);
    w = snprintf(path, sizeof path, "%s/sy-i.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "i-root"));

    CHECK(be_source_add_synology("mkgen", "viewer", "example-pass", "mkgen.local") == BE_OK);
    CHECK(add_file(side, "mkgen", "sy-g.land.jpg", "g-bytes") == 0);
    w = snprintf(path, sizeof path, "%s/sy-g.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(write_at(path, "g-root") == 0);
    CHECK(spath(path, sizeof path, side, "mkgen", "sy-root.mark"));
    CHECK(write_at(path, "mkgen\t99\n") == 0);
    CHECK(be_source_remove("mkgen", 0) == BE_OK);
    w = snprintf(path, sizeof path, "%s/sy-g.land.jpg", side);
    CHECK(w > 0 && (size_t)w < sizeof path);
    CHECK(same_text(path, "g-root"));

    CHECK(point_photo(main_photo) == 0);
}

static void test_tomb_finish_on_add(const char *root, const char *main_photo) {
    char side[640];
    char path[768];
    be_source_t row;
    int w;
    w = snprintf(side, sizeof side, "%s/tombfin", root);
    CHECK(w > 0 && (size_t)w < sizeof side);
    CHECK(mkdir(side, 0755) == 0);
    CHECK(point_photo(side) == 0);
    CHECK(be_source_add_synology("finid", "viewer", "example-pass", "fin.local") == BE_OK);
    CHECK(add_file(side, "finid", "gone.dat", "gone-bytes") == 0);
    memset(&row, 0, sizeof row);
    CHECK(pf_store_source_find("finid", &row) == 0);
    CHECK(row.generation == 1);
    CHECK(spath(path, sizeof path, side, "finid", "tombstone"));
    CHECK(write_at(path, "PFSP\t1\tfinid\t1\ngone.dat\n") == 0);
    CHECK(be_source_add_synology("finid", "viewer", "example-pass", "fin.local") == BE_OK);
    CHECK(spath(path, sizeof path, side, "finid", "gone.dat") && !is_reg(path));
    CHECK(spath(path, sizeof path, side, "finid", "tombstone") && !is_reg(path));
    CHECK(spath(path, sizeof path, side, "finid", "tombstone.tmp") && !is_reg(path));
    memset(&row, 0, sizeof row);
    CHECK(pf_store_source_find("finid", &row) == 0);
    CHECK(row.generation == 2);
    CHECK(point_photo(main_photo) == 0);
}

void test_source_photos(int *n, int *fail) {
    char root[512];
    char cfg[576];
    char photo[576];
    char line[640];
    char path[768];
    pf_show_t *sh = NULL;
    int w;
    int keep = 0;
    int nph = 0;
    uint64_t before = 0, after = 0;
    uint64_t excl;
    int setup = 1;

    g_n = n;
    g_fail = fail;
    pf_source_photos_test_stop(0);
    pf_source_photos_bind_show(NULL);

    w = snprintf(root, sizeof root, "%s/pf1007-srcph-XXXXXX", pf_tmp_root());
    if (w < 0 || (size_t)w >= sizeof root || !mkdtemp(root)) {
        CHECK(0);
        goto done;
    }
    w = snprintf(cfg, sizeof cfg, "%s/cfg", root);
    if (w < 0 || (size_t)w >= sizeof cfg) setup = 0;
    w = snprintf(photo, sizeof photo, "%s/ph", root);
    if (w < 0 || (size_t)w >= sizeof photo) setup = 0;
    if (!setup || mkdir(cfg, 0755) != 0 || mkdir(photo, 0755) != 0) {
        CHECK(0);
        goto done;
    }
    CHECK(be_init(cfg) == 0);
    w = snprintf(line, sizeof line, "%s\n", photo);
    CHECK(w > 0 && (size_t)w < sizeof line);
    CHECK(pf_config_write("photo_dir", line, (size_t)w, 0) == 0);

    CHECK(be_source_add_synology("alpha", "viewer", "example-pass", "alpha.local") == BE_OK);
    CHECK(be_source_add_synology("beta", "viewer", "example-pass", "beta.local") == BE_OK);
    CHECK(be_source_add_synology("ksrc", "viewer", "example-pass", "keep.local") == BE_OK);
    {
        be_source_t row;
        memset(&row, 0, sizeof row);
        CHECK(pf_store_source_find("alpha", &row) == 0);
        CHECK(row.generation == 1);
        CHECK(be_source_add_synology("alpha", "viewer", "example-pass", "alpha.local") == BE_OK);
        CHECK(pf_store_source_find("alpha", &row) == 0);
        CHECK(row.generation == 2);
    }
    CHECK(add_rendition(photo, "alpha", "a", A_LAND, A_PORT) == 0);
    CHECK(add_rendition(photo, "alpha", "m", M_LAND, M_PORT) == 0);
    CHECK(add_rendition(photo, "alpha", "s", S_LAND, S_PORT) == 0);
    CHECK(pf_source_photos_add(photo, "beta", "s.land.jpg") == 0);
    CHECK(pf_source_photos_add(photo, "beta", "s.port.jpg") == 0);
    CHECK(pf_source_photos_add(photo, "beta", "s.json") == 0);
    CHECK(add_rendition(photo, "beta", "b", B_LAND, B_PORT) == 0);
    CHECK(add_file(photo, "alpha", "held.dat", HELD) == 0);
    CHECK(pf_source_photos_keep(photo, "held.dat") == 0);
    CHECK(add_file(photo, "ksrc", "k.dat", KFILE) == 0);
    snprintf(path, sizeof path, "%s/top.dat", photo);
    CHECK(write_at(path, TOP) == 0);

    CHECK(pf_dir_has_photos(photo) == 1);
    CHECK(pf_dir_usage(photo, &nph, &before) == 0);
    CHECK(nph == 4);
    excl = (uint64_t)strlen(A_LAND) + (uint64_t)strlen(A_PORT) + (uint64_t)strlen(M_LAND) +
           (uint64_t)strlen(M_PORT) + (uint64_t)strlen(S_LAND) + (uint64_t)strlen(S_PORT);

    sh = pf_show_open(photo, NULL);
    CHECK(sh != NULL);
    if (sh) {
        pf_slide_t *sl = pf_show_slide(sh);
        int nx;
        pf_source_photos_bind_show(sh);
        CHECK(pf_slide_count(sl) == 4);
        CHECK(strstr(pf_slide_path(sl, pf_slide_shown(sl), 0), "/a.land.jpg") != NULL);
        nx = pf_slide_prefetch_next(sl);
        CHECK(nx >= 0);
        CHECK(strstr(pf_slide_path(sl, nx, 0), "/m.land.jpg") != NULL);
    }

    CHECK(be_source_remove("ksrc", 1) == BE_OK);
    CHECK(pf_store_source_find("ksrc", NULL) == 0);
    {
        be_source_t row;
        memset(&row, 0, sizeof row);
        CHECK(pf_store_source_find("ksrc", &row) == 0);
        CHECK(row.keep_photos == 1);
        CHECK(row.generation == 1);
    }
    CHECK(spath(path, sizeof path, photo, "ksrc", "k.dat"));
    CHECK(same_text(path, KFILE));
    CHECK(index_has(photo, "ksrc"));
    snprintf(path, sizeof path, "%s/sources/ksrc/tombstone", photo);
    CHECK(!is_reg(path));

    CHECK(be_source_remove("alpha", 0) == BE_OK);
    if (sh) {
        pf_slide_t *sl = pf_show_slide(sh);
        int nx, i, count;
        const char *cur = pf_slide_path(sl, pf_slide_shown(sl), 0);
        CHECK(pf_slide_count(sl) == 1);
        CHECK(strstr(cur, "/b.land.jpg") != NULL);
        CHECK(strstr(cur, "/s.land.jpg") == NULL);
        CHECK(strstr(cur, "/a.land.jpg") == NULL);
        CHECK(strstr(cur, "/m.land.jpg") == NULL);
        nx = pf_slide_prefetch_next(sl);
        CHECK(nx < 0);
        count = pf_slide_count(sl);
        for (i = 0; i < count; i++) {
            const char *p = pf_slide_path(sl, i, 0);
            CHECK(strstr(p, "/a.land.jpg") == NULL);
            CHECK(strstr(p, "/m.land.jpg") == NULL);
            CHECK(strstr(p, "/s.land.jpg") == NULL);
        }
        CHECK(pf_show_frame(sh, NULL, NULL, NULL, NULL) != 0);
        pf_source_photos_bind_show(NULL);
        pf_show_close(sh);
        sh = NULL;
    }

    CHECK(spath(path, sizeof path, photo, "alpha", "a.land.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "a.port.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "a.json") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "m.land.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "m.port.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "m.json") && !is_reg(path));
    CHECK(pf_dir_usage(photo, &nph, &after) == 0);
    CHECK(nph == 1);
    CHECK(after + excl == before);
    CHECK(cat_has(photo, "/a.land.jpg") == 0);
    CHECK(cat_has(photo, "/m.land.jpg") == 0);
    CHECK(cat_has(photo, "/s.land.jpg") == 0);
    CHECK(cat_has(photo, "/b.land.jpg") == 1);
    CHECK(!index_has(photo, "alpha"));
    CHECK(pf_store_source_find("alpha", NULL) != 0);
    snprintf(path, sizeof path, "%s/sources/alpha/tombstone", photo);
    CHECK(!is_reg(path));
    expect_kept(photo);

    CHECK(be_init(cfg) == 0);
    CHECK(spath(path, sizeof path, photo, "alpha", "a.land.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "alpha", "m.land.jpg") && !is_reg(path));
    CHECK(!index_has(photo, "alpha"));
    CHECK(pf_store_source_find("alpha", NULL) != 0);
    CHECK(cat_has(photo, "/a.land.jpg") == 0);
    CHECK(cat_has(photo, "/s.land.jpg") == 0);
    expect_kept(photo);

    CHECK(be_source_add_synology("sym", "viewer", "example-pass", "sym.local") == BE_OK);
    snprintf(path, sizeof path, "%s/outside.dat", root);
    CHECK(write_at(path, OUTSIDE) == 0);
    CHECK(pf_source_photos_add(photo, "sym", "link.dat") == 0);
    {
        char link[768];
        char *target = path;
        CHECK(spath(link, sizeof link, photo, "sym", "link.dat"));
        CHECK(symlink(target, link) == 0);
        CHECK(be_source_remove("sym", 0) == BE_OK);
        CHECK(is_link(link));
        CHECK(same_text(target, OUTSIDE));
        CHECK(!index_has(photo, "sym"));
        expect_kept(photo);
    }

    CHECK(pf_source_photos_add(photo, "bad", "../secret.dat") != 0);
    CHECK(pf_source_photos_add(photo, "bad", "nested/file.dat") != 0);
    CHECK(pf_source_photos_add(photo, "bad", "..") != 0);
    CHECK(pf_source_photos_add(photo, "bad", ".") != 0);
    CHECK(pf_source_photos_add(photo, "bad", "") != 0);
    CHECK(pf_source_photos_add(photo, "..", "gone.dat") != 0);
    CHECK(be_source_add_synology("bad", "viewer", "example-pass", "bad.local") == BE_OK);
    CHECK(add_file(photo, "bad", "gone.dat", GONE) == 0);
    snprintf(path, sizeof path, "%s/sources/secret.dat", photo);
    CHECK(write_at(path, SECRET) == 0);
    snprintf(path, sizeof path, "%s/outsec.dat", photo);
    CHECK(write_at(path, OUTSEC) == 0);
    snprintf(path, sizeof path, "%s/sources/bad/nested", photo);
    CHECK(mkdir(path, 0755) == 0);
    snprintf(path, sizeof path, "%s/sources/bad/nested/file.dat", photo);
    CHECK(write_at(path, NESTED) == 0);
    CHECK(spath(path, sizeof path, photo, "bad", "keepme.dat"));
    CHECK(write_at(path, KEEPME) == 0);
    {
        char raw[256];
        int fd;
        size_t raw_n;
        const char nulrec[] = "bad\tkeepme.dat\0zzz\n";
        snprintf(path, sizeof path, "%s/sources/index", photo);
        fd = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
        CHECK(fd >= 0);
        raw_n = (size_t)snprintf(raw, sizeof raw,
                                 "bad\t../secret.dat\n"
                                 "bad\t../../outsec.dat\n"
                                 "bad\tnested/file.dat\n"
                                 "bad\t.\n"
                                 "bad\t..\n"
                                 "bad\t\n");
        if (fd >= 0) {
            CHECK(write(fd, raw, raw_n) == (ssize_t)raw_n);
            CHECK(write(fd, nulrec, sizeof nulrec - 1) == (ssize_t)(sizeof nulrec - 1));
            close(fd);
        }
    }
    CHECK(be_source_remove("bad", 0) == BE_OK);
    CHECK(spath(path, sizeof path, photo, "bad", "gone.dat") && !is_reg(path));
    snprintf(path, sizeof path, "%s/sources/secret.dat", photo);
    CHECK(same_text(path, SECRET));
    snprintf(path, sizeof path, "%s/outsec.dat", photo);
    CHECK(same_text(path, OUTSEC));
    snprintf(path, sizeof path, "%s/sources/bad/nested/file.dat", photo);
    CHECK(same_text(path, NESTED));
    CHECK(spath(path, sizeof path, photo, "bad", "keepme.dat"));
    CHECK(same_text(path, KEEPME));
    CHECK(!index_has(photo, "bad"));
    expect_kept(photo);

    CHECK(be_source_add_synology("h1", "viewer", "example-pass", "h1.local") == BE_OK);
    CHECK(add_file(photo, "h1", "h1a.dat", "h1a") == 0);
    CHECK(add_file(photo, "h1", "h1b.dat", "h1b") == 0);
    pf_source_photos_test_stop(1);
    CHECK(be_source_remove("h1", 0) == BE_OK);
    CHECK(pf_store_source_find("h1", NULL) == 0);
    CHECK(index_has(photo, "h1"));
    snprintf(path, sizeof path, "%s/sources/h1/tombstone", photo);
    CHECK(is_reg(path));
    CHECK(spath(path, sizeof path, photo, "h1", "h1a.dat") && same_text(path, "h1a"));
    CHECK(spath(path, sizeof path, photo, "h1", "h1b.dat") && same_text(path, "h1b"));
    pf_source_photos_test_stop(0);
    CHECK(be_init(cfg) == 0);
    CHECK(spath(path, sizeof path, photo, "h1", "h1a.dat") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "h1", "h1b.dat") && !is_reg(path));
    snprintf(path, sizeof path, "%s/sources/h1/tombstone", photo);
    CHECK(!is_reg(path));
    CHECK(!index_has(photo, "h1"));
    CHECK(pf_store_source_find("h1", NULL) != 0);
    expect_kept(photo);

    CHECK(be_source_add_synology("h2", "viewer", "example-pass", "h2.local") == BE_OK);
    CHECK(add_file(photo, "h2", "h2a.dat", "h2a") == 0);
    CHECK(add_file(photo, "h2", "h2b.dat", "h2b") == 0);
    pf_source_photos_test_stop(2);
    CHECK(be_source_remove("h2", 0) == BE_OK);
    CHECK(pf_store_source_find("h2", NULL) == 0);
    CHECK(!index_has(photo, "h2"));
    snprintf(path, sizeof path, "%s/sources/h2/tombstone", photo);
    CHECK(is_reg(path));
    CHECK(spath(path, sizeof path, photo, "h2", "h2a.dat") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "h2", "h2b.dat") && same_text(path, "h2b"));
    pf_source_photos_test_stop(0);
    CHECK(be_init(cfg) == 0);
    CHECK(spath(path, sizeof path, photo, "h2", "h2a.dat") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "h2", "h2b.dat") && !is_reg(path));
    snprintf(path, sizeof path, "%s/sources/h2/tombstone", photo);
    CHECK(!is_reg(path));
    CHECK(!index_has(photo, "h2"));
    CHECK(pf_store_source_find("h2", NULL) != 0);
    expect_kept(photo);
    snprintf(path, sizeof path, "%s/outside.dat", root);
    CHECK(same_text(path, OUTSIDE));

    CHECK(be_source_add_synology("drop0", "viewer", "example-pass", "d0.local") == BE_OK);
    CHECK(be_source_add_synology("drop1", "viewer", "example-pass", "d1.local") == BE_OK);
    CHECK(add_file(photo, "drop0", "d0.dat", "d0") == 0);
    CHECK(add_file(photo, "drop1", "d1.dat", "d1") == 0);
    CHECK(be_source_drop("drop1", 1) == BE_OK);
    CHECK(pf_store_source_find("drop1", NULL) != 0);
    CHECK(spath(path, sizeof path, photo, "drop1", "d1.dat") && same_text(path, "d1"));
    snprintf(path, sizeof path, "%s/sources/drop1/tombstone", photo);
    CHECK(!is_reg(path));
    CHECK(index_has(photo, "drop1"));
    {
        char cache[64];
        CHECK(pf_share_cache_read("drop1", cache, sizeof cache) == 0);
        CHECK(strcmp(cache, "kept\n") == 0);
    }
    CHECK(be_source_drop("drop0", 0) == BE_OK);
    CHECK(pf_store_source_find("drop0", NULL) != 0);
    CHECK(spath(path, sizeof path, photo, "drop0", "d0.dat") && !is_reg(path));
    CHECK(!index_has(photo, "drop0"));
    CHECK(pf_share_cache_read("drop0", line, sizeof line) != 0);
    expect_kept(photo);

    CHECK(be_source_add_synology("mal", "viewer", "example-pass", "mal.local") == BE_OK);
    CHECK(add_file(photo, "mal", "mal.dat", "mal") == 0);
    snprintf(path, sizeof path, "%s/sources/mal/tombstone", photo);
    CHECK(write_at(path, "not-a-tomb\n") == 0);
    CHECK(be_init(cfg) == 0);
    CHECK(pf_store_source_find("mal", NULL) == 0);
    CHECK(spath(path, sizeof path, photo, "mal", "mal.dat") && same_text(path, "mal"));
    snprintf(path, sizeof path, "%s/sources/mal/tombstone", photo);
    CHECK(!is_reg(path));
    snprintf(path, sizeof path, "%s/sources/mal/tombstone.rejected", photo);
    CHECK(is_reg(path));
    CHECK(pf_config_read("secrets/src-mal", line, sizeof line, NULL) == 0);
    {
        char logp[768];
        char logb[2048];
        int saved, fd, init_rc;
        ssize_t nr;
        snprintf(logp, sizeof logp, "%s/tomb.log", root);
        saved = dup(2);
        fd = open(logp, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
        CHECK(saved >= 0 && fd >= 0);
        fflush(stderr);
        if (saved >= 0 && fd >= 0) dup2(fd, 2);
        init_rc = be_init(cfg);
        fflush(stderr);
        if (saved >= 0) dup2(saved, 2);
        if (fd >= 0) close(fd);
        if (saved >= 0) close(saved);
        CHECK(init_rc == 0);
        fd = open(logp, O_RDONLY | O_CLOEXEC);
        nr = fd >= 0 ? read(fd, logb, sizeof logb - 1) : 0;
        if (fd >= 0) close(fd);
        if (nr < 0) nr = 0;
        logb[nr] = 0;
        CHECK(strstr(logb, "tombstone rejected") == NULL);
        snprintf(path, sizeof path, "%s/sources/mal/tombstone", photo);
        CHECK(!is_reg(path));
        snprintf(path, sizeof path, "%s/sources/mal/tombstone.rejected", photo);
        CHECK(is_reg(path));
        CHECK(pf_store_source_find("mal", NULL) == 0);
        CHECK(spath(path, sizeof path, photo, "mal", "mal.dat") && same_text(path, "mal"));
    }
    expect_kept(photo);

    pf_source_photos_test_cap(2);
    CHECK(be_source_add_synology("cap", "viewer", "example-pass", "cap.local") == BE_OK);
    CHECK(add_file(photo, "cap", "c1.dat", "c1") == 0);
    CHECK(add_file(photo, "cap", "c2.dat", "c2") == 0);
    CHECK(add_file(photo, "cap", "c3.dat", "c3") == 0);
    CHECK(be_source_remove("cap", 0) == BE_LIMIT);
    CHECK(pf_store_source_find("cap", NULL) == 0);
    snprintf(path, sizeof path, "%s/sources/cap/tombstone", photo);
    CHECK(!is_reg(path));
    CHECK(spath(path, sizeof path, photo, "cap", "c1.dat") && same_text(path, "c1"));
    CHECK(spath(path, sizeof path, photo, "cap", "c3.dat") && same_text(path, "c3"));
    pf_source_photos_test_cap(0);
    expect_kept(photo);

    CHECK(be_source_add_synology("o1", "viewer", "example-pass", "o1.local") == BE_OK);
    CHECK(be_source_add_synology("o2", "viewer", "example-pass", "o2.local") == BE_OK);
    CHECK(add_file(photo, "o1", "same.jpg", "same-o1") == 0);
    CHECK(add_file(photo, "o2", "other.dat", "other") == 0);
    CHECK(spath(path, sizeof path, photo, "o2", "same.jpg"));
    CHECK(write_at(path, "same-o2") == 0);
    CHECK(be_source_remove("o1", 0) == BE_OK);
    CHECK(spath(path, sizeof path, photo, "o1", "same.jpg") && !is_reg(path));
    CHECK(spath(path, sizeof path, photo, "o2", "same.jpg") && same_text(path, "same-o2"));
    CHECK(spath(path, sizeof path, photo, "o2", "other.dat") && same_text(path, "other"));
    expect_kept(photo);

    {
        int n0 = 0, n1 = 0;
        uint64_t b0 = 0, b1 = 0;
        CHECK(pf_dir_usage(photo, &n0, &b0) == 0);
        CHECK(be_source_add_synology("e2e", "viewer", "example-pass", "e2e.local") == BE_OK);
        CHECK(be_source_fetch_store("e2e", "pic") == BE_OK);
        CHECK(pf_dir_usage(photo, &n1, &b1) == 0);
        CHECK(n1 == n0 + 1);
        CHECK(b1 > b0);
        CHECK(spath(path, sizeof path, photo, "e2e", "pic.land.jpg") && is_reg(path));
        CHECK(spath(path, sizeof path, photo, "e2e", "pic.port.jpg") && is_reg(path));
        CHECK(spath(path, sizeof path, photo, "e2e", "pic.json") && is_reg(path));
        CHECK(be_source_drop("e2e", 0) == BE_OK);
        CHECK(spath(path, sizeof path, photo, "e2e", "pic.land.jpg") && !is_reg(path));
        CHECK(spath(path, sizeof path, photo, "e2e", "pic.port.jpg") && !is_reg(path));
        CHECK(spath(path, sizeof path, photo, "e2e", "pic.json") && !is_reg(path));
        CHECK(pf_dir_usage(photo, &n1, &b1) == 0);
        CHECK(n1 == n0);
        CHECK(b1 == b0);
        CHECK(pf_store_source_find("e2e", NULL) != 0);
    }

    CHECK(be_source_add_synology("e2k", "viewer", "example-pass", "e2k.local") == BE_OK);
    CHECK(be_source_fetch_store("e2k", "keepic") == BE_OK);
    CHECK(be_source_drop("e2k", 1) == BE_OK);
    CHECK(spath(path, sizeof path, photo, "e2k", "keepic.land.jpg") && is_reg(path));
    CHECK(index_line(photo, "kept", "keepic.land.jpg"));
    CHECK(index_has(photo, "e2k"));
    CHECK(pf_store_source_find("e2k", NULL) != 0);

    CHECK(be_source_add_synology("syflat", "viewer", "example-pass", "sy.local") == BE_OK);
    CHECK(pf_source_photos_add(photo, "syflat", "syflat.land.jpg") == 0);
    CHECK(pf_source_photos_add(photo, "syflat", "syflat.port.jpg") == 0);
    CHECK(pf_source_photos_add(photo, "syflat", "syflat.json") == 0);
    snprintf(path, sizeof path, "%s/syflat.land.jpg", photo);
    CHECK(write_at(path, "flat-land") == 0);
    snprintf(path, sizeof path, "%s/syflat.port.jpg", photo);
    CHECK(write_at(path, "flat-port") == 0);
    snprintf(path, sizeof path, "%s/syflat.json", photo);
    CHECK(write_at(path, "{\"file\":\"syflat\"}") == 0);
    CHECK(be_source_remove("syflat", 0) == BE_OK);
    snprintf(path, sizeof path, "%s/syflat.land.jpg", photo);
    CHECK(same_text(path, "flat-land"));
    snprintf(path, sizeof path, "%s/syflat.port.jpg", photo);
    CHECK(same_text(path, "flat-port"));
    snprintf(path, sizeof path, "%s/syflat.json", photo);
    CHECK(same_text(path, "{\"file\":\"syflat\"}"));
    snprintf(path, sizeof path, "%s/top.dat", photo);
    CHECK(same_text(path, TOP));

    CHECK(be_source_add_synology("sec1", "viewer", "example-pass", "sec1.local") == BE_OK);
    CHECK(pf_share_secret_write("secrets/synology.conf",
                                 "https://sec1.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(pf_share_secret_write("secrets/synology-sec1.conf",
                                 "https://sec1.quickconnect.to/mo/sharing/AbCdEf", "pw") == 0);
    CHECK(add_file(photo, "sec1", "sec.dat", "sec") == 0);
    pf_source_photos_test_stop(1);
    CHECK(be_source_drop("sec1", 0) == BE_OK);
    CHECK(pf_config_read("secrets/synology.conf", line, sizeof line, NULL) != 0);
    CHECK(pf_config_read("secrets/synology-sec1.conf", line, sizeof line, NULL) != 0);
    CHECK(pf_config_read("secrets/src-sec1", line, sizeof line, NULL) != 0);
    CHECK(pf_store_source_find("sec1", NULL) == 0);
    CHECK(spath(path, sizeof path, photo, "sec1", "sec.dat") && same_text(path, "sec"));
    snprintf(path, sizeof path, "%s/sources/sec1/tombstone", photo);
    CHECK(is_reg(path));
    pf_source_photos_test_stop(0);
    CHECK(be_init(cfg) == 0);
    CHECK(spath(path, sizeof path, photo, "sec1", "sec.dat") && !is_reg(path));
    snprintf(path, sizeof path, "%s/sources/sec1/tombstone", photo);
    CHECK(!is_reg(path));
    CHECK(pf_store_source_find("sec1", NULL) != 0);
    CHECK(pf_config_read("secrets/synology.conf", line, sizeof line, NULL) != 0);
    CHECK(pf_config_read("secrets/synology-sec1.conf", line, sizeof line, NULL) != 0);
    CHECK(pf_config_read("secrets/src-sec1", line, sizeof line, NULL) != 0);
    expect_kept(photo);

    CHECK(be_source_add_synology("syown", "viewer", "example-pass", "syown.local") == BE_OK);
    CHECK(add_file(photo, "syown", "sy-own.land.jpg", "sy-own-bytes") == 0);
    snprintf(path, sizeof path, "%s/sy-own.land.jpg", photo);
    CHECK(write_at(path, "sy-own-root") == 0);
    snprintf(path, sizeof path, "%s/sy-stray.land.jpg", photo);
    CHECK(write_at(path, "sy-stray") == 0);
    snprintf(path, sizeof path, "%s/not-owned.jpg", photo);
    CHECK(write_at(path, "not-owned") == 0);
    CHECK(be_source_remove("syown", 0) == BE_OK);
    CHECK(spath(path, sizeof path, photo, "syown", "sy-own.land.jpg") && !is_reg(path));
    snprintf(path, sizeof path, "%s/sy-own.land.jpg", photo);
    CHECK(same_text(path, "sy-own-root"));
    snprintf(path, sizeof path, "%s/sy-stray.land.jpg", photo);
    CHECK(same_text(path, "sy-stray"));
    snprintf(path, sizeof path, "%s/not-owned.jpg", photo);
    CHECK(same_text(path, "not-owned"));

    CHECK(be_source_add_synology("frsrc", "viewer", "example-pass", "fr.local") == BE_OK);
    CHECK(be_source_fetch_store("frsrc", "fr") == BE_OK);
    snprintf(path, sizeof path, "%s/fr.land.jpg", photo);
    CHECK(write_at(path, "fr-root") == 0);
    CHECK(be_source_drop("frsrc", 0) == BE_OK);
    snprintf(path, sizeof path, "%s/fr.land.jpg", photo);
    CHECK(!is_reg(path));
    snprintf(path, sizeof path, "%s/not-owned.jpg", photo);
    CHECK(same_text(path, "not-owned"));

    CHECK(be_source_add_synology("trunc", "viewer", "example-pass", "trunc.local") == BE_OK);
    CHECK(add_file(photo, "trunc", "trunc.dat", "trunc-bytes") == 0);
    CHECK(spath(path, sizeof path, photo, "trunc", "also.dat"));
    CHECK(write_at(path, "also-bytes") == 0);
    {
        int fd;
        const char extra[] = "trunc\talso.dat";
        snprintf(path, sizeof path, "%s/sources/index", photo);
        fd = open(path, O_WRONLY | O_APPEND | O_CLOEXEC);
        CHECK(fd >= 0);
        if (fd >= 0) {
            CHECK(write(fd, extra, sizeof extra - 1) == (ssize_t)(sizeof extra - 1));
            close(fd);
        }
    }
    CHECK(be_source_remove("trunc", 0) == BE_ERR);
    CHECK(pf_store_source_find("trunc", NULL) == 0);
    CHECK(spath(path, sizeof path, photo, "trunc", "trunc.dat") && same_text(path, "trunc-bytes"));
    CHECK(spath(path, sizeof path, photo, "trunc", "also.dat") && same_text(path, "also-bytes"));
    snprintf(path, sizeof path, "%s/not-owned.jpg", photo);
    CHECK(same_text(path, "not-owned"));

    CHECK(be_source_add_synology("stale", "viewer", "example-pass", "stale.local") == BE_OK);
    CHECK(add_file(photo, "stale", "stale.dat", "stale-bytes") == 0);
    snprintf(path, sizeof path, "%s/sources/stale/tombstone", photo);
    CHECK(write_at(path, "PFSP\t1\tstale\t9\n") == 0);
    CHECK(be_init(cfg) == 0);
    CHECK(pf_store_source_find("stale", NULL) == 0);
    CHECK(spath(path, sizeof path, photo, "stale", "stale.dat") && same_text(path, "stale-bytes"));
    snprintf(path, sizeof path, "%s/sources/stale/tombstone", photo);
    CHECK(!is_reg(path));
    snprintf(path, sizeof path, "%s/sources/stale/tombstone.rejected", photo);
    CHECK(is_reg(path));

    {
        be_source_t row;
        char srcpath[768];
        int fd;
        const char oldrow[] = "oldrow\tsynology\toldrow\thost.local\t0\n";
        snprintf(srcpath, sizeof srcpath, "%s/sources.txt", cfg);
        fd = open(srcpath, O_WRONLY | O_APPEND | O_CLOEXEC);
        CHECK(fd >= 0);
        if (fd >= 0) {
            CHECK(write(fd, oldrow, sizeof oldrow - 1) == (ssize_t)(sizeof oldrow - 1));
            close(fd);
        }
        memset(&row, 0, sizeof row);
        CHECK(pf_store_source_find("oldrow", &row) == 0);
        CHECK(row.generation == 0);
    }

    {
        char realbase[640], linkbase[640], realph[640], linkph[640], line2[640];
        int w2;
        CHECK(snprintf(realbase, sizeof realbase, "%s/realbase", root) > 0);
        CHECK(snprintf(linkbase, sizeof linkbase, "%s/linkbase", root) > 0);
        CHECK(mkdir(realbase, 0755) == 0);
        CHECK(snprintf(realph, sizeof realph, "%s/ph", realbase) > 0);
        CHECK(mkdir(realph, 0755) == 0);
        CHECK(symlink(realbase, linkbase) == 0);
        CHECK(snprintf(linkph, sizeof linkph, "%s/ph", linkbase) > 0);
        CHECK(be_source_add_synology("slnk", "viewer", "example-pass", "slnk.local") == BE_OK);
        CHECK(add_file(realph, "slnk", "slnk.dat", "slnk-bytes") == 0);
        w2 = snprintf(line2, sizeof line2, "%s\n", linkph);
        CHECK(w2 > 0 && (size_t)w2 < sizeof line2);
        CHECK(pf_config_write("photo_dir", line2, (size_t)w2, 0) == 0);
        CHECK(be_source_remove("slnk", 0) == BE_ERR);
        CHECK(spath(path, sizeof path, realph, "slnk", "slnk.dat") && same_text(path, "slnk-bytes"));
        CHECK(pf_store_source_find("slnk", NULL) == 0);
        w2 = snprintf(line2, sizeof line2, "%s\n", photo);
        CHECK(w2 > 0 && (size_t)w2 < sizeof line2);
        CHECK(pf_config_write("photo_dir", line2, (size_t)w2, 0) == 0);
    }
    test_line_complete_partial(root);
    test_clear_tomb_on_add(root, cfg, photo);
    test_sy_root_configured_id(root, photo);
    test_shared_root_only(root, photo);
    test_sy_backfill_own_remove(root, photo);
    test_sy_backfill_other_owner(root, photo);
    test_sy_root_mark_verify(root, photo);
    test_tomb_finish_on_add(root, photo);
    expect_kept(photo);
    (void)keep;

done:
    pf_source_photos_test_stop(0);
    pf_source_photos_test_cap(0);
    pf_source_photos_bind_show(NULL);
    if (sh) pf_show_close(sh);
}
