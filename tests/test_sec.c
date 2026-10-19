#define _GNU_SOURCE
#include "decoder.h"
#include "src/net/ca.h"
#include "src/net/clock.h"
#include "src/net/dns.h"
#include "src/net/http.h"
#include "src/net/timepol.h"
#include "src/sources/synology.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <jpeglib.h>

int pf_fuzz_dns(const uint8_t *data, size_t size);
int pf_fuzz_json(const uint8_t *data, size_t size);
int pf_fuzz_url(const uint8_t *data, size_t size);

static int *g_n;
static int *g_fail;
static time_t g_now;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static time_t sec_now(void) { return g_now; }
static int sec_deny(time_t t) {
    (void)t;
    return -1;
}

static int read_all(const char *path, unsigned char **out, size_t *n_out, int nul) {
    FILE *f;
    long sz;
    unsigned char *buf;
    size_t n;
    *out = NULL;
    if (n_out) *n_out = 0;
    f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    sz = ftell(f);
    if (sz < 0 || sz > 1024L * 1024L) {
        fclose(f);
        return -1;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    buf = (unsigned char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return -1;
    }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) {
        free(buf);
        return -1;
    }
    buf[n] = 0;
    *out = buf;
    if (n_out) *n_out = nul ? n + 1 : n;
    return 0;
}

static int file_has(const char *path, const char *bytes) {
    unsigned char *buf = NULL;
    size_t n = 0;
    int ok;
    if (read_all(path, &buf, &n, 0) != 0) return 0;
    ok = n == strlen(bytes) && memcmp(buf, bytes, n) == 0;
    free(buf);
    return ok;
}

static int source_has(const char *path, const char *needle) {
    unsigned char *buf = NULL;
    size_t n = 0;
    int ok;
    if (read_all(path, &buf, &n, 1) != 0) return 0;
    ok = strstr((char *)buf, needle) != NULL;
    free(buf);
    return ok;
}

static void test_chains(void) {
    static const struct {
        const char *file;
        const char *host;
    } ok_rows[] = {
        {"tests/fixtures/chains/global-quickconnect-chain.pem", "global.quickconnect.to"},
        {"tests/fixtures/chains/relay-us3-chain.pem", "pf1007probe.us3.quickconnect.to"},
        {"tests/fixtures/chains/qc-amazon-chain.pem", "pf1007probe.quickconnect.to"},
    };
    unsigned char *trust = NULL;
    size_t trust_n = 0;
    int i, rc;
    const char *bundle = "third_party/certs/ca-certificates-20260601.crt";
    g_now = 1792368000; /* 2026-10-19T00:00:00Z */
    pf_clock_test_hooks(sec_now, sec_deny);
    pf_ca_test_hook(bundle, NULL, 0);
    rc = pf_ca_read(&trust, &trust_n);
    CHECK(rc == 0);
    CHECK(trust != NULL && trust_n > 16);
    CHECK(pf_ca_expected_count() == 121);
    if (rc == 0) {
        for (i = 0; i < 3; i++) {
            unsigned char *chain = NULL;
            size_t chain_n = 0;
            uint32_t flags = ~0u;
            CHECK(read_all(ok_rows[i].file, &chain, &chain_n, 1) == 0);
            rc = pf_ca_verify_pem(chain, chain_n, trust, trust_n, ok_rows[i].host, &flags);
            if (rc != 0)
                fprintf(stderr, "chain %s flags %u\n", ok_rows[i].host, flags);
            CHECK(rc == 0 && flags == 0);
            free(chain);
        }
        {
            unsigned char *chain = NULL;
            size_t chain_n = 0;
            uint32_t flags = 0;
            CHECK(read_all(ok_rows[0].file, &chain, &chain_n, 1) == 0);
            CHECK(pf_ca_verify_pem(chain, chain_n, trust, trust_n, "wrong.example", &flags) != 0);
            if (chain && chain_n > 32) {
                chain[chain_n / 2] = 0;
                CHECK(pf_ca_verify_pem(chain, chain_n / 2 + 1, trust, trust_n,
                                       ok_rows[0].host, &flags) != 0);
            }
            free(chain);
        }
        {
            unsigned char *chain = NULL;
            size_t chain_n = 0;
            uint32_t flags = 0;
            CHECK(read_all(ok_rows[1].file, &chain, &chain_n, 1) == 0);
            g_now = 1796083200; /* 2026-12-01T00:00:00Z, after the relay leaf */
            CHECK(pf_ca_verify_pem(chain, chain_n, trust, trust_n, ok_rows[1].host, &flags) != 0);
            g_now = 1792368000;
            CHECK(pf_ca_verify_pem(chain, chain_n, trust, trust_n, ok_rows[1].host, &flags) == 0);
            free(chain);
        }
    }
    free(trust);
}

