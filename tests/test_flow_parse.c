#define _GNU_SOURCE
#include "flow_parse.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "tmp_sweep.h"

void test_flow_parse(int *n, int *fail) {
    static flow_t flows[FLOW_MAX];
    int nf;
    int i;
    int saw_f08_busy = 0;
    int saw_f08_never = 0;
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)

    nf = flow_parse("docs/flows/FLOWS.md", flows, FLOW_MAX);
    CHECK(nf == FLOW_COUNT);
    if (nf != FLOW_COUNT) return;
    CHECK(strcmp(flows[0].id, "F01") == 0);
    CHECK(strcmp(flows[27].id, "F28") == 0);
    CHECK(strcmp(flows[28].id, "F29") == 0);
    CHECK(flows[0].nsteps >= 12);
    CHECK(flow_screen_ok("04 → 04s \"Connected\"", "04s-wifi-connected", NULL, "04") == 1);
    CHECK(flow_screen_ok("02", "02e-wifi-none", NULL, "02") == 0);
    CHECK(flow_screen_ok("02", "02-wifi-list", NULL, "01") == 1);
    CHECK(flow_screen_ok("02-looking", "02-wifi-list-looking", NULL, "02") == 1);
    CHECK(flow_screen_ok("02-looking", "02-wifi-list", NULL, "02") == 0);
    CHECK(flow_screen_ok("02-scanning", "02-wifi-list-scanning", NULL, "02") == 1);
    CHECK(flow_screen_ok("02 (or 02-looking \"Looking\")", "02-wifi-list", NULL, "01") == 1);
    CHECK(flow_screen_ok("08 choices 10:00 PM", "08-preferences", NULL, "05") == 1);
    CHECK(flow_screen_ok("36 (§5 36: Back from 03 returns here)", "36-settings-wifi", NULL, "03") == 1);
    CHECK(flow_screen_ok("36 (§5 36: Back from 03 returns here)", "03-wifi-password", NULL, "03") == 0);
    CHECK(flow_screen_ok("06av: label", "06av-synology-link-invalid", NULL, "06a") == 1);
    CHECK(flow_screen_ok("06a (Back → 05s)", "06a-synology-form", NULL, "05s") == 1);
    CHECK(flow_screen_ok("06a (Back → 05s)", "05s-settings-photo-sources", NULL, "06a") == 0);
    CHECK(flow_screen_ok("08 choices 10:00 PM", "10-settings-hold", NULL, "08") == 0);
    CHECK(flow_screen_ok("20", "20t-tap-controls", NULL, "20") == 0);
    CHECK(flow_screen_ok("20 slideshow", "20-slideshow", "20t-tap-controls", "20") == 1);
    CHECK(flow_screen_ok("04s / 02", "02-wifi-list", NULL, "04s") == 1);
    CHECK(flow_screen_ok("no screen words here", "01-welcome", NULL, "01") == 1);
    CHECK(flow_screen_ok("title \"Wi-Fi isn't working\" for 10 seconds",
                         "02e-wifi-none", NULL, "02e") == 1);
    CHECK(flow_screen_ok("12 opens in 30 seconds", "12-power-menu", NULL, "20") == 1);
    CHECK(flow_screen_ok("10", "10", NULL, "20") == 1);
    CHECK(flow_screen_ok("B0/B1", "B1-ui-starting", NULL, "20") == 1);
    CHECK(flow_screen_ok("06a/06c", "06c-synology-checking", NULL, "06a") == 1);
    CHECK(flow_screen_ok(
              "06r \"Can't reach\" / \"relay\"; `retry` → 06c; `skip` → 05",
              "06r-relay-down", NULL, "06c") == 1);
    CHECK(flow_screen_ok(
              "06r \"Can't reach\" / \"relay\"; `retry` → 06c; `skip` → 05",
              "06c-synology-checking", NULL, "06c") == 0);
    CHECK(flow_screen_ok(
              "play icon \"Play\"; band hides after 8 s → 20p \"Paused\" 10 s",
              "20-slideshow", "20p-paused", "20t") == 1);
    CHECK(flow_screen_ok(
              "play icon \"Play\"; band hides after 8 s → 20p \"Paused\" 10 s",
              "20-slideshow", "20t-tap-controls", "20t") == 0);
    CHECK(flow_screen_ok(
              "next / previous photo (wraps); 20l \"Loading\" if not ready in 300 ms",
              "20-slideshow", "20p-paused", "20") == 1);
    CHECK(flow_screen_ok("reboot → 01; setup later reaches 05e",
                         "01-welcome", NULL, "11") == 1);
    CHECK(flow_screen_ok("reboot → 01; setup later reaches 05e",
                         "05e-sources-empty", NULL, "11") == 0);
    CHECK(flow_screen_ok(
              "B0 boot image (no text). B1 \"Starting\" only if UI start > 1 s; then 01",
              "01-welcome", NULL, "B0") == 1);
    CHECK(flow_screen_ok("03n \"Network name\", action Next → 03",
                         "03n-network-name", NULL, "02") == 1);
    CHECK(flow_screen_ok("03n \"Network name\", action Next → 03",
                         "03-wifi-password", NULL, "02") == 0);
    CHECK(flow_screen_ok("\"Kept photos (smithphotos)\" row \"On this frame\"",
                         "05-sources", NULL, "07c") == 1);
    CHECK(flow_screen_ok("\"Kept photos (smithphotos)\" row \"On this frame\"",
                         "07c-remove-confirm", NULL, "07c") == 0);
    CHECK(flow_screen_ok("04e; Back or `other-net` → 36; Smith Home reconnected",
                         "04e-wifi-wrong-password", NULL, "04") == 1);
    CHECK(flow_screen_ok("time.zone=America/Detroit; → 30p2, value \"Detroit\"; 37 then shows",
                         "30p2", NULL, "37c") == 1);
    CHECK(flow_screen_ok("time.zone=America/Detroit; → 30p2, value \"Detroit\"; 37 then shows",
                         "37-time-zone", NULL, "37c") == 0);
    CHECK(flow_screen_ok(
              "04x \"Can't set the clock\" `retry` \"Try again\" → 04 on the same network",
              "04x", NULL, "04") == 1);
    CHECK(flow_screen_ok(
              "04x \"Can't set the clock\" `retry` \"Try again\" → 04 on the same network",
              "04-wifi-connecting", NULL, "04") == 0);
    for (i = 0; i < nf; i++) {
        int s;
        CHECK(flows[i].id[0] == 'F');
        for (s = 0; s < flows[i].nsteps; s++) {
            const flow_step_t *st = &flows[i].steps[s];
            if (strcmp(flows[i].id, "F08") == 0 && strstr(st->expected, "stays busy")) {
                saw_f08_busy = 1;
                CHECK(st->expected_tbd == 0);
            }
            if (strcmp(flows[i].id, "F08") == 0 && strstr(st->input, "NTP never")) {
                saw_f08_never = 1;
                /* R2 resolved this cell to 06z. It is asserted, not TBD-spec. */
                CHECK(st->expected_tbd == 0);
            }
            if (strstr(st->expected, "TBD-spec")) CHECK(st->expected_tbd == 1);
        }
    }
    CHECK(saw_f08_busy == 1);
    CHECK(saw_f08_never == 1);
    CHECK(flow_has_v69(&flows[17]) == 1); /* F18 */
    {
        int s, saw = 0;
        /* "(variant, Settings mode)" is a side branch, not step 9 of the main path. */
        for (s = 0; s < flows[4].nsteps; s++) {
            if (!strstr(flows[4].steps[s].screen, "Settings mode")) continue;
            saw = 1;
            CHECK(flows[4].steps[s].variant == 1);
        }
        CHECK(saw == 1);
    }
    CHECK(flow_has_tbd(&flows[5]) == 0);  /* F06 */
    {
        char dir[384];
        if (pf_tmp_template(dir, sizeof dir, "pf1007-kparse-XXXXXX") != 0) dir[0] = 0;
        char path[160];
        char err[160];
        char ids[28][8];
        FILE *out;
        int k;
        CHECK(mkdtemp(dir) != NULL);
        snprintf(path, sizeof path, "%s/known-failing.txt", dir);
        out = fopen(path, "w");
        CHECK(out != NULL);
        if (out) {
            fputs("# comment\n\nF01  clock stays closed\nF08\treason two\n", out);
            fclose(out);
        }
        k = flow_known_load(path, ids, 28, err, sizeof err, flows, 28);
        CHECK(k == 2);
        CHECK(k == 2 && strcmp(ids[0], "F01") == 0);
        CHECK(k == 2 && strcmp(ids[1], "F08") == 0);
        out = fopen(path, "w");
        if (out) {
            fputs("F01 reason\nnot a flow\n", out);
            fclose(out);
        }
        CHECK(flow_known_load(path, ids, 28, err, sizeof err, flows, 28) < 0);
        out = fopen(path, "w");
        if (out) {
            fputs("F99  missing\n", out);
            fclose(out);
        }
        CHECK(flow_known_load(path, ids, 28, err, sizeof err, flows, 28) < 0);
        out = fopen(path, "w");
        if (out) {
            fputs("F01  one\nF01  two\n", out);
            fclose(out);
        }
        CHECK(flow_known_load(path, ids, 28, err, sizeof err, flows, 28) < 0);
        out = fopen(path, "w");
        if (out) {
            fputs("F01\n", out);
            fclose(out);
        }
        CHECK(flow_known_load(path, ids, 28, err, sizeof err, flows, 28) < 0);
        k = flow_known_load("tests/flows/known-failing.txt", ids, 28, err, sizeof err, flows, 28);
        CHECK(k >= 0);
        unlink(path);
        rmdir(dir);
    }
#undef CHECK
}
