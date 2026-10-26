#include "wpa_ctrl.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* TEMP-DISABLED lines and monitor events. Bounded and deterministic. */

static uint32_t xorshift(uint32_t *s) {
    uint32_t x = *s;
    if (x == 0) x = 0x6d2b79f5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static int parse_buf(const uint8_t *data, size_t size) {
    char buf[512];
    pf_wpa_temp_disabled_t td;
    size_t n = size;
    if (n >= sizeof buf) n = sizeof buf - 1;
    if (data && n) memcpy(buf, data, n);
    buf[n] = 0;
    pf_wpa_parse_temp_disabled(buf, &td);
    pf_wpa_parse_temp_disabled(NULL, &td);
    pf_wpa_parse_temp_disabled(buf, NULL);
    return 0;
}

static int check_parse(const char *ev, int fails_present, int fails, int ambiguous) {
    pf_wpa_temp_disabled_t td;
    pf_wpa_parse_temp_disabled(ev, &td);
    if (td.ambiguous != ambiguous) return -1;
    if (!ambiguous && td.fails_present != fails_present) return -1;
    if (!ambiguous && fails_present && td.fails != fails) return -1;
    return 0;
}

static int known_lines(void) {
    const char *embed =
        "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit auth_failures=2 x\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY";
    const char *glued =
        "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
        "auth_failures=2x duration=10 reason=WRONG_KEY";
    const char *bare =
        "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" auth_failures=2";
    const char *quote =
        "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
        "auth_failures=1 reason=\"WRONG_KEY\"";
    const char *hexeq =
        "CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit\\x2dtest-ssid\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY";
    pf_wpa_temp_disabled_t td;
    if (check_parse(embed, 1, 1, 0) != 0) return 1;
    pf_wpa_parse_temp_disabled(embed, &td);
    if (!td.ssid_ok || td.had_escape ||
        td.ssid_len != (int)strlen("unit auth_failures=2 x") ||
        memcmp(td.ssid, "unit auth_failures=2 x", (size_t)td.ssid_len) != 0)
        return 2;
    if (td.reason_len != 9 || memcmp(td.reason, "WRONG_KEY", 9) != 0) return 3;
    if (check_parse(glued, 0, 0, 0) != 0) return 4;
    if (check_parse(bare, 1, 2, 0) != 0) return 5;
    if (check_parse(quote, 0, 0, 1) != 0) return 6;
    if (check_parse("CTRL-EVENT-SSID-TEMP-DISABLED", 0, 0, 1) != 0) return 7;
    pf_wpa_parse_temp_disabled(hexeq, &td);
    if (td.ambiguous || !td.ssid_ok || !td.had_escape) return 8;
    if (td.ssid_len != 14 || memcmp(td.ssid, "unit-test-ssid", 14) != 0) return 9;
    return 0;
}

#ifdef PF_TEST
static int take_is(pf_wpa_t *w, be_status_t want) {
    be_status_t st = BE_OK;
    if (pf_wpa_connect_take(w, &st) != 1 || st != want) return -1;
    return 0;
}

static int scripted(pf_wpa_t *w) {
    const char *embed = "unit auth_failures=2 x";
    const char *utf = "unit-caf\xc3\xa9";
    const char *plain = "unit-test-ssid";
    int64_t t = 5000000;
    pf_wpa_set_paths(w, "/no-such-pf1007-wpa-fuzz/ctrl",
                     "/no-such-pf1007-wpa-fuzz/run",
                     "/no-such-pf1007-wpa-fuzz/resolv");

    /* Before any wrong-password result, a phrase elsewhere must not fail the join. */
    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=1 ssid=\"4-Way Handshake failed\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (!pf_wpa_connect_busy(w) || pf_wpa_connect_take(w, NULL) != 0) return 20;
    pf_wpa_test_on_event(w, "<3>note 4-Way Handshake failed inside\n", t);
    if (!pf_wpa_connect_busy(w) || pf_wpa_next_ms(w, t) != UINT32_MAX) return 21;

    pf_wpa_test_arm_connect(w, embed, (int)strlen(embed));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit auth_failures=2 x\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 22;

    pf_wpa_test_arm_connect(w, embed, (int)strlen(embed));
    pf_wpa_test_on_event(w, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n", t);
    if (!pf_wpa_connect_busy(w)) return 23;
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit auth_failures=2 x\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 24;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n", t);
    if (pf_wpa_next_ms(w, t) != 2000) return 25;
    pf_wpa_test_on_event(w, "<3>WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n", t + 1500);
    if (!pf_wpa_connect_busy(w) || pf_wpa_next_ms(w, t + 1500) != 500) return 26;
    pf_wpa_pump(w, t + 1999);
    if (!pf_wpa_connect_busy(w)) return 27;
    pf_wpa_pump(w, t + 2000);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 28;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test-ssid\" "
        "auth_failures=2x duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 29;

    pf_wpa_test_arm_connect(w, utf, (int)strlen(utf));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-caf__\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 30;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit\\x2dtest-ssid\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 31;

    pf_wpa_test_arm_connect(w, utf, (int)strlen(utf));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-caf\\xc3\\xa9\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 32;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"other\\x2dnet\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (!pf_wpa_connect_busy(w) || pf_wpa_connect_take(w, NULL) != 0) return 33;

    pf_wpa_test_arm_connect(w, utf, (int)strlen(utf));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-caf\\xc3\\xa8\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (!pf_wpa_connect_busy(w) || pf_wpa_connect_take(w, NULL) != 0) return 34;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test\\x4\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 35;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"unit-test\\xZZ\" "
        "auth_failures=1 duration=10 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 36;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED ssid=\"unit-test-ssid\" reason=WRONG_KEY\n", t);
    if (take_is(w, BE_WRONG_PASSWORD) != 0) return 37;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"WRONG_KEY\" note=\"AUTH\" "
        "reason=CONN_FAILED\n", t);
    if (take_is(w, BE_ERR) != 0) return 38;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 ssid=\"WRONG_KEY AUTH\" note=\"x\"\n", t);
    if (take_is(w, BE_ERR) != 0) return 39;

    pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
    pf_wpa_test_on_event(w,
        "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=0 reason=WRONG_KEY\n", t);
    if (take_is(w, BE_ERR) != 0) return 40;
    return 0;
}