static void test_ca_pin(void) {
    const char *bundle = "third_party/certs/ca-certificates-20260601.crt";
    unsigned char *buf = NULL, *out = NULL;
    size_t n = 0, out_n = 0;
    char dir[] = "/tmp/pf1007-ca-XXXXXX";
    char path[256], decoy[256];
    FILE *f;
    CHECK(read_all(bundle, &buf, &n, 0) == 0);
    CHECK(buf && n > 32);
    if (!buf) return;
    buf[n - 1] ^= 0x01;
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof path, "%s/bundle.pem", dir);
    snprintf(decoy, sizeof decoy, "%s/decoy.pem", dir);
    f = fopen(path, "wb");
    CHECK(f != NULL);
    if (f) {
        CHECK(fwrite(buf, 1, n, f) == n);
        fclose(f);
    }
    f = fopen(decoy, "wb");
    if (f) {
        fputs("not a bundle\n", f);
        fclose(f);
    }
    pf_ca_test_hook(path, NULL, 0);
    out = (unsigned char *)1;
    CHECK(pf_ca_read(&out, &out_n) == -2);
    CHECK(out == NULL);
    CHECK(strcmp(pf_ca_last_path(), path) == 0);
    pf_ca_test_hook(bundle, NULL, 120);
    CHECK(pf_ca_read(&out, &out_n) == -3);
    CHECK(out == NULL);
    pf_ca_test_hook(NULL, NULL, 0);
    CHECK(strcmp(pf_ca_active_path(), PF_CA_PATH) == 0);
    pf_ca_read(&out, &out_n);
    CHECK(strcmp(pf_ca_last_path(), PF_CA_PATH) == 0);
    CHECK(strcmp(pf_ca_last_path(), decoy) != 0);
    CHECK(strcmp(pf_ca_active_path(), decoy) != 0);
    free(out);
    free(buf);
}

static void test_ids(void) {
    char json[2048];
    char long_id[80];
    char key128[160];
    char key129[180];
    char stem[80];
    int kept = 0, dropped = 0;
    int n;
    memset(long_id, 'a', 64);
    long_id[64] = 0;
    memset(key128, 'k', 128);
    key128[128] = 0;
    memset(key129, 'k', 129);
    key129[129] = 0;
    CHECK(pf_synology_id_token("ok", 63) == 0);
    CHECK(pf_synology_id_token("a/b", 63) != 0);
    CHECK(pf_synology_id_token("..", 63) != 0);
    CHECK(pf_synology_id_token("a\tb", 63) != 0);
    CHECK(pf_synology_id_token(long_id, 63) != 0);
    CHECK(pf_synology_id_token("   ", 63) != 0);
    CHECK(pf_synology_id_token("", 63) != 0);
    CHECK(pf_synology_stem_from_id("ok", stem, sizeof stem) == 0);
    CHECK(strcmp(stem, "sy-ok") == 0);
    CHECK(pf_synology_stem_from_id("../x", stem, sizeof stem) != 0);
    CHECK(pf_synology_stem_from_id("a/b", stem, sizeof stem) != 0);
    n = snprintf(json, sizeof json,
                 "{\"list\":["
                 "{\"id\":\"a/b\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"..\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"a\\tb\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"a\\u0000b\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"%s\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"caf\\u00e9\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"   \",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"\",\"cache_key\":\"ck\",\"type\":\"photo\"},"
                 "{\"id\":\"ok\",\"cache_key\":\"ck\",\"type\":\"photo\"}"
                 "]}",
                 long_id);
    CHECK(n > 0 && (size_t)n < sizeof json);
    CHECK(pf_synology_count_list(json, (size_t)n, &kept, &dropped) == 0);
    CHECK(kept == 1);
    CHECK(dropped == 8);
    n = snprintf(json, sizeof json,
                 "{\"list\":["
                 "{\"id\":\"ok\",\"cache_key\":\"a/b\",\"type\":\"photo\"},"
                 "{\"id\":\"ok\",\"cache_key\":\"%s\",\"type\":\"photo\"},"
                 "{\"id\":\"ok\",\"cache_key\":\"%s\",\"type\":\"photo\"}"
                 "]}",
                 key128, key129);
    CHECK(n > 0 && (size_t)n < sizeof json);
    CHECK(pf_synology_count_list(json, (size_t)n, &kept, &dropped) == 0);
    CHECK(kept == 1);
    CHECK(dropped == 2);
}

