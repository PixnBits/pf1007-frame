#include "app.h"
#include "backend.h"
#include "config.h"
#include "store.h"
#include "tmp_sweep.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int fail_line(const char *what, int line) {
    fprintf(stderr, "FAIL remove ui %s:%d %s\n", __FILE__, line, what);
    return 1;
}

static int g_rc;

#define RCHECK(cond) do { if (!(cond) && fail_line(#cond, __LINE__)) { g_rc = 1; goto out; } } while (0)

int test_remove_ui(void) {
    char root[512];
    char cfg[576];
    char photo[576];
    char line[640];
    int drops;
    int w;
    int inited = 0;
    const char *err;
    const char *screen;
    g_rc = 1;
    w = snprintf(root, sizeof root, "%s/pf1007-rmui-XXXXXX", pf_tmp_root());
    if (w < 0 || (size_t)w >= sizeof root || !mkdtemp(root)) return 1;
    w = snprintf(cfg, sizeof cfg, "%s/cfg", root);
    if (w < 0 || (size_t)w >= sizeof cfg || mkdir(cfg, 0755) != 0) return 1;
    w = snprintf(photo, sizeof photo, "%s/ph", root);
    if (w < 0 || (size_t)w >= sizeof photo || mkdir(photo, 0755) != 0) return 1;
    pf_app_init(cfg, NULL);
    inited = 1;
    w = snprintf(line, sizeof line, "%s\n", photo);
    RCHECK(w > 0 && (size_t)w < sizeof line);
    RCHECK(pf_config_write("photo_dir", line, (size_t)w, 0) == 0);
    RCHECK(be_source_add_synology("uia", "viewer", "example-pass", "uia.local") == BE_OK);
    RCHECK(be_source_add_synology("uib", "viewer", "example-pass", "uib.local") == BE_OK);

    pf_app_test_set_keep(0);
    pf_app_test_open("07c-remove-confirm");
    RCHECK(pf_app_test_keep() == 1);

    pf_app_test_set_src("");
    drops = be_source_test_drops();
    RCHECK(pf_app_test_fire_remove() == BE_BAD_INPUT);
    RCHECK(be_source_test_drops() == drops);
    RCHECK(pf_store_source_find("example-nas", NULL) == 0);
    RCHECK(pf_store_source_find("uia", NULL) == 0);
    RCHECK(pf_store_source_find("uib", NULL) == 0);
    screen = pf_app_test_screen();
    RCHECK(screen && strncmp(screen, "07", 2) == 0);
    err = pf_app_test_remove_error();
    RCHECK(err && strstr(err, "Select a source") != NULL);

    pf_app_test_set_src("uia");
    pf_app_test_set_keep(0);
    pf_app_test_open("07-source-detail");
    pf_app_test_open("07c-remove-confirm");
    RCHECK(pf_app_test_keep() == 1);
    pf_app_test_set_keep(0);
    pf_app_test_open("07h-remove-holding");
    RCHECK(pf_app_test_keep() == 0); /* an unchecked box survives the hold */
    pf_app_test_open("07-source-detail");
    pf_app_test_open("07c-remove-confirm");
    RCHECK(pf_app_test_keep() == 1);
    RCHECK(pf_app_test_fire_remove() == BE_OK);
    RCHECK(pf_app_test_keep() == 1);
    RCHECK(pf_store_source_find("uia", NULL) != 0);
    RCHECK(pf_store_source_find("uib", NULL) == 0);
    g_rc = 0;
out:
    if (inited) pf_app_shutdown();
    return g_rc;
}