static void random_events(pf_wpa_t *w, uint32_t seed) {
    int i;
    char msg[240];
    const char *plain = "unit-test-ssid";
    for (i = 0; i < 64; i++) {
        int n = (int)(xorshift(&seed) % (sizeof msg - 1));
        int j;
        pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
        for (j = 0; j < n; j++) msg[j] = (char)(xorshift(&seed) & 0xff);
        msg[n] = 0;
        pf_wpa_test_on_event(w, msg, 1000 + i);
        if ((i & 3) == 0) {
            snprintf(msg, sizeof msg,
                     "<3>CTRL-EVENT-SSID-TEMP-DISABLED id=%u ssid=\"unit-test-ssid\" "
                     "auth_failures=%u reason=WRONG_KEY\n",
                     xorshift(&seed) % 5, xorshift(&seed) % 4);
            pf_wpa_test_arm_connect(w, plain, (int)strlen(plain));
            pf_wpa_test_on_event(w, msg, 2000 + i);
        }
    }
    pf_wpa_pump(w, 9000);
}
#endif

int pf_fuzz_wpa(const uint8_t *data, size_t size) {
    uint32_t seed = 0x12345678u;
    size_t i;
    int rc;
    pf_wpa_t *w;
    if (!data && size) return 0;
    rc = known_lines();
    if (rc != 0) {
        fprintf(stderr, "wpa fuzz parse %d\n", rc);
        return 1;
    }
    for (i = 0; i < size && i < 64; i++) seed = seed * 16777619u ^ (data ? data[i] : 0);
    parse_buf(data, size);
    for (i = 0; i < 48; i++) {
        char line[192];
        int n = (int)(xorshift(&seed) % (sizeof line));
        int j;
        for (j = 0; j < n; j++) line[j] = (char)(xorshift(&seed) & 0xff);
        line[n] = 0;
        parse_buf((const uint8_t *)line, (size_t)n);
    }
#ifdef PF_TEST
    w = pf_wpa_new();
    if (!w) return 0;
    rc = scripted(w);
    if (rc != 0) {
        fprintf(stderr, "wpa fuzz script %d\n", rc);
        pf_wpa_free(w);
        return 1;
    }
    random_events(w, seed);
    pf_wpa_free(w);
#else
    (void)w;
#endif
    return 0;
}

#if defined(PF_FUZZ_STANDALONE)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    return pf_fuzz_wpa(data, size);
}

#if !defined(PF_LIBFUZZER)
int main(int argc, char **argv) {
    int i;
    if (argc < 2) return 2;
    for (i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        uint8_t *buf;
        long sz;
        size_t n;
        if (!f) return 1;
        if (fseek(f, 0, SEEK_END) != 0) {
            fclose(f);
            return 1;
        }
        sz = ftell(f);
        if (sz < 0) {
            fclose(f);
            return 1;
        }
        if (sz > 65536) sz = 65536;
        if (fseek(f, 0, SEEK_SET) != 0) {
            fclose(f);
            return 1;
        }
        buf = (uint8_t *)malloc((size_t)sz + 1);
        if (!buf) {
            fclose(f);
            return 1;
        }
        n = fread(buf, 1, (size_t)sz, f);
        fclose(f);
        buf[n] = 0;
        pf_fuzz_wpa(buf, n);
        free(buf);
    }
    return 0;
}
#endif
#endif