static void test_index_files(void) {
    char parent[] = "/tmp/pf1007-ids-XXXXXX";
    char photo[320], sentinel[320], index_path[340], keep[340], linkpath[340];
    char long_id[80];
    FILE *f;
    int drops;
    memset(long_id, 'b', 64);
    long_id[64] = 0;
    CHECK(mkdtemp(parent) != NULL);
    snprintf(photo, sizeof photo, "%s/photos", parent);
    snprintf(sentinel, sizeof sentinel, "%s/sentinel", parent);
    snprintf(keep, sizeof keep, "%s/keep.txt", photo);
    snprintf(linkpath, sizeof linkpath, "%s/sy-good.land.jpg", photo);
    snprintf(index_path, sizeof index_path, "%s/synology.index", photo);
    CHECK(mkdir(photo, 0700) == 0);
    f = fopen(sentinel, "wb");
    CHECK(f != NULL);
    if (f) {
        fputs("keep-me", f);
        fclose(f);
    }
    f = fopen(keep, "wb");
    if (f) {
        fputs("inside", f);
        fclose(f);
    }
    CHECK(symlink(sentinel, linkpath) == 0);
    f = fopen(index_path, "wb");
    CHECK(f != NULL);
    if (f) {
        fprintf(f, "good\tck\t../../sentinel\t0\n");
        fprintf(f, "a/b\tck\tx\t0\n");
        fprintf(f, "..\tck\tx\t0\n");
        fprintf(f, "a b\tck\tx\t0\n");
        fprintf(f, "%s\tck\tx\t0\n", long_id);
        fprintf(f, "caf\xc3\xa9\tck\tx\t0\n");
        fprintf(f, "   \tck\tx\t0\n");
        fprintf(f, "\tck\tx\t0\n");
        fclose(f);
    }
    drops = pf_synology_forget_index(photo);
    CHECK(drops == 7);
    CHECK(file_has(sentinel, "keep-me"));
    CHECK(access(linkpath, F_OK) != 0);
    CHECK(file_has(keep, "inside"));
    CHECK(pf_synology_unlink_stem(photo, "..") != 0);
    CHECK(pf_synology_unlink_stem(photo, "a/b") != 0);
    CHECK(pf_synology_unlink_stem(photo, "../sentinel") != 0);
    CHECK(file_has(sentinel, "keep-me"));
    CHECK(file_has(keep, "inside"));
}

static void test_http_limits(void) {
    size_t n = 99;
    char path[128];
    char qc[64], sh[65];
    CHECK(pf_http_parse_content_length("0", &n) == 0 && n == 0);
    CHECK(pf_http_parse_content_length("12", &n) == 0 && n == 12);
    CHECK(pf_http_parse_content_length("12 ", &n) != 0);
    CHECK(pf_http_parse_content_length("12abc", &n) != 0);
    CHECK(pf_http_parse_content_length("", &n) != 0);
    CHECK(pf_http_parse_content_length("+12", &n) != 0);
    CHECK(pf_http_parse_content_length(" 12", &n) != 0);
    CHECK(pf_http_redirect_path("/photo", "share1.quickconnect.to", 443, path, sizeof path) == 0);
    CHECK(strcmp(path, "/photo") == 0);
    CHECK(pf_http_redirect_path("/a b", "share1.quickconnect.to", 443, path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("/a\r\nX", "share1.quickconnect.to", 443, path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("//share1.quickconnect.to/a", "share1.quickconnect.to", 443, path,
                                sizeof path) != 0);
    CHECK(pf_http_redirect_path("http://share1.quickconnect.to/a", "share1.quickconnect.to", 443, path,
                                sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://other.example/a", "share1.quickconnect.to", 443, path,
                                sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to/a", "share1.quickconnect.to", 443, path,
                                sizeof path) == 1);
    CHECK(strcmp(path, "/a") == 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:444/a", "share1.quickconnect.to", 443,
                                path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to/a", "share1.quickconnect.to", 8443, path,
                                sizeof path) != 0);
    CHECK(pf_synology_parse_share_url(
              "https://share1.quickconnect.to/mo/sharing/AbCdEf?x=1#f", qc, sizeof qc, sh, sizeof sh) ==
          PF_SHARE_URL_OK);
    CHECK(strcmp(qc, "share1") == 0 && strcmp(sh, "AbCdEf") == 0);
    CHECK(pf_synology_parse_share_url("https://share1.quickconnect.to/mo/sharing/AbCdEf\n", qc, sizeof qc,
                                      sh, sizeof sh) == PF_SHARE_URL_BAD);
    CHECK(pf_synology_parse_share_url(" https://share1.quickconnect.to/mo/sharing/AbCdEf", qc, sizeof qc,
                                      sh, sizeof sh) == PF_SHARE_URL_BAD);
}

static void test_time_rules(void) {
    char dir[] = "/tmp/pf1007-floor-XXXXXX";
    char path[320];
    time_t build = (time_t)PF_SOURCE_DATE_EPOCH;
    time_t got = 0, med = 0;
    time_t samples[3];
    time_t upper = build + (time_t)PF_TIME_HORIZON;
    time_t era_unix = 0;
    struct timespec before, after;
    const uint32_t ntp_era0_end = 0xFFFFFFFFu;
    const uint32_t ntp_year_2036 = 14021504u; /* era 1 -> unix 2100000000 */
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof path, "%s/clock.floor", dir);
    pf_time_test_floor_path(path);
    CHECK(pf_time_floor_read(&got) == 0);
    CHECK(got == build);
    CHECK(pf_time_floor_write(build + 1000) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 1000);
    CHECK(pf_time_floor_write(build + 10) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 1000);
    CHECK(pf_time_floor_write(build + 5000) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 5000);
    CHECK(pf_time_policy(build + 8000, build + 1000, build + 5000, build) == PF_TIME_BELOW_FLOOR);
    CHECK(pf_time_policy(build + 8000, build + 8000 - 300, build, build) == PF_TIME_OK);
    CHECK(pf_time_policy(build + 8000, build + 8000 - 301, build, build) == PF_TIME_BACKWARD);
    CHECK(pf_time_policy(build + 100, upper, build, build) == PF_TIME_OK);
    CHECK(pf_time_policy(build + 100, upper + 1, build, build) == PF_TIME_ABOVE);
    samples[0] = 1000;
    samples[1] = 1001;
    samples[2] = 1002;
    CHECK(pf_time_cluster(samples, 3, &med) == 3 && med == 1001);
    samples[2] = 5000;
    CHECK(pf_time_cluster(samples, 3, &med) == 2);
    samples[1] = 2000;
    CHECK(pf_time_cluster(samples, 3, &med) == -1);
    CHECK(pf_time_cluster(samples, 1, &med) == -1);
    CHECK(pf_ntp_unix(ntp_era0_end, build, &era_unix) == 0);
    CHECK(era_unix == (time_t)2085978495LL);
    CHECK(pf_ntp_unix(0, build, &era_unix) == 0);
    CHECK(era_unix == (time_t)2085978496LL);
    CHECK(pf_ntp_unix(ntp_year_2036, build, &era_unix) == 0);
    CHECK(era_unix == (time_t)2100000000LL);
    /* 2036 is inside a 20-year window from a 2026 build, and past it later. */
    CHECK(pf_time_policy(build, era_unix, build, build) ==
          (era_unix > upper ? PF_TIME_ABOVE : PF_TIME_OK));
    CHECK(pf_ntp_unix(ntp_era0_end, (time_t)2085978496LL, &era_unix) == 0);
    CHECK(era_unix == (time_t)6380945791LL);
    /* unix 1600000000 is below a 2026 floor. The next era is past the horizon. */
    CHECK(pf_ntp_unix(1600000000u + 2208988800u, build, &era_unix) == 0);
    CHECK(era_unix == (time_t)1600000000LL + (time_t)4294967296LL);
    CHECK(pf_time_policy(build, era_unix, build, build) == PF_TIME_ABOVE);
    pf_time_test_helper_path("out/bin/pf1007-timeset");
    pf_time_test_floor_path("/tmp/pf1007-timeset-floor-absent");
    CHECK(clock_gettime(CLOCK_REALTIME, &before) == 0);
    CHECK(pf_time_exec(1000) != 0);
    {
        pid_t pid = fork();
        int status = -1;
        if (pid == 0) {
            execl("out/bin/pf1007-timeset", "pf1007-timeset", "1000",
                  "/tmp/pf1007-timeset-floor-absent", (char *)NULL);
            _exit(127);
        }
        CHECK(pid > 0 && waitpid(pid, &status, 0) > 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 1);
        pid = fork();
        if (pid == 0) {
            execl("out/bin/pf1007-timeset", "pf1007-timeset", (char *)NULL);
            _exit(127);
        }
        CHECK(pid > 0 && waitpid(pid, &status, 0) > 0);
        CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 2);
    }
    CHECK(clock_gettime(CLOCK_REALTIME, &after) == 0);
    CHECK(after.tv_sec >= before.tv_sec && after.tv_sec - before.tv_sec < 30);
    pf_time_test_helper_path(NULL);
}

static int put_name(uint8_t *d, size_t cap, size_t *o, const char *name) {
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        size_t lab = dot ? (size_t)(dot - p) : strlen(p);
        if (*o + 1 + lab + 1 > cap) return -1;
        d[(*o)++] = (uint8_t)lab;
        memcpy(d + *o, p, lab);
        *o += lab;
        if (!dot) break;
        p = dot + 1;
        if (!*p) break;
    }
    if (*o >= cap) return -1;
    d[(*o)++] = 0;
    return 0;
}

static size_t dns_resp(uint8_t *d, size_t cap, uint16_t id, uint16_t flags, const char *qname,
                       int qtype, int ancount, const unsigned char *addr, int rdlen) {
    size_t o = 12;
    if (cap < 64) return 0;
    memset(d, 0, 12);
    d[0] = (uint8_t)(id >> 8);
    d[1] = (uint8_t)id;
    d[2] = (uint8_t)(flags >> 8);
    d[3] = (uint8_t)flags;
    d[5] = 1;
    d[6] = (uint8_t)(ancount >> 8);
    d[7] = (uint8_t)ancount;
    if (put_name(d, cap, &o, qname) != 0) return 0;
    if (o + 4 > cap) return 0;
    d[o++] = (uint8_t)(qtype >> 8);
    d[o++] = (uint8_t)qtype;
    d[o++] = 0;
    d[o++] = 1;
    if (ancount) {
        if (o + 12 + (size_t)rdlen > cap) return 0;
        d[o++] = 0xc0;
        d[o++] = 12;
        d[o++] = (uint8_t)(qtype >> 8);
        d[o++] = (uint8_t)qtype;
        d[o++] = 0;
        d[o++] = 1;
        d[o++] = 0;
        d[o++] = 0;
        d[o++] = 0;
        d[o++] = 60;
        d[o++] = (uint8_t)(rdlen >> 8);
        d[o++] = (uint8_t)rdlen;
        if (addr && rdlen) {
            memcpy(d + o, addr, (size_t)rdlen);
            o += (size_t)rdlen;
        }
    }
    return o;
}

static void expect_v4(const char *name, const unsigned char addr[4], int keep) {
    uint8_t pkt[128];
    pf_dns_addr out[2];
    char cname[64];
    int n = 0;
    size_t len = dns_resp(pkt, sizeof pkt, 0x1234, 0x8000, name, 1, 1, addr, 4);
    cname[0] = 0;
    CHECK(len > 12);
    CHECK(pf_dns_parse_response(pkt, len, 0x1234, name, 1, cname, sizeof cname, out, 2, &n) == 0);
    if (keep) {
        CHECK(n == 1 && out[0].family == AF_INET && memcmp(out[0].addr, addr, 4) == 0);
    } else {
        CHECK(n == 0);
    }
}

static void test_dns(void) {
    uint8_t pkt[160];
    pf_dns_addr out[4];
    char cname[64];
    int n;
    size_t len;
    unsigned char a_doc[4] = {192, 0, 2, 1};
    unsigned char a_cgnat[4] = {100, 64, 0, 1};
    unsigned char a_loop[4] = {127, 0, 0, 1};
    unsigned char a_10[4] = {10, 1, 2, 3};
    unsigned char a_172[4] = {172, 16, 0, 1};
    unsigned char a_172_out[4] = {172, 15, 0, 1};
    unsigned char a_192[4] = {192, 168, 1, 1};
    unsigned char a_ll[4] = {169, 254, 1, 1};
    unsigned char a_unspec[4] = {0, 0, 0, 0};
    unsigned char a_mc[4] = {224, 0, 0, 1};
    unsigned char a_hi[4] = {223, 255, 255, 255};
    unsigned char v6_doc[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    unsigned char v6_unspec[16] = {0};
    unsigned char v6_loop[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    unsigned char v6_ll[16] = {0xfe, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    unsigned char v6_mc[16] = {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    unsigned char v6_ula[16] = {0xfd, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    unsigned char v6_mapped[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 127, 0, 0, 1};
    expect_v4("example.com", a_doc, 1);
    expect_v4("example.com", a_cgnat, 1);
    expect_v4("example.com", a_172_out, 1);
    expect_v4("example.com", a_hi, 1);
    expect_v4("example.com", a_loop, 0);
    expect_v4("example.com", a_10, 0);
    expect_v4("example.com", a_172, 0);
    expect_v4("example.com", a_192, 0);
    expect_v4("example.com", a_ll, 0);
    expect_v4("example.com", a_unspec, 0);
    expect_v4("example.com", a_mc, 0);
    expect_v4("box.test", a_loop, 1);
    expect_v4("printer.local", a_10, 1);
    {
        uint8_t pkt6[160];
        const unsigned char *rows[] = {v6_doc, v6_unspec, v6_loop, v6_ll, v6_mc, v6_ula, v6_mapped};
        int keep[] = {1, 0, 0, 0, 0, 0, 0};
        int i;
        for (i = 0; i < 7; i++) {
            n = 0;
            cname[0] = 0;
            len = dns_resp(pkt6, sizeof pkt6, 7, 0x8000, "example.com", 28, 1, rows[i], 16);
            CHECK(len > 12);
            CHECK(pf_dns_parse_response(pkt6, len, 7, "example.com", 28, cname, sizeof cname, out, 2,
                                        &n) == 0);
            CHECK(n == keep[i]);
        }
    }
    n = 3;
    snprintf(cname, sizeof cname, "%s", "kept.example");
    len = dns_resp(pkt, sizeof pkt, 1, 0x8002, "example.com", 1, 1, a_doc, 4);
    CHECK(pf_dns_parse_response(pkt, len, 1, "example.com", 1, cname, sizeof cname, out, 4, &n) == -1);
    CHECK(n == 3);
    CHECK(strcmp(cname, "kept.example") == 0);
    n = 0;
    len = dns_resp(pkt, sizeof pkt, 1, 0x8200, "example.com", 1, 1, a_doc, 4);
    CHECK(pf_dns_parse_response(pkt, len, 1, "example.com", 1, cname, sizeof cname, out, 4, &n) == 1);
    CHECK(n == 0);
    n = 2;
    len = dns_resp(pkt, sizeof pkt, 9, 0x8000, "example.com", 1, 1, a_doc, 4);
    CHECK(pf_dns_parse_response(pkt, len, 8, "example.com", 1, cname, sizeof cname, out, 4, &n) == -1);
    CHECK(n == 2);
}

struct jpeg_err {
    struct jpeg_error_mgr pub;
    jmp_buf jb;
};

static void jpeg_exit(j_common_ptr cinfo) {
    struct jpeg_err *e = (struct jpeg_err *)cinfo->err;
    longjmp(e->jb, 1);
}

static int encode_gray(uint8_t **out, unsigned long *out_n, int nscans) {
    struct jpeg_compress_struct cinfo;
    struct jpeg_err err;
    jpeg_scan_info scans[40];
    uint8_t pix = 128;
    JSAMPROW row = &pix;
    int i;
    *out = NULL;
    *out_n = 0;
    memset(&cinfo, 0, sizeof cinfo);
    cinfo.err = jpeg_std_error(&err.pub);
    err.pub.error_exit = jpeg_exit;
    jpeg_create_compress(&cinfo);
    if (setjmp(err.jb)) {
        jpeg_destroy_compress(&cinfo);
        free(*out);
        *out = NULL;
        return -1;
    }
    jpeg_mem_dest(&cinfo, out, out_n);
    cinfo.image_width = 1;
    cinfo.image_height = 1;
    cinfo.input_components = 1;
    cinfo.in_color_space = JCS_GRAYSCALE;
    jpeg_set_defaults(&cinfo);
    jpeg_set_colorspace(&cinfo, JCS_GRAYSCALE);
    jpeg_set_quality(&cinfo, 50, TRUE);
    if (nscans > 1) {
        for (i = 0; i < nscans; i++) {
            memset(&scans[i], 0, sizeof scans[i]);
            scans[i].comps_in_scan = 1;
            scans[i].component_index[0] = 0;
            scans[i].Ss = i == 0 ? 0 : i;
            scans[i].Se = scans[i].Ss;
            scans[i].Ah = 0;
            scans[i].Al = 0;
        }
        cinfo.scan_info = scans;
        cinfo.num_scans = nscans;
    }
    jpeg_start_compress(&cinfo, TRUE);
    jpeg_write_scanlines(&cinfo, &row, 1);
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    return (*out && *out_n > 4) ? 0 : -1;
}

static int patch_sof(uint8_t *buf, size_t n, unsigned h, unsigned w) {
    size_t i;
    for (i = 0; i + 9 < n; i++) {
        if (buf[i] == 0xff && buf[i + 1] == 0xc0) {
            buf[i + 5] = (uint8_t)(h >> 8);
            buf[i + 6] = (uint8_t)h;
            buf[i + 7] = (uint8_t)(w >> 8);
            buf[i + 8] = (uint8_t)w;
            return 0;
        }
    }
    return -1;
}

static int write_bytes(const char *path, const uint8_t *buf, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (fwrite(buf, 1, n, f) != n) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

static void test_jpeg(void) {
    char dir[] = "/tmp/pf1007-jpeg-XXXXXX";
    char path[320];
    uint8_t *buf = NULL;
    unsigned long n = 0;
    uint8_t *rgb = NULL;
    int w = 0, h = 0;
    CHECK(mkdtemp(dir) != NULL);
    CHECK(encode_gray(&buf, &n, 0) == 0);
    snprintf(path, sizeof path, "%s/tiny.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    CHECK(pf_jpeg_size(path, &w, &h) == 0 && w == 1 && h == 1);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) == 0 && w == 1 && h == 1);
    free(rgb);
    rgb = NULL;
    CHECK(patch_sof(buf, n, 65535, 65535) == 0);
    snprintf(path, sizeof path, "%s/huge.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    CHECK(pf_jpeg_size(path, &w, &h) != 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) != 0);
    free(buf);
    CHECK(encode_gray(&buf, &n, 0) == 0);
    CHECK(patch_sof(buf, n, 0, 1) == 0);
    snprintf(path, sizeof path, "%s/zero.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    CHECK(pf_jpeg_size(path, &w, &h) != 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) != 0);
    free(buf);
    CHECK(encode_gray(&buf, &n, 0) == 0);
    CHECK(patch_sof(buf, n, 8000, 8000) == 0);
    snprintf(path, sizeof path, "%s/limit.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    w = h = 0;
    CHECK(pf_jpeg_size(path, &w, &h) == 0 && w == 8000 && h == 8000);
    free(buf);
    buf = NULL;
    CHECK(encode_gray(&buf, &n, 32) == 0);
    snprintf(path, sizeof path, "%s/scans32.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) == 0);
    free(rgb);
    rgb = NULL;
    free(buf);
    CHECK(encode_gray(&buf, &n, 33) == 0);
    snprintf(path, sizeof path, "%s/scans33.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    CHECK(pf_jpeg_size(path, &w, &h) == 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) != 0);
    free(buf);
    snprintf(path, sizeof path, "%s/trunc.jpg", dir);
    {
        uint8_t soi[2] = {0xff, 0xd8};
        CHECK(write_bytes(path, soi, 2) == 0);
    }
    CHECK(pf_jpeg_size(path, &w, &h) != 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) != 0);
}

static void test_owner_and_wipe(void) {
    struct stat st;
    memset(&st, 0, sizeof st);
    st.st_mode = S_IFREG | 0600;
    st.st_uid = 4;
    CHECK(pf_config_file_ok(&st, 4) == 1);
    st.st_mode = S_IFREG | 0640;
    CHECK(pf_config_file_ok(&st, 4) == 0);
    st.st_mode = S_IFREG | 0600;
    st.st_uid = 5;
    CHECK(pf_config_file_ok(&st, 4) == 0);
    st.st_mode = S_IFDIR | 0600;
    st.st_uid = 4;
    CHECK(pf_config_file_ok(&st, 4) == 0);
    CHECK(source_has("src/net/http.c", "mbedtls_platform_zeroize"));
    CHECK(source_has("src/sources/synology.c", "mbedtls_platform_zeroize"));
}

static int replay_dir(const char *dir, int (*fn)(const uint8_t *, size_t), int nul) {
    DIR *d = opendir(dir);
    struct dirent *de;
    int seen = 0;
    if (!d) return -1;
    while ((de = readdir(d)) != NULL) {
        char path[512];
        unsigned char *buf = NULL;
        size_t n = 0;
        int rc;
        if (de->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        if (read_all(path, &buf, &n, nul) != 0) {
            closedir(d);
            return -1;
        }
        if (n > 65536) n = 65536;
        rc = fn(buf, n);
        free(buf);
        if (rc != 0) {
            closedir(d);
            return -1;
        }
        seen++;
    }
    closedir(d);
    return seen;
}

static void test_corpus(void) {
    int n;
    n = replay_dir("tests/corpus/dns", pf_fuzz_dns, 0);
    CHECK(n >= 1);
    n = replay_dir("tests/corpus/json", pf_fuzz_json, 1);
    CHECK(n >= 1);
    n = replay_dir("tests/corpus/url", pf_fuzz_url, 1);
    CHECK(n >= 1);
}

static void test_storage_constants(void) {
    CHECK(PF_STORAGE_RESERVE_BYTES == 200u * 1024u * 1024u);
    CHECK(PF_STORAGE_QUOTA_BYTES == 1024u * 1024u * 1024u);
    CHECK(PF_STORAGE_ITEM_BUDGET == 8u * 1024u * 1024u);
    CHECK(strcmp(pf_synology_state_name(PF_SY_STORAGE_FULL), "storage_full") == 0);
}

void test_sec(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");
    pf_clock_test_hooks(sec_now, sec_deny);
    g_now = 1792368000;
    test_chains();
    test_ca_pin();
    test_ids();
    test_index_files();
    test_http_limits();
    test_time_rules();
    test_dns();
    test_jpeg();
    test_owner_and_wipe();
    test_corpus();
    test_storage_constants();
    pf_ca_test_hook(NULL, NULL, 0);
    pf_time_test_floor_path(NULL);
    pf_time_test_helper_path(NULL);
    pf_clock_test_hooks(NULL, NULL);
}
