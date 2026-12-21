#define _GNU_SOURCE
#include "decoder.h"
#include "src/net/ca.h"
#include "src/net/clock.h"
#include "src/net/dns.h"
#include "src/net/http.h"
#include "src/net/timepol.h"
#include "src/net/timesync.h"
#include "src/net/tls.h"
#include "src/sources/synology.h"
#include "tests/mock_net.h"
#include "tmp_sweep.h"

#include "mbedtls/sha256.h"
#include "mbedtls/x509_crt.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <jpeglib.h>

int pf_fuzz_dns(const uint8_t *data, size_t size);
int pf_fuzz_json(const uint8_t *data, size_t size);
int pf_fuzz_url(const uint8_t *data, size_t size);
int pf_fuzz_wpa(const uint8_t *data, size_t size);

static int *g_n;
static int *g_fail;
static int g_skip;
static time_t g_now;

int test_skip_count(void) { return g_skip; }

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
/* In-process clock only. Does not call clock_settime. */
static int sec_step(time_t t) {
    g_now = t;
    return 0;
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
        {"tests/fixtures/chains/relay-tw1-chain.pem", "pf1007probe.tw1.quickconnect.to"},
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
        for (i = 0; i < (int)(sizeof ok_rows / sizeof ok_rows[0]); i++) {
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
        {
            unsigned char *chain = NULL;
            size_t chain_n = 0;
            uint32_t flags = 0;
            CHECK(read_all("tests/fixtures/chains/relay-tw1-chain.pem", &chain, &chain_n, 1) == 0);
            CHECK(pf_ca_verify_pem(chain, chain_n, trust, trust_n, "not-the-host.example", &flags) != 0);
            free(chain);
        }
        CHECK(strstr((char *)trust, "PF1007 Test Root") == NULL);
    }
    free(trust);
    {
        unsigned char *root = NULL, *sha1 = NULL, *sha256 = NULL;
        size_t root_n = 0, sha1_n = 0, sha256_n = 0;
        uint32_t flags = 0;
        g_now = 1792368000;
        CHECK(read_all("tests/fixtures/chains/test-root-sha256.pem", &root, &root_n, 1) == 0);
        CHECK(read_all("tests/fixtures/chains/test-leaf-sha1sig.pem", &sha1, &sha1_n, 1) == 0);
        CHECK(read_all("tests/fixtures/chains/test-leaf-sha256sig.pem", &sha256, &sha256_n, 1) == 0);
        flags = 0;
        CHECK(pf_ca_verify_pem(sha1, sha1_n, root, root_n, "sha1.test.local", &flags) != 0);
        flags = ~0u;
        CHECK(pf_ca_verify_pem(sha256, sha256_n, root, root_n, "sha1.test.local", &flags) == 0);
        CHECK(flags == 0);
        free(root);
        free(sha1);
        free(sha256);
    }
}

static void test_ca_pin(void) {
    const char *bundle = "third_party/certs/ca-certificates-20260601.crt";
    unsigned char *buf = NULL, *out = NULL;
    size_t n = 0, out_n = 0;
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-ca-XXXXXX") != 0) dir[0] = 0;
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
    {
        const char *bare = "{\"list\":";
        const char *empty_list = "{\"list\":[]}";
        char *raw;
        size_t bn = strlen(bare);
        raw = (char *)malloc(bn);
        CHECK(raw != NULL);
        if (raw) {
            memcpy(raw, bare, bn);
            kept = 7;
            dropped = 7;
            CHECK(pf_synology_count_list(raw, bn, &kept, &dropped) != 0);
            free(raw);
        }
        bn = strlen(empty_list);
        raw = (char *)malloc(bn);
        CHECK(raw != NULL);
        if (raw) {
            memcpy(raw, empty_list, bn);
            kept = -1;
            dropped = -1;
            CHECK(pf_synology_count_list(raw, bn, &kept, &dropped) == 0);
            CHECK(kept == 0);
            free(raw);
        }
    }
}

static void test_index_files(void) {
    char parent[384];
    if (pf_tmp_template(parent, sizeof parent, "pf1007-ids-XXXXXX") != 0) parent[0] = 0;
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

static int write_text(const char *path, const char *data) {
    FILE *f = fopen(path, "wb");
    size_t n;
    if (!f) return -1;
    n = strlen(data);
    if (fwrite(data, 1, n, f) != n) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;
}

static int file_has_line(const char *path, const char *want) {
    FILE *f;
    char line[512];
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

static void test_sy_index_and_backfill(void) {
    char parent[384];
    char photo[400], stage[420], path[450], idx[450], mark[450];
    if (pf_tmp_template(parent, sizeof parent, "pf1007-syidx-XXXXXX") != 0) parent[0] = 0;
    CHECK(mkdtemp(parent) != NULL);
    snprintf(photo, sizeof photo, "%s/photos", parent);
    snprintf(stage, sizeof stage, "%s/stgsy", photo);
    snprintf(idx, sizeof idx, "%s/sources/index", photo);
    snprintf(mark, sizeof mark, "%s/sources/sy-backfill", photo);
    CHECK(mkdir(photo, 0700) == 0);
    CHECK(pf_synology_test_index_stem(photo, "qc1", "sy-abc", 1) == 0);
    CHECK(file_has_line(idx, "qc1\tsy-abc.land.jpg\n"));
    CHECK(file_has_line(idx, "qc1\tsy-abc.port.jpg\n"));
    CHECK(file_has_line(idx, "qc1\tsy-abc.json\n"));
    CHECK(pf_synology_test_index_stem(photo, "qc1", "sy-only", 0) == 0);
    CHECK(file_has_line(idx, "qc1\tsy-only.json\n"));

    snprintf(path, sizeof path, "%s/synology.index", photo);
    CHECK(write_text(path, "old\tck\tsy-old\t0\n") == 0);
    snprintf(path, sizeof path, "%s/sy-old.land.jpg", photo);
    CHECK(write_text(path, "old") == 0);
    snprintf(path, sizeof path, "%s/sy-hand.land.jpg", photo);
    CHECK(write_text(path, "hand") == 0);
    snprintf(path, sizeof path, "%s/other.jpg", photo);
    CHECK(write_text(path, "other") == 0);
    CHECK(pf_synology_test_backfill(photo, "qc1") == 0);
    CHECK(!file_has_line(idx, "qc1\tsy-old.land.jpg\n"));
    CHECK(file_has_line(idx, "kept\tsy-old.land.jpg\n"));
    CHECK(file_has_line(idx, "kept\tsy-hand.land.jpg\n"));
    CHECK(!file_has_line(idx, "qc1\tsy-hand.land.jpg\n"));
    CHECK(!file_has_line(idx, "qc1\tother.jpg\n"));
    CHECK(!file_has_line(idx, "kept\tother.jpg\n"));
    CHECK(access(mark, F_OK) == 0);
    snprintf(path, sizeof path, "%s/sy-new.land.jpg", photo);
    CHECK(write_text(path, "new") == 0);
    CHECK(pf_synology_test_backfill(photo, "qc1") == 0);
    CHECK(!file_has_line(idx, "qc1\tsy-new.land.jpg\n"));
    CHECK(!file_has_line(idx, "kept\tsy-new.land.jpg\n"));
    CHECK(access(mark, F_OK) == 0);

    CHECK(mkdir(stage, 0700) == 0);
    snprintf(path, sizeof path, "%s/sy-pub.land.jpg", stage);
    CHECK(write_text(path, "land") == 0);
    snprintf(path, sizeof path, "%s/sy-pub.port.jpg", stage);
    CHECK(write_text(path, "port") == 0);
    snprintf(path, sizeof path, "%s/sy-pub.json", stage);
    CHECK(write_text(path, "{}") == 0);
    pf_synology_test_index_fail(1);
    CHECK(pf_synology_test_commit_stage(photo, "qc1", "stgsy", "sy-pub", 1) == 1);
    snprintf(path, sizeof path, "%s/sy-pub.land.jpg", photo);
    CHECK(access(path, F_OK) != 0);
    snprintf(path, sizeof path, "%s/sy-pub.land.jpg", stage);
    CHECK(access(path, F_OK) == 0);
    pf_synology_test_index_fail(0);
    CHECK(pf_synology_test_commit_stage(photo, "qc1", "stgsy", "sy-pub", 1) == 0);
    snprintf(path, sizeof path, "%s/sy-pub.land.jpg", photo);
    CHECK(access(path, F_OK) == 0);
    snprintf(path, sizeof path, "%s/sy-pub.land.jpg", stage);
    CHECK(access(path, F_OK) != 0);
    CHECK(file_has_line(idx, "qc1\tsy-pub.land.jpg\n"));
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
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:443/a", "share1.quickconnect.to", 443,
                                path, sizeof path) == 1);
    CHECK(strcmp(path, "/a") == 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:443/a", "share1.quickconnect.to", 8443,
                                path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:443@x/a", "share1.quickconnect.to", 443,
                                path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:443x/a", "share1.quickconnect.to", 443,
                                path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:/a", "share1.quickconnect.to", 443, path,
                                sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:0/a", "share1.quickconnect.to", 443, path,
                                sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://share1.quickconnect.to:65536/a", "share1.quickconnect.to", 443,
                                path, sizeof path) != 0);
    CHECK(pf_http_redirect_path("https://user:pw@share1.quickconnect.to/a", "share1.quickconnect.to", 443,
                                path, sizeof path) != 0);
    CHECK(pf_synology_parse_share_url(
              "https://share1.quickconnect.to/mo/sharing/AbCdEf?x=1#f", qc, sizeof qc, sh, sizeof sh) ==
          PF_SHARE_URL_OK);
    CHECK(strcmp(qc, "share1") == 0 && strcmp(sh, "AbCdEf") == 0);
    CHECK(pf_synology_parse_share_url("https://share1.quickconnect.to/mo/sharing/AbCdEf\n", qc, sizeof qc,
                                      sh, sizeof sh) == PF_SHARE_URL_BAD);
    CHECK(pf_synology_parse_share_url(" https://share1.quickconnect.to/mo/sharing/AbCdEf", qc, sizeof qc,
                                      sh, sizeof sh) == PF_SHARE_URL_BAD);
}

static int timeset_status(char **argv) {
    pid_t pid = fork();
    int status = -1;
    if (pid < 0) return -1;
    if (pid == 0) {
        execv(argv[0], argv);
        _exit(127);
    }
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (!WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
}

static int read_floor_file(const char *path, time_t *out) {
    FILE *f = fopen(path, "r");
    long long v = 0;
    if (!f) return -1;
    if (fscanf(f, "%lld", &v) != 1) {
        fclose(f);
        return -1;
    }
    fclose(f);
    if (out) *out = (time_t)v;
    return 0;
}

/* /tmp is 1777. The floor walk refuses a group- or other-writable parent,
   so a floor directory has to sit under $HOME (mode 0750, owned by this uid
   on the machines this suite runs on). */
static int rm_tree_cb(const char *path, const struct stat *st, int type, struct FTW *ft) {
    (void)st;
    (void)ft;
    if (type == FTW_DP || type == FTW_D || type == FTW_DNR) rmdir(path);
    else unlink(path);
    return 0;
}

static void rm_tree(const char *path) {
    const char *home = getenv("HOME");
    size_t hlen;
    if (!path || path[0] != '/' || !home || home[0] != '/') return;
    hlen = strlen(home);
    if (strncmp(path, home, hlen) != 0 || path[hlen] != '/') return;
    if (!strstr(path, "/pf1007-floor-")) return;
    nftw(path, rm_tree_cb, 8, FTW_DEPTH | FTW_PHYS);
}

static int safe_floor_dir(char *dir, size_t n) {
    const char *home;
    struct stat st;
    int wr;
    if (!dir || n < 32) return -1;
    dir[0] = 0;
    home = getenv("HOME");
    if (!home || home[0] != '/') return -1;
    if (lstat(home, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    if ((st.st_mode & (S_IWGRP | S_IWOTH)) != 0) return -1;
    if (st.st_uid != 0 && st.st_uid != geteuid()) return -1;
    wr = snprintf(dir, n, "%s/pf1007-floor-XXXXXX", home);
    if (wr < 0 || (size_t)wr >= n) {
        dir[0] = 0;
        return -1;
    }
    if (!mkdtemp(dir)) {
        dir[0] = 0;
        return -1;
    }
    return 0;
}

static int write_raw(const char *path, const char *text) {
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
    size_t n, off = 0;
    if (fd < 0 || !text) return -1;
    n = strlen(text);
    while (off < n) {
        ssize_t w = write(fd, text + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return -1;
        }
        off += (size_t)w;
    }
    if (close(fd) != 0) return -1;
    return 0;
}

static void test_time_rules(void) {
    char dir[512];
    char path[640];
    time_t build = (time_t)PF_SOURCE_DATE_EPOCH;
    time_t got = 0, med = 0;
    time_t samples[3];
    time_t upper = build + (time_t)PF_TIME_HORIZON;
    time_t era_unix = 0;
    struct timespec before, after;
    const uint32_t ntp_era0_end = 0xFFFFFFFFu;
    const uint32_t ntp_year_2036 = 14021504u; /* era 1 -> unix 2100000000 */
    dir[0] = 0;
    CHECK(safe_floor_dir(dir, sizeof dir) == 0);
    snprintf(path, sizeof path, "%s/clock.floor", dir);
    pf_time_test_floor_path(path);
    CHECK(pf_time_floor_read(&got) == 0);
    CHECK(got == build);
    CHECK(pf_time_floor_write(build + 1000) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 1000);
    CHECK(pf_time_floor_write(build + 10) == 1);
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
    {
        char dir2[512];
        char path2[640], path3[640], missing[360], num[32], bad[32], low[32];
        char *step_argv[6];
        char *floor_argv[6];
        time_t real_now = 0, verified = 0, stored = 0, pend = 0;
        time_t candidate;
        struct timespec rt;
        dir2[0] = 0;
        CHECK(safe_floor_dir(dir2, sizeof dir2) == 0);
        snprintf(path2, sizeof path2, "%s/clock.floor", dir2);
        snprintf(path3, sizeof path3, "%s/other.floor", dir2);
        snprintf(missing, sizeof missing, "/tmp/pf1007-missing-floor-%d/clock.floor", (int)getpid());
        snprintf(num, sizeof num, "%lld", (long long)upper);
        pf_time_test_floor_path(path2);
        pf_time_test_verify(1);
        pf_time_restart();
        step_argv[0] = "out/bin/pf1007-timeset";
        step_argv[1] = "dry-step";
        step_argv[2] = num;
        step_argv[3] = path2;
        step_argv[4] = NULL;
        CHECK(timeset_status(step_argv) == PF_TIMESET_STEPPED);
        CHECK(access(path2, F_OK) != 0);
        pf_time_pending_store(upper);
        CHECK(pf_time_pending_get(&pend) == 0 && pend == upper);
        pf_time_on_tls(0, upper);
        CHECK(access(path2, F_OK) != 0);
        CHECK(pf_time_floor_read(&got) == 0 && got == build);
        CHECK(pf_time_policy(build + 1000, build + 1000, build, build) == PF_TIME_OK);
        CHECK(pf_time_pending_get(&pend) == 0);
        pf_time_restart();
        CHECK(pf_time_pending_get(&pend) != 0);
        step_argv[1] = "deny-step";
        step_argv[2] = "1000";
        CHECK(timeset_status(step_argv) == PF_TIMESET_REFUSED);
        CHECK(clock_gettime(CLOCK_REALTIME, &rt) == 0);
        real_now = rt.tv_sec;
        CHECK(real_now >= build && real_now <= upper);
        candidate = real_now;
        if (candidate < build) candidate = build;
        if (candidate > upper) candidate = upper;
        snprintf(bad, sizeof bad, "%lld", (long long)candidate);
        step_argv[2] = bad;
        CHECK(timeset_status(step_argv) == PF_TIMESET_CLOCK_DENIED);
        CHECK(access(path2, F_OK) != 0);
        floor_argv[0] = "out/bin/pf1007-timeset";
        floor_argv[1] = "floor";
        floor_argv[2] = NULL;
        CHECK(timeset_status(floor_argv) == PF_TIMESET_USAGE);
        floor_argv[2] = "abc";
        floor_argv[3] = NULL;
        CHECK(timeset_status(floor_argv) == PF_TIMESET_USAGE);
        floor_argv[2] = num;
        floor_argv[3] = path2;
        floor_argv[4] = NULL;
        CHECK(timeset_status(floor_argv) == PF_TIMESET_REFUSED);
        CHECK(access(path2, F_OK) != 0);
        if (real_now >= build && real_now <= upper) {
            time_t saved_now = g_now;
            verified = real_now;
            /* The in-process clock must be at least the notBefore the helper stores. */
            g_now = verified;
            snprintf(bad, sizeof bad, "%lld", (long long)verified);
            floor_argv[2] = bad;
            CHECK(timeset_status(floor_argv) == PF_TIMESET_FLOOR_WRITTEN);
            CHECK(read_floor_file(path2, &stored) == 0);
            CHECK(stored <= verified);
            CHECK(stored >= build);
            CHECK(timeset_status(floor_argv) == PF_TIMESET_FLOOR_WRITTEN);
            CHECK(read_floor_file(path2, &got) == 0 && got == stored);
            if (verified > build) {
                snprintf(low, sizeof low, "%lld", (long long)(verified - 1));
                floor_argv[2] = low;
                CHECK(timeset_status(floor_argv) == PF_TIMESET_FLOOR_UNCHANGED);
                CHECK(read_floor_file(path2, &got) == 0 && got == stored);
                floor_argv[2] = bad;
            }
            unlink(path3);
            pf_time_test_floor_path(path3);
            pf_time_pending_store(verified);
            pf_time_on_tls(1, verified);
            CHECK(read_floor_file(path3, &got) == 0);
            CHECK(got <= verified);
            CHECK(pf_time_pending_get(&pend) != 0);
            unlink(path3);
            pf_time_test_verify(0);
            pf_time_on_tls(1, verified);
            CHECK(access(path3, F_OK) != 0);
            pf_time_test_verify(1);
            floor_argv[3] = missing;
            CHECK(timeset_status(floor_argv) == PF_TIMESET_FLOOR_FAILED);
            CHECK(read_floor_file(path2, &got) == 0 && got != upper && got <= real_now);
            g_now = saved_now;
        }
        rm_tree(dir2);
        pf_time_test_floor_path(path);
    }
    rm_tree(dir);
    CHECK(clock_gettime(CLOCK_REALTIME, &after) == 0);
    CHECK(after.tv_sec >= before.tv_sec && after.tv_sec - before.tv_sec < 30);
    pf_time_test_helper_path(NULL);
    pf_time_test_verify(1);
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

static void expect_v4_asked(const char *asked, const char *name, const unsigned char addr[4], int keep) {
    uint8_t pkt[128];
    pf_dns_addr out[2];
    char cname[64];
    int n = 0;
    size_t len = dns_resp(pkt, sizeof pkt, 0x1234, 0x8000, name, 1, 1, addr, 4);
    cname[0] = 0;
    CHECK(len > 12);
    CHECK(pf_dns_parse_response(pkt, len, 0x1234, name, asked, 1, cname, sizeof cname, out, 2, &n) == 0);
    if (keep) {
        CHECK(n == 1 && out[0].family == AF_INET && memcmp(out[0].addr, addr, 4) == 0);
    } else {
        CHECK(n == 0);
    }
}

static void expect_v4(const char *name, const unsigned char addr[4], int keep) {
    expect_v4_asked(NULL, name, addr, keep);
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
            CHECK(pf_dns_parse_response(pkt6, len, 7, "example.com", NULL, 28, cname, sizeof cname, out, 2,
                                        &n) == 0);
            CHECK(n == keep[i]);
        }
    }
    n = 3;
    snprintf(cname, sizeof cname, "%s", "kept.example");
    len = dns_resp(pkt, sizeof pkt, 1, 0x8002, "example.com", 1, 1, a_doc, 4);
    CHECK(pf_dns_parse_response(pkt, len, 1, "example.com", NULL, 1, cname, sizeof cname, out, 4, &n) == -1);
    CHECK(n == 3);
    CHECK(strcmp(cname, "kept.example") == 0);
    n = 0;
    len = dns_resp(pkt, sizeof pkt, 1, 0x8200, "example.com", 1, 1, a_doc, 4);
    CHECK(pf_dns_parse_response(pkt, len, 1, "example.com", NULL, 1, cname, sizeof cname, out, 4, &n) == 1);
    CHECK(n == 0);
    n = 2;
    len = dns_resp(pkt, sizeof pkt, 9, 0x8000, "example.com", 1, 1, a_doc, 4);
    CHECK(pf_dns_parse_response(pkt, len, 8, "example.com", NULL, 1, cname, sizeof cname, out, 4, &n) == -1);
    CHECK(n == 2);
    {
        unsigned char a_priv[4] = {10, 9, 8, 7};
        expect_v4_asked("alias.example.com", "hidden.local", a_priv, 0);
        expect_v4_asked("hidden.local", "hidden.local", a_priv, 1);
        expect_v4_asked(NULL, "hidden.local", a_priv, 1);
        expect_v4_asked("jump.local", "outside.example.com", a_priv, 0);
        expect_v4_asked(NULL, "outside.example.com", a_priv, 0);
        expect_v4_asked("name.example", "name.example", a_priv, 1);
        expect_v4_asked("example.com", "name.example", a_priv, 0);
    }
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

static int patch_sof_marker(uint8_t *buf, size_t n, unsigned marker, unsigned h, unsigned w) {
    size_t i;
    for (i = 0; i + 9 < n; i++) {
        if (buf[i] == 0xff && buf[i + 1] == (uint8_t)marker) {
            buf[i + 5] = (uint8_t)(h >> 8);
            buf[i + 6] = (uint8_t)h;
            buf[i + 7] = (uint8_t)(w >> 8);
            buf[i + 8] = (uint8_t)w;
            return 0;
        }
    }
    return -1;
}

static int patch_sof(uint8_t *buf, size_t n, unsigned h, unsigned w) {
    return patch_sof_marker(buf, n, 0xc0, h, w);
}

static long vmrss_kb(void) {
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    long kb = -1;
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "VmRSS: %ld", &kb) == 1) break;
    }
    fclose(f);
    return kb;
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
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-jpeg-XXXXXX") != 0) dir[0] = 0;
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
    buf = NULL;
    snprintf(path, sizeof path, "%s/trunc.jpg", dir);
    {
        uint8_t soi[2] = {0xff, 0xd8};
        CHECK(write_bytes(path, soi, 2) == 0);
    }
    CHECK(pf_jpeg_size(path, &w, &h) != 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) != 0);
    CHECK(encode_gray(&buf, &n, 2) == 0);
    snprintf(path, sizeof path, "%s/prog2.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) == 0 && w == 1 && h == 1);
    free(rgb);
    rgb = NULL;
    CHECK(patch_sof_marker(buf, n, 0xc2, 8000, 8000) == 0);
    snprintf(path, sizeof path, "%s/prog8k.jpg", dir);
    CHECK(write_bytes(path, buf, n) == 0);
    w = h = 0;
    CHECK(pf_jpeg_size(path, &w, &h) == 0 && w == 8000 && h == 8000);
    {
        long before = vmrss_kb();
        long after;
        CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) != 0);
        CHECK(rgb == NULL);
        after = vmrss_kb();
        CHECK(before > 0 && after > 0);
        CHECK(after < before + 64L * 1024L);
    }
    free(buf);
    buf = NULL;
    {
        const int bw = 3072, bh = 2048;
        size_t pixels = (size_t)bw * (size_t)bh;
        uint8_t *src = (uint8_t *)malloc(pixels * 3);
        DIR *dd;
        struct dirent *de;
        CHECK(src != NULL);
        if (src) {
            memset(src, 128, pixels * 3);
            snprintf(path, sizeof path, "%s/wide-base.jpg", dir);
            CHECK(pf_jpeg_encode_rgb(path, src, bw, bh, 100) == 0);
            CHECK(pf_jpeg_size(path, &w, &h) == 0 && w == bw && h == bh);
            CHECK(pf_jpeg_decode_rgb(path, 8, &rgb, &w, &h) == 0 && w == bw && h == bh);
            CHECK(rgb != NULL && memcmp(rgb, src, pixels * 3) == 0);
            free(rgb);
            rgb = NULL;
            free(src);
        }
        dd = opendir("assets/defaults");
        CHECK(dd != NULL);
        if (dd) {
            int saw = 0;
            while ((de = readdir(dd)) != NULL) {
                size_t ln;
                char jpg[512];
                int sw = 0, sh = 0, dw = 0, dh = 0;
                if (de->d_name[0] == '.') continue;
                ln = strlen(de->d_name);
                if (ln < 5 || strcmp(de->d_name + ln - 4, ".jpg") != 0) continue;
                snprintf(jpg, sizeof jpg, "assets/defaults/%s", de->d_name);
                CHECK(pf_jpeg_size(jpg, &sw, &sh) == 0 && sw > 0 && sh > 0);
                CHECK(pf_jpeg_decode_rgb(jpg, 8, &rgb, &dw, &dh) == 0);
                CHECK(dw == sw && dh == sh);
                free(rgb);
                rgb = NULL;
                saw++;
            }
            closedir(dd);
            CHECK(saw >= 4);
        }
    }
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
    CHECK(source_has("photo/decoder_jpeg.c", "64L * 1024L * 1024L"));
    CHECK(!source_has("photo/decoder_jpeg.c", "512L * 1024L * 1024L"));
    CHECK(source_has("platform/fbdev_main.c", "pf1007: ui is uid 0; fetcher not started"));
    CHECK(source_has("platform/fbdev_main.c", "pf_synology_fetcher_allowed"));
    CHECK(pf_synology_fetcher_allowed(0) == 0);
    CHECK(pf_synology_fetcher_allowed(1000) == 1);
    CHECK(source_has("platform/fbdev_main.c", "pf1007: ui is uid 0; clock sync not started"));
    CHECK(source_has("platform/fbdev_main.c", "pf_timesync_allowed"));
    CHECK(source_has("platform/fbdev_main.c", "pf_timesync_service_stop"));
    CHECK(source_has("src/net/timesync.c", "pf_timesync_allowed"));
    CHECK(pf_timesync_allowed(0) == 0);
    CHECK(pf_timesync_allowed(1000) == 1);
}

static void test_ca_hash_doc(void) {
    unsigned char *lockb = NULL, *docb = NULL;
    size_t ln = 0, dn = 0;
    const char *file_line = "third_party/certs/ca-certificates-20260601.crt";
    char *lock;
    char *hit;
    char hex[65];
    int i;
    CHECK(read_all("third_party/LOCK", &lockb, &ln, 1) == 0);
    CHECK(read_all("docs/NETWORK.md", &docb, &dn, 1) == 0);
    if (!lockb || !docb) {
        free(lockb);
        free(docb);
        return;
    }
    lock = (char *)lockb;
    hit = strstr(lock, file_line);
    CHECK(hit != NULL);
    if (hit) {
        hit = strchr(hit, '\n');
        CHECK(hit != NULL);
    }
    if (hit) {
        hit++;
        CHECK(strncmp(hit, "sha256 ", 7) == 0);
        hit += 7;
        for (i = 0; i < 64; i++) {
            char c = hit[i];
            int ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            if (!ok) break;
            hex[i] = c;
        }
        hex[i] = 0;
        CHECK(i == 64);
        CHECK(strstr((char *)docb, hex) != NULL);
    }
    free(lockb);
    free(docb);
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
    n = replay_dir("tests/corpus/wpa", pf_fuzz_wpa, 1);
    CHECK(n >= 1);
}

static void test_storage_constants(void) {
    CHECK(PF_STORAGE_RESERVE_BYTES == 200u * 1024u * 1024u);
    CHECK(PF_STORAGE_QUOTA_BYTES == 1024u * 1024u * 1024u);
    CHECK(PF_STORAGE_ITEM_BUDGET == 8u * 1024u * 1024u);
    CHECK(strcmp(pf_synology_state_name(PF_SY_STORAGE_FULL), "storage_full") == 0);
}

static int has_hex64(const char *s) {
    int run = 0;
    if (!s) return 0;
    for (; *s; s++) {
        char c = *s;
        int hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (hex) {
            run++;
        } else {
            if (run == 64) return 1;
            run = 0;
        }
    }
    return run == 64;
}

static int arm_test_ca(const char *path) {
    unsigned char *buf = NULL;
    size_t n = 0;
    unsigned char dig[32];
    if (read_all(path, &buf, &n, 0) != 0) return -1;
    if (mbedtls_sha256(buf, n, dig, 0) != 0) {
        free(buf);
        return -1;
    }
    free(buf);
    pf_ca_test_hook(path, dig, 1);
    return 0;
}

static int floor_probe(pf_mock *m, const char *resolv) {
    pf_https *h = NULL;
    pf_https_cfg hc;
    pf_dns_cfg d;
    pf_http_req req;
    pf_http_resp resp;
    char body[32];
    int rc;
    memset(&d, 0, sizeof d);
    d.resolv_path = resolv;
    d.timeout_ms = 1000;
    d.retries = 1;
    memset(&hc, 0, sizeof hc);
    hc.host = "qc.test.local";
    hc.port = pf_mock_https_port(m);
    hc.dns = &d;
    hc.connect_ms = 2000;
    hc.read_ms = 2000;
    hc.total_ms = 8000;
    hc.note_verified_time = 1;
    if (pf_https_open(&h, &hc) != PF_HTTP_OK) return -1;
    memset(&req, 0, sizeof req);
    memset(&resp, 0, sizeof resp);
    req.method = "GET";
    req.path = "/floor-probe";
    req.out_mem = body;
    req.out_cap = sizeof body;
    rc = pf_https_request(h, &req, &resp);
    pf_https_close(h);
    return rc;
}

/* CISO PoC: an unauthenticated +180 day step must not become the floor.
   The floor is the chain's latest notBefore. */
static void test_floor_chain(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-nb-XXXXXX") != 0) dir[0] = 0;
    char dirf[384];
    if (pf_tmp_template(dirf, sizeof dirf, "pf1007-nbf-XXXXXX") != 0) dirf[0] = 0;
    char floordir[512];
    char path[640], resolv[320], resolv2[320];
    pf_mock_opt opt;
    pf_mock *m = NULL;
    pf_mock *mf = NULL;
    struct timespec rt;
    time_t t0 = 0, build, upper, jumped, stored = 0, pend = 0;
    const time_t day = 86400;
    char num[32];
    char *step_argv[5];
    int rc;
    build = (time_t)PF_SOURCE_DATE_EPOCH;
    upper = build + (time_t)PF_TIME_HORIZON;
    CHECK(clock_gettime(CLOCK_REALTIME, &rt) == 0);
    t0 = rt.tv_sec;
    CHECK(t0 > build && t0 <= upper);
    jumped = t0 + 180 * day;
    CHECK(jumped > t0 && jumped < (time_t)2051222400LL && jumped <= upper);
    floordir[0] = 0;
    CHECK(safe_floor_dir(floordir, sizeof floordir) == 0);
    snprintf(path, sizeof path, "%s/clock.floor", floordir);
    pf_clock_test_hooks(sec_now, sec_step);
    g_now = t0;
    pf_time_test_helper_path("out/bin/pf1007-timeset");
    pf_time_test_floor_path(path);
    pf_time_test_verify(1);
    pf_time_restart();
    CHECK(pf_clock_set(jumped) == 0 && g_now == jumped);
    pf_time_pending_store(jumped);
    CHECK(pf_time_pending_get(&pend) == 0 && pend == jumped);
    CHECK(access(path, F_OK) != 0);
    CHECK(mkdtemp(dir) != NULL);
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "AbCdEf";
    opt.password = "x";
    opt.sid = "sid";
    opt.fail_list_offset = -1;
    opt.leaf_not_before = build;
    opt.mid_not_before = t0;
    CHECK(pf_mock_start(&m, dir, &opt) == 0);
    if (m) {
        FILE *rf;
        CHECK(arm_test_ca(pf_mock_ca_path(m)) == 0);
        snprintf(resolv, sizeof resolv, "%s/resolv", dir);
        rf = fopen(resolv, "w");
        CHECK(rf != NULL);
        if (rf) {
            fprintf(rf, "nameserver 127.0.0.1:%d\n", pf_mock_dns_port(m));
            fclose(rf);
        }
        pf_mock_use_cert(m, 2);
        rc = floor_probe(m, resolv);
        CHECK(rc == PF_HTTP_TLS);
        CHECK(access(path, F_OK) != 0);
        CHECK(pf_time_pending_get(&pend) == 0 && pend == jumped);
        pf_time_on_tls(1, jumped + 10 * day);
        CHECK(access(path, F_OK) != 0);
        CHECK(pf_time_pending_get(&pend) == 0 && pend == jumped);
        pf_mock_use_cert(m, 0);
        rc = floor_probe(m, resolv);
        CHECK(rc == PF_HTTP_OK);
        CHECK(read_floor_file(path, &stored) == 0);
        CHECK(stored == t0);
        CHECK(stored != jumped && stored <= t0);
        CHECK(pf_time_pending_get(&pend) != 0);
        pf_time_pending_store(jumped);
        pf_time_on_tls(1, build);
        CHECK(read_floor_file(path, &stored) == 0 && stored == t0);
        CHECK(pf_time_pending_get(&pend) != 0);
        pf_mock_stop(m);
    }
    g_now = t0;
    pf_time_pending_store(jumped);
    pf_time_on_tls(1, t0 + 10 * day);
    CHECK(read_floor_file(path, &stored) == 0 && stored == t0);
    CHECK(pf_time_pending_get(&pend) == 0 && pend == jumped);
    CHECK(mkdtemp(dirf) != NULL);
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "AbCdEf";
    opt.password = "x";
    opt.sid = "sid";
    opt.fail_list_offset = -1;
    opt.leaf_not_before = t0 + 10 * day;
    CHECK(pf_mock_start(&mf, dirf, &opt) == 0);
    if (mf) {
        FILE *rf;
        CHECK(arm_test_ca(pf_mock_ca_path(mf)) == 0);
        snprintf(resolv2, sizeof resolv2, "%s/resolv", dirf);
        rf = fopen(resolv2, "w");
        CHECK(rf != NULL);
        if (rf) {
            fprintf(rf, "nameserver 127.0.0.1:%d\n", pf_mock_dns_port(mf));
            fclose(rf);
        }
        rc = floor_probe(mf, resolv2);
        CHECK(rc == PF_HTTP_TLS);
        CHECK(read_floor_file(path, &stored) == 0 && stored == t0);
        CHECK(pf_time_pending_get(&pend) == 0 && pend == jumped);
        pf_mock_stop(mf);
    }
    snprintf(num, sizeof num, "%lld", (long long)t0);
    step_argv[0] = "out/bin/pf1007-timeset";
    step_argv[1] = "dry-step";
    step_argv[2] = num;
    step_argv[3] = path;
    step_argv[4] = NULL;
    CHECK(timeset_status(step_argv) == PF_TIMESET_STEPPED);
    CHECK(pf_time_policy(t0, t0, stored, build) == PF_TIME_OK);
    CHECK(!source_has("src/net/http.c", "pf_time_on_tls(1, pf_clock_now())"));
    CHECK(source_has("src/net/http.c", "pf_tls_chain_not_before"));
    pf_ca_test_hook(NULL, NULL, 0);
    pf_time_restart();
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");
    pf_time_test_helper_path(NULL);
    pf_time_test_verify(1);
    pf_clock_test_hooks(sec_now, sec_deny);
    g_now = 1792368000;
    rm_tree(floordir);
}

static int pem_der_sha256(const char *path, unsigned char out[32]) {
    unsigned char *buf = NULL;
    size_t n = 0;
    mbedtls_x509_crt crt;
    int rc;
    if (read_all(path, &buf, &n, 1) != 0) return -1;
    mbedtls_x509_crt_init(&crt);
    rc = mbedtls_x509_crt_parse(&crt, buf, n);
    free(buf);
    if (rc != 0 || !crt.raw.p || crt.raw.len == 0) {
        mbedtls_x509_crt_free(&crt);
        return -1;
    }
    rc = mbedtls_sha256(crt.raw.p, crt.raw.len, out, 0);
    mbedtls_x509_crt_free(&crt);
    return rc == 0 ? 0 : -1;
}

static int dig_is(unsigned char digs[][32], int n, const unsigned char want[32]) {
    int i;
    for (i = 0; i < n; i++) {
        if (memcmp(digs[i], want, 32) == 0) return 1;
    }
    return 0;
}

static int tcp_loopback(int port) {
    int fd;
    struct sockaddr_in in;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_port = htons((unsigned short)port);
    in.sin_addr.s_addr = htonl(0x7f000001);
    if (connect(fd, (struct sockaddr *)&in, sizeof in) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* The recorded set is the verified chain without the trust anchor.
   An unrelated certificate the server also sends is not in that set. */
static void test_recorded_excludes_anchor(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-rec-XXXXXX") != 0) dir[0] = 0;
    char leaf_path[320], mid_path[320], ca_path[320], extra_path[320];
    unsigned char leaf[32], mid[32], anchor[32], extra[32];
    unsigned char digs[8][32];
    unsigned char *ca = NULL;
    size_t ca_n = 0;
    pf_mock_opt opt;
    pf_mock *m = NULL;
    pf_tls *tls = NULL;
    pf_tls_opts to;
    struct timespec rt;
    time_t t0 = 0, build, nb = 0;
    const time_t day = 86400;
    int64_t deadline;
    int fd = -1, nrec = -1;
    build = (time_t)PF_SOURCE_DATE_EPOCH;
    CHECK(clock_gettime(CLOCK_REALTIME, &rt) == 0);
    t0 = rt.tv_sec;
    CHECK(t0 > build);
    CHECK(t0 + 170 * day > t0);
    pf_clock_test_hooks(sec_now, sec_step);
    g_now = t0 + 180 * day;
    CHECK(mkdtemp(dir) != NULL);
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "AbCdEf";
    opt.password = "x";
    opt.sid = "sid";
    opt.fail_list_offset = -1;
    opt.leaf_not_before = build;
    opt.mid_not_before = t0;
    opt.extra_not_before = t0 + 170 * day;
    CHECK(pf_mock_start(&m, dir, &opt) == 0);
    if (!m) {
        pf_clock_test_hooks(sec_now, sec_deny);
        g_now = 1792368000;
        return;
    }
    snprintf(leaf_path, sizeof leaf_path, "%s/good.crt", dir);
    snprintf(mid_path, sizeof mid_path, "%s/mid.crt", dir);
    snprintf(ca_path, sizeof ca_path, "%s/ca.crt", dir);
    snprintf(extra_path, sizeof extra_path, "%s/extra.crt", dir);
    CHECK(pem_der_sha256(leaf_path, leaf) == 0);
    CHECK(pem_der_sha256(mid_path, mid) == 0);
    CHECK(pem_der_sha256(ca_path, anchor) == 0);
    CHECK(pem_der_sha256(extra_path, extra) == 0);
    CHECK(arm_test_ca(pf_mock_ca_path(m)) == 0);
    CHECK(read_all(pf_mock_ca_path(m), &ca, &ca_n, 1) == 0);
    fd = tcp_loopback(pf_mock_https_port(m));
    CHECK(fd >= 0);
    if (fd >= 0 && ca) {
        memset(&to, 0, sizeof to);
        deadline = pf_mono_ms() + 8000;
        to.fd = fd;
        to.hostname = "qc.test.local";
        to.ca_pem = ca;
        to.ca_pem_len = ca_n;
        to.deadline_ms = &deadline;
        CHECK(pf_tls_handshake(&tls, &to) == 0);
        if (tls) {
            nrec = pf_tls_recorded_sha256(tls, digs, 8);
            CHECK(nrec == 2);
            if (nrec == 2) {
                CHECK(dig_is(digs, nrec, leaf));
                CHECK(dig_is(digs, nrec, mid));
                CHECK(!dig_is(digs, nrec, anchor));
                CHECK(!dig_is(digs, nrec, extra));
            }
            CHECK(pf_tls_chain_not_before(tls, &nb) == 0);
            CHECK(nb == t0);
            CHECK(nb != t0 + 170 * day);
            pf_tls_free(tls);
        }
    }
    if (fd >= 0) close(fd);
    free(ca);
    pf_mock_stop(m);
    pf_ca_test_hook(NULL, NULL, 0);
    pf_clock_test_hooks(sec_now, sec_deny);
    g_now = 1792368000;
}

/* Occupy one loopback TCP port. SO_REUSEADDR does not displace that
   listener, so a single DNS TCP bind on the same port must fail. */
static int listen_loopback_tcp(int *port_out) {
    int fd, on = 1;
    struct sockaddr_in in;
    socklen_t sl = sizeof in;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    in.sin_port = htons(0);
    if (bind(fd, (struct sockaddr *)&in, sizeof in) != 0 || listen(fd, 1) != 0) {
        close(fd);
        return -1;
    }
    if (getsockname(fd, (struct sockaddr *)&in, &sl) != 0) {
        close(fd);
        return -1;
    }
    *port_out = ntohs(in.sin_port);
    return fd;
}

static int bind_tcp_once(int port) {
    int fd, on = 1;
    struct sockaddr_in in;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    memset(&in, 0, sizeof in);
    in.sin_family = AF_INET;
    in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    in.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&in, sizeof in) != 0 || listen(fd, 1) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void test_dns_bind_retries_occupied_port(void) {
    int occ = -1, once = -1, udp = -1, tcp = -1;
    int occ_port = 0, port = 0;
    occ = listen_loopback_tcp(&occ_port);
    CHECK(occ >= 0);
    CHECK(occ_port > 0);
    if (occ >= 0 && occ_port > 0) {
        once = bind_tcp_once(occ_port);
        CHECK(once < 0);
        if (once >= 0) close(once);
        CHECK(pf_mock_bind_dns_pair(occ_port, &udp, &tcp, &port) == 0);
        if (udp >= 0) {
            CHECK(tcp >= 0);
            CHECK(port > 0 && port != occ_port);
            close(udp);
            if (tcp >= 0) close(tcp);
        }
    }
    if (occ >= 0) close(occ);
}

/* Pending step is now+180d. The server adds an unrelated certificate at
   now+170d. The floor stays the verified chain, and real time is accepted. */
static void test_floor_extra_not_before(void) {
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-extra-XXXXXX") != 0) dir[0] = 0;
    char floordir[512];
    char path[640], resolv[320], num[32];
    pf_mock_opt opt;
    pf_mock *m = NULL;
    struct timespec rt;
    time_t t0 = 0, build, upper, jumped, extra_nb, stored = 0, pend = 0;
    const time_t day = 86400;
    char *step_argv[5];
    int rc;
    build = (time_t)PF_SOURCE_DATE_EPOCH;
    upper = build + (time_t)PF_TIME_HORIZON;
    CHECK(clock_gettime(CLOCK_REALTIME, &rt) == 0);
    t0 = rt.tv_sec;
    jumped = t0 + 180 * day;
    extra_nb = t0 + 170 * day;
    CHECK(t0 > build && jumped > extra_nb && jumped <= upper && extra_nb > t0);
    floordir[0] = 0;
    CHECK(safe_floor_dir(floordir, sizeof floordir) == 0);
    snprintf(path, sizeof path, "%s/clock.floor", floordir);
    pf_clock_test_hooks(sec_now, sec_step);
    g_now = jumped;
    pf_time_test_helper_path("out/bin/pf1007-timeset");
    pf_time_test_floor_path(path);
    pf_time_test_verify(1);
    pf_time_restart();
    pf_time_pending_store(jumped);
    CHECK(pf_time_pending_get(&pend) == 0 && pend == jumped);
    CHECK(access(path, F_OK) != 0);
    CHECK(mkdtemp(dir) != NULL);
    memset(&opt, 0, sizeof opt);
    opt.sharing_id = "AbCdEf";
    opt.password = "x";
    opt.sid = "sid";
    opt.fail_list_offset = -1;
    opt.leaf_not_before = build;
    opt.mid_not_before = t0;
    opt.extra_not_before = extra_nb;
    CHECK(pf_mock_start(&m, dir, &opt) == 0);
    if (m) {
        FILE *rf;
        CHECK(arm_test_ca(pf_mock_ca_path(m)) == 0);
        snprintf(resolv, sizeof resolv, "%s/resolv", dir);
        rf = fopen(resolv, "w");
        CHECK(rf != NULL);
        if (rf) {
            fprintf(rf, "nameserver 127.0.0.1:%d\n", pf_mock_dns_port(m));
            fclose(rf);
        }
        rc = floor_probe(m, resolv);
        CHECK(rc == PF_HTTP_OK);
        CHECK(read_floor_file(path, &stored) == 0);
        CHECK(stored == t0);
        CHECK(stored != extra_nb && stored != jumped);
        CHECK(pf_time_pending_get(&pend) != 0);
        pf_mock_stop(m);
    }
    snprintf(num, sizeof num, "%lld", (long long)t0);
    step_argv[0] = "out/bin/pf1007-timeset";
    step_argv[1] = "dry-step";
    step_argv[2] = num;
    step_argv[3] = path;
    step_argv[4] = NULL;
    CHECK(timeset_status(step_argv) == PF_TIMESET_STEPPED);
    pf_ca_test_hook(NULL, NULL, 0);
    pf_time_restart();
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");
    pf_time_test_helper_path(NULL);
    pf_time_test_verify(1);
    pf_clock_test_hooks(sec_now, sec_deny);
    g_now = 1792368000;
    rm_tree(floordir);
}

static void test_timeset_prod_rejects_path(void) {
    char *argv[5];
    char path[] = "/tmp/pf1007-prod-floor-reject";
    unlink(path);
    argv[0] = "out/bin/pf1007-timeset-prod";
    argv[1] = NULL;
    CHECK(timeset_status(argv) == PF_TIMESET_USAGE);
    argv[1] = "floor";
    argv[2] = NULL;
    CHECK(timeset_status(argv) == PF_TIMESET_USAGE);
    argv[2] = "1";
    argv[3] = path;
    argv[4] = NULL;
    CHECK(timeset_status(argv) == PF_TIMESET_USAGE);
    CHECK(access(path, F_OK) != 0);
    argv[1] = "1";
    argv[2] = path;
    argv[3] = NULL;
    CHECK(timeset_status(argv) == PF_TIMESET_USAGE);
    CHECK(access(path, F_OK) != 0);
    argv[1] = "dry-step";
    argv[2] = "1";
    argv[3] = NULL;
    CHECK(timeset_status(argv) == PF_TIMESET_USAGE);
    CHECK(source_has("src/net/timeset_main.c", "PF_TIMESET_TEST"));
    CHECK(source_has("src/net/tls.c", "mbedtls_ssl_conf_verify"));
    CHECK(!source_has("src/net/tls.c", "mbedtls_ssl_get_peer_cert"));
    CHECK(source_has("Makefile", "docker image inspect"));
    CHECK(!source_has("Makefile", "--pull"));
    CHECK(!source_has("docs/NETWORK.md", "does not apt-get"));
    CHECK(!source_has("docs/OPEN_QUESTIONS.md", "pf1007-build:latest"));
    CHECK(source_has("docs/NETWORK.md", "docker/snapshot.sources"));
}

static void test_published_hashes(void) {
    const char *docs[] = {"README.md", "docs/HOOKS.md", "docs/NETWORK.md"};
    const char *stale[] = {
        "7026c0c21a7cc9f0e82edec435ace4f7b8cf8644bc5f01f8c8ed541bff0fad2e",
        "8c9ac915db03c6e0d423120ca08ad269cca8c0f2e9371dd764748610b2102198"};
    const char *sentence =
        "The sha256 of the current pf1007-ui and pf1007-timeset binaries is not published.";
    int i, j, st, missing;
    FILE *ef;
    char err[512];
    size_t nread;
    CHECK(!source_has("Makefile", "chgrp pf1007"));
    CHECK(source_has("Makefile", "install.manifest"));
    CHECK(source_has("tools/frame/install.manifest", "/usr/lib/pf1007 0755 root root"));
    CHECK(source_has("tools/frame/install.manifest",
                     "/usr/lib/pf1007/pf1007-timeset 4750 root pf1007"));
    CHECK(!source_has("tools/frame/install.manifest",
                      "/usr/lib/pf1007/pf1007-timeset 0750"));
    CHECK(source_has("Makefile", "pf1007-timeset mode 4750 root:pf1007"));
    CHECK(source_has("docs/HOOKS.md", "/usr/lib/pf1007/pf1007-timeset 4750 root pf1007"));
    CHECK(source_has("tools/frame/install.manifest", "/var/lib/pf1007 0750 root pf1007"));
    CHECK(!source_has("tools/frame/install.manifest", "0770"));
    CHECK(!source_has("tools/frame/install.manifest", "01770"));
    CHECK(source_has("tools/frame/install-timeset.sh", "-m 0750 /var/lib/pf1007"));
    CHECK(source_has("tools/frame/install-timeset.sh", "-o root -g pf1007 -m 4750"));
    CHECK(!source_has("tools/frame/install-timeset.sh", "0770"));
    CHECK(!source_has("tools/frame/install-timeset.sh", "01770"));
    CHECK(source_has("tools/frame/install-timeset.sh", "-m 0755 /usr/lib/pf1007"));
    {
        /* CISO deploy condition: after the install line, chown, chmod 4750,
           then fail unless the setuid bit is set, in that order. */
        const char *seq[] = {
            "install -o root -g pf1007 -m 4750 \"$helper\" /usr/lib/pf1007/pf1007-timeset\n",
            "chown root:pf1007 /usr/lib/pf1007/pf1007-timeset\n",
            "chmod 4750 /usr/lib/pf1007/pf1007-timeset\n",
            "[ -u /usr/lib/pf1007/pf1007-timeset ] || exit 1\n",
        };
        FILE *sf = fopen("tools/frame/install-timeset.sh", "r");
        static char sbuf[8192];
        size_t sn = 0;
        const char *at;
        unsigned k;
        CHECK(sf != NULL);
        if (sf) { sn = fread(sbuf, 1, sizeof sbuf - 1, sf); fclose(sf); }
        sbuf[sn] = 0;
        at = sbuf;
        for (k = 0; k < sizeof seq / sizeof seq[0]; k++) {
            const char *hit = strstr(at, seq[k]);
            CHECK(hit != NULL && (k == 0 || hit == at));
            at = hit ? hit + strlen(seq[k]) : at;
        }
    }
    CHECK(source_has("docs/HOOKS.md", "lists the installed mode for the helper, 4750 root pf1007"));
    CHECK(!source_has("docs/HOOKS.md", "lists that build-tree mode"));
    CHECK(source_has("docs/HOOKS.md", "/usr/lib/pf1007 0755 root root"));
    CHECK(source_has("docs/HOOKS.md", "group pf1007 is missing"));
    CHECK(source_has("tools/frame/install-timeset.sh", "group pf1007 is missing"));
    for (i = 0; i < 3; i++) {
        unsigned char *buf = NULL;
        size_t n = 0;
        char *p;
        int bad_line = 0;
        CHECK(read_all(docs[i], &buf, &n, 1) == 0);
        if (!buf) continue;
        for (j = 0; j < 2; j++) CHECK(strstr((char *)buf, stale[j]) == NULL);
        CHECK(strstr((char *)buf, sentence) != NULL);
        p = (char *)buf;
        while (*p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = 0;
            if (strstr(p, "this tree") && has_hex64(p)) bad_line = 1;
            if (!nl) break;
            p = nl + 1;
        }
        CHECK(!bad_line);
        free(buf);
    }
    missing = system("getent group pf1007 >/dev/null 2>&1");
    pf_tmp_note("/tmp/pf1007-install-check.out");
    pf_tmp_note("/tmp/pf1007-install-check.err");
    st = system(
        "sh tools/frame/install-timeset.sh --check >/tmp/pf1007-install-check.out 2>/tmp/pf1007-install-check.err");
    CHECK(WIFEXITED(st));
    if (WIFEXITED(missing) && WEXITSTATUS(missing) != 0) {
        CHECK(WEXITSTATUS(st) == 1);
        ef = fopen("/tmp/pf1007-install-check.err", "r");
        CHECK(ef != NULL);
        if (ef) {
            nread = fread(err, 1, sizeof err - 1, ef);
            fclose(ef);
            err[nread] = 0;
            CHECK(strstr(err, "group pf1007 is missing") != NULL);
        }
    } else {
        CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    }
}

static void test_ciso_spec(void) {
    CHECK(source_has("docs/HOOKS.md", "wpa-gen"));
    CHECK(source_has("docs/HOOKS.md", "^[0-9a-f]{64}$"));
    CHECK(source_has("docs/HOOKS.md", "^([0-9a-f]{2}){1,32}$"));
    CHECK(source_has("docs/HOOKS.md", "wpa-gen skip block"));
    CHECK(source_has("docs/HOOKS.md", "ssid_hex=abc"));
    CHECK(source_has("docs/HOOKS.md", "WPA-PSK extra"));
    CHECK(source_has("docs/HOOKS.md", "33 octets"));
    CHECK(source_has("docs/HOOKS.md", "One bad block"));
    CHECK(!source_has("docs/HOOKS.md", "rewritten to 64 hex on the next successful join"));
    CHECK(source_has("docs/HOOKS.md", "A closed clock does not write `synology.state`."));
    CHECK(source_has("docs/NETWORK.md", "A closed clock does not write `synology.state`."));
    CHECK(source_has("platform/fbdev_main.c", "pf_app_wipe_secrets"));
    CHECK(source_has("platform/fbdev_main.c", "_exit(PF_EXIT_OK)"));
    CHECK(source_has("platform/sim_sdl.c", "pf_app_wipe_secrets"));
    CHECK(source_has("platform/sim_sdl.c", "_exit(0)"));
    CHECK(source_has("ui/app.c", "PR_SET_DUMPABLE"));
    CHECK(source_has("ui/app.c", "set_screen(real)"));
    CHECK(source_has("ui/app.c", "set_screen(id)"));
    CHECK(source_has("ui/app.c", "set_screen(\"B0-boot-image\")"));
    CHECK(source_has("ui/app.c", "set_screen(\"30-settings\")"));
    CHECK(source_has("ui/app.c", "volatile unsigned char"));
    CHECK(source_has("backend/wpa_ctrl.c", "volatile unsigned char"));
    CHECK(source_has("backend/wpa_ctrl.c", "wipe_bytes(w->conn_psk, sizeof w->conn_psk)"));
    CHECK(!source_has("backend/wpa_ctrl.c", "memset(w->conn_psk"));
    CHECK(source_has("backend/wifi_wpa.c", "pf_wpa_wipe_secrets"));
    CHECK(source_has("src/sources/synology.c", "synology clock gate closed"));
    CHECK(!source_has("src/sources/synology.c", "commit_state(PF_SY_CLOCK_CLOSED"));
}

static void test_verify_selfsigned_flags(void) {
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED) == 1);
    CHECK(pf_tls_verify_flags_selfsigned(0) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED |
                                         MBEDTLS_X509_BADCERT_EXPIRED) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED |
                                         MBEDTLS_X509_BADCERT_FUTURE) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED |
                                         MBEDTLS_X509_BADCERT_CN_MISMATCH) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED |
                                         MBEDTLS_X509_BADCERT_BAD_KEY) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED |
                                         MBEDTLS_X509_BADCERT_BAD_MD) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_NOT_TRUSTED |
                                         MBEDTLS_X509_BADCRL_NOT_TRUSTED) == 0);
    CHECK(pf_tls_verify_flags_selfsigned(MBEDTLS_X509_BADCERT_EXPIRED) == 0);
    CHECK(pf_tls_verify_was_selfsigned() == 0);
    CHECK(source_has("backend/wpa_ctrl.c", "mbedtls_platform_zeroize"));
    CHECK(source_has("backend/wpa_ctrl.c", "g_set_wipes++"));
}

enum { HS_PR = 64, HS_CAP = 2 };

static struct {
    uid_t euid;
    int last;
    int have_last;
    int capset_fail_keep;
    int capset_n;
    pf_time_capset capset[HS_CAP];
    int pr_n;
    int pr_op[HS_PR];
    unsigned long pr_a2[HS_PR];
    unsigned long pr_a3[HS_PR];
    unsigned long pr_a4[HS_PR];
    unsigned long pr_a5[HS_PR];
    int nnp_fail;
    int close_n;
    unsigned close_first, close_last;
    int close_flags;
    int close_enosys;
    int fallback_n;
    int fd_open[3];
    int devnull_n[3];
    int devnull_fail;
    int einval_above;
    int drop_eperm;
} hs;

static void hs_reset(void) {
    memset(&hs, 0, sizeof hs);
    hs.euid = 0;
    hs.have_last = 1;
    hs.last = 40;
    hs.fd_open[0] = hs.fd_open[1] = hs.fd_open[2] = 1;
    hs.einval_above = -1;
}

static uid_t hs_euid(void) { return hs.euid; }

static int hs_capset(const pf_time_capset *caps) {
    if (hs.capset_n < HS_CAP) hs.capset[hs.capset_n] = *caps;
    hs.capset_n++;
    if (hs.capset_fail_keep && caps->permitted[0] != 0) {
        errno = EPERM;
        return -1;
    }
    return 0;
}

static int hs_prctl(int op, unsigned long a2, unsigned long a3, unsigned long a4, unsigned long a5) {
    if (hs.pr_n < HS_PR) {
        hs.pr_op[hs.pr_n] = op;
        hs.pr_a2[hs.pr_n] = a2;
        hs.pr_a3[hs.pr_n] = a3;
        hs.pr_a4[hs.pr_n] = a4;
        hs.pr_a5[hs.pr_n] = a5;
    }
    hs.pr_n++;
    if (op == PR_CAPBSET_DROP) {
        if (hs.drop_eperm) {
            errno = EPERM;
            return -1;
        }
        if (hs.einval_above >= 0 && (int)a2 > hs.einval_above) {
            errno = EINVAL;
            return -1;
        }
        return 0;
    }
    if (op == PR_SET_NO_NEW_PRIVS) {
        if (hs.nnp_fail) {
            errno = EPERM;
            return -1;
        }
        return 0;
    }
    if (op == PR_CAP_AMBIENT && a2 == PR_CAP_AMBIENT_CLEAR_ALL && a3 == 0 && a4 == 0 && a5 == 0)
        return 0;
    errno = EINVAL;
    return -1;
}

static int hs_close_range(unsigned int first, unsigned int last, int flags) {
    hs.close_n++;
    hs.close_first = first;
    hs.close_last = last;
    hs.close_flags = flags;
    if (hs.close_enosys) {
        errno = ENOSYS;
        return -1;
    }
    return 0;
}

static int hs_fallback(void) {
    hs.fallback_n++;
    return 0;
}

static int hs_fd_open(int fd) {
    if (fd < 0 || fd > 2) return 0;
    return hs.fd_open[fd];
}

static int hs_devnull(int fd) {
    if (fd >= 0 && fd <= 2) hs.devnull_n[fd]++;
    if (hs.devnull_fail) return -1;
    return 0;
}

static int hs_last(int *out) {
    if (!hs.have_last) return -1;
    if (out) *out = hs.last;
    return 0;
}

static void hs_ops(struct pf_time_harden_ops *ops) {
    memset(ops, 0, sizeof *ops);
    ops->euid = hs_euid;
    ops->capset = hs_capset;
    ops->prctl = hs_prctl;
    ops->close_range = hs_close_range;
    ops->close_fallback = hs_fallback;
    ops->fd_is_open = hs_fd_open;
    ops->open_devnull = hs_devnull;
    ops->last_cap = hs_last;
}

static int drops_match(const int *drops, int n) {
    int i, di = 0;
    if (hs.pr_n <= 0 || hs.pr_n > HS_PR) return 0;
    if (hs.pr_op[0] != PR_CAP_AMBIENT || hs.pr_a2[0] != PR_CAP_AMBIENT_CLEAR_ALL) return 0;
    if (hs.pr_a3[0] != 0 || hs.pr_a4[0] != 0 || hs.pr_a5[0] != 0) return 0;
    if (hs.pr_op[hs.pr_n - 1] != PR_SET_NO_NEW_PRIVS || hs.pr_a2[hs.pr_n - 1] != 1) return 0;
    if (hs.pr_a3[hs.pr_n - 1] != 0 || hs.pr_a4[hs.pr_n - 1] != 0 || hs.pr_a5[hs.pr_n - 1] != 0)
        return 0;
    for (i = 0; i < hs.pr_n; i++) {
        if (hs.pr_op[i] != PR_CAPBSET_DROP) continue;
        if (di >= n || (int)hs.pr_a2[i] != drops[di] || hs.pr_a2[i] == 25) return 0;
        if (hs.pr_a3[i] != 0 || hs.pr_a4[i] != 0 || hs.pr_a5[i] != 0) return 0;
        di++;
    }
    return di == n;
}

static int run_selftest(const char *bin, char *out, size_t cap, int *code) {
    int sp[2];
    pid_t pid;
    size_t got = 0;
    int status = -1;
    if (pipe(sp) != 0) return -1;
    pid = fork();
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        return -1;
    }
    if (pid == 0) {
        int extra[2];
        if (dup2(sp[1], STDOUT_FILENO) < 0) _exit(127);
        close(sp[0]);
        close(sp[1]);
        if (pipe(extra) != 0) _exit(127);
        if (extra[0] != 7 && extra[1] != 7 && dup2(extra[0], 7) < 0) _exit(127);
        /* User namespace: euid 0 and a full capability set, then the helper
           drops to CAP_SYS_TIME. A missing unshare is exit 127, a failure. */
        execlp("unshare", "unshare", "-r", "--", bin, "--selftest", (char *)NULL);
        _exit(127);
    }
    close(sp[1]);
    while (got + 1 < cap) {
        ssize_t n = read(sp[0], out + got, cap - 1 - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        got += (size_t)n;
    }
    out[got] = 0;
    close(sp[0]);
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (code) *code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return 0;
}

static int field_ull(const char *text, const char *key, unsigned long long *out) {
    char label[32];
    const char *p;
    snprintf(label, sizeof label, "%s: ", key);
    p = strstr(text, label);
    if (!p || sscanf(p + strlen(label), "%llx", out) != 1) return -1;
    return 0;
}

static int field_int(const char *text, const char *key, int *out) {
    char label[32];
    const char *p;
    snprintf(label, sizeof label, "%s: ", key);
    p = strstr(text, label);
    if (!p || sscanf(p + strlen(label), "%d", out) != 1) return -1;
    return 0;
}

static void expect_cap_line(const char *text) {
    unsigned long long inh = 1, prm = 0, eff = 0, bnd = 0, amb = 1;
    int nnp = -1, extra = -1;
    CHECK(strstr(text, "skipped:") == NULL);
    CHECK(field_ull(text, "CapInh", &inh) == 0);
    CHECK(field_ull(text, "CapPrm", &prm) == 0);
    CHECK(field_ull(text, "CapEff", &eff) == 0);
    CHECK(field_ull(text, "CapBnd", &bnd) == 0);
    CHECK(field_ull(text, "CapAmb", &amb) == 0);
    CHECK(field_int(text, "NoNewPrivs", &nnp) == 0);
    CHECK(field_int(text, "ExtraFds", &extra) == 0);
    CHECK(inh == 0);
    CHECK(prm == 0x0000000002000000ULL);
    CHECK(eff == 0x0000000002000000ULL);
    CHECK(bnd == 0x0000000002000000ULL);
    CHECK(amb == 0);
    CHECK(nnp == 1);
    CHECK(extra == 0);
}

static int file_is(const char *path, const char *text) {
    char buf[64];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;
    size_t want;
    if (fd < 0) return 0;
    want = strlen(text);
    n = read(fd, buf, sizeof buf);
    close(fd);
    return n == (ssize_t)want && memcmp(buf, text, want) == 0;
}

/* 1 when `unshare -r` can map the caller's uid. reason explains a refusal.
   unshare(CLONE_NEWUSER) alone is not enough: writing uid_map can still fail. */
static int user_ns_available(char *reason, size_t n) {
    int sp[2];
    pid_t pid;
    int status = -1;
    char buf[160];
    size_t got = 0;
    size_t i;
    if (pipe(sp) != 0) {
        snprintf(reason, n, "pipe: %s", strerror(errno));
        return 0;
    }
    pid = fork();
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        snprintf(reason, n, "fork: %s", strerror(errno));
        return 0;
    }
    if (pid == 0) {
        int devnull;
        close(sp[0]);
        if (dup2(sp[1], STDERR_FILENO) < 0) _exit(127);
        close(sp[1]);
        devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            close(devnull);
        }
        execlp("unshare", "unshare", "-r", "true", (char *)NULL);
        dprintf(STDERR_FILENO, "exec unshare: %s", strerror(errno));
        _exit(127);
    }
    close(sp[1]);
    while (got + 1 < sizeof buf) {
        ssize_t r = read(sp[0], buf + got, sizeof buf - 1 - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        got += (size_t)r;
    }
    buf[got] = 0;
    close(sp[0]);
    for (i = 0; i < got; i++) {
        if (buf[i] == '\n' || buf[i] == '\r') buf[i] = 0;
    }
    if (waitpid(pid, &status, 0) < 0) {
        snprintf(reason, n, "waitpid: %s", strerror(errno));
        return 0;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return 1;
    if (buf[0] && n > 0) {
        size_t len = strlen(buf);
        if (len >= n) len = n - 1;
        memcpy(reason, buf, len);
        reason[len] = 0;
    } else if (WIFEXITED(status)) snprintf(reason, n, "child exit %d", WEXITSTATUS(status));
    else snprintf(reason, n, "child status %d", status);
    return 0;
}

static void test_timeset_harden(void) {
    char why[128];
    struct pf_time_harden_ops ops;
    pf_time_capset keep;
    int drops[64];
    int seen[41];
    int n, i, bad, code = -1, code_prod = -1;
    char host[1024], prod[1024];
    char *argv[4];
    struct timespec before, after;
    if (!user_ns_available(why, sizeof why)) {
        printf("SKIP test_timeset_harden: unprivileged user namespaces unavailable (%s)\n", why);
        fflush(stdout);
        g_skip++;
        return;
    }
    memset(seen, 0, sizeof seen);
    pf_time_cap_keep_sys_time(NULL);
    pf_time_cap_keep_sys_time(&keep);
    CHECK(keep.effective[0] == 0x02000000u && keep.effective[1] == 0);
    CHECK(keep.permitted[0] == 0x02000000u && keep.permitted[1] == 0);
    CHECK(keep.inheritable[0] == 0 && keep.inheritable[1] == 0);
    n = pf_time_cap_bset_drops(40, drops, 64);
    CHECK(n == 40);
    bad = 0;
    for (i = 0; i < n; i++) {
        if (drops[i] < 0 || drops[i] > 40 || drops[i] == 25) bad = 1;
        else seen[drops[i]]++;
    }
    for (i = 0; i <= 40; i++) {
        if (i == 25) continue;
        if (seen[i] != 1) bad = 1;
    }
    CHECK(!bad);
    CHECK(pf_time_cap_bset_drops(40, drops, 1) == -1);
    CHECK(pf_time_cap_bset_drops(-1, drops, 64) == -1);
    CHECK(pf_time_harden_with(NULL) == -1);

    hs_reset();
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == 0);
    CHECK(hs.capset_n == 1 && memcmp(&hs.capset[0], &keep, sizeof keep) == 0);
    CHECK(hs.pr_n == 42 && drops_match(drops, n));
    CHECK(hs.close_n == 1 && hs.close_first == 3 && hs.close_last == ~0U && hs.close_flags == 0);
    CHECK(hs.fallback_n == 0 && hs.devnull_n[0] == 0 && hs.devnull_n[1] == 0 && hs.devnull_n[2] == 0);

    hs_reset();
    hs.close_enosys = 1;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == 0);
    CHECK(hs.close_n == 1 && hs.fallback_n == 1);

    hs_reset();
    hs.fd_open[1] = 0;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == 0);
    CHECK(hs.devnull_n[0] == 0 && hs.devnull_n[1] == 1 && hs.devnull_n[2] == 0);

    hs_reset();
    hs.fd_open[0] = 0;
    hs.devnull_fail = 1;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == -1);

    hs_reset();
    hs.euid = 1000;
    hs.nnp_fail = 1;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == -1);
    CHECK(hs.close_n == 0);

    hs_reset();
    hs.drop_eperm = 1;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == -1);
    CHECK(hs.capset_n == 0 && hs.close_n == 0);

    hs_reset();
    hs.euid = 1000;
    hs.drop_eperm = 1;
    hs.capset_fail_keep = 1;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == 0);
    CHECK(hs.capset_n == 2 && memcmp(&hs.capset[0], &keep, sizeof keep) == 0);
    CHECK(hs.capset[1].effective[0] == 0 && hs.capset[1].effective[1] == 0);
    CHECK(hs.capset[1].permitted[0] == 0 && hs.capset[1].permitted[1] == 0);
    CHECK(hs.capset[1].inheritable[0] == 0 && hs.capset[1].inheritable[1] == 0);
    CHECK(hs.close_n == 1 && hs.pr_op[hs.pr_n - 1] == PR_SET_NO_NEW_PRIVS);

    hs_reset();
    hs.have_last = 0;
    hs.einval_above = 5;
    hs_ops(&ops);
    CHECK(pf_time_harden_with(&ops) == 0);
    /* Ambient, drops 0..5, the EINVAL probe at 6, then no_new_privs. */
    CHECK(hs.pr_n == 9);
    bad = 0;
    for (i = 0; i < hs.pr_n; i++) {
        if (hs.pr_op[i] == PR_CAPBSET_DROP && (hs.pr_a2[i] > 6 || hs.pr_a2[i] == 25)) bad = 1;
    }
    CHECK(!bad && hs.pr_a2[1] == 0 && hs.pr_a2[6] == 5 && hs.pr_a2[7] == 6);
    CHECK(hs.pr_op[8] == PR_SET_NO_NEW_PRIVS);

    CHECK(clock_gettime(CLOCK_REALTIME, &before) == 0);
    CHECK(run_selftest("out/bin/pf1007-timeset", host, sizeof host, &code) == 0);
    CHECK(run_selftest("out/bin/pf1007-timeset-prod", prod, sizeof prod, &code_prod) == 0);
    CHECK(clock_gettime(CLOCK_REALTIME, &after) == 0);
    CHECK(after.tv_sec >= before.tv_sec && after.tv_sec - before.tv_sec < 30);
    CHECK(code == 0 && code_prod == 0);
    printf("capeff-selftest host exit %d\n%s", code, host);
    printf("capeff-selftest prod exit %d\n%s", code_prod, prod);
    fflush(stdout);
    expect_cap_line(host);
    expect_cap_line(prod);
    argv[0] = "out/bin/pf1007-timeset-prod";
    argv[1] = "--selftest";
    argv[2] = "1";
    argv[3] = NULL;
    CHECK(timeset_status(argv) == PF_TIMESET_USAGE);
    CHECK(source_has("docs/HOOKS.md", "4750"));
    CHECK(source_has("docs/HOOKS.md", "--selftest"));
    CHECK(source_has("docs/HOOKS.md", "unshare -r"));
    CHECK(!source_has("docs/HOOKS.md", "skipped: needs root"));
    CHECK(!source_has("docs/HOOKS.md", "setcap cap_sys_time=ep"));
    CHECK(source_has("src/net/timepol.c", "O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC"));
    CHECK(source_has("src/net/timeset_main.c", "pf_time_harden"));
}

static void test_floor_temp_path(void) {
    char dir[512];
    char path[640], tmp[660], victim[640], num[32];
    char *argv[6];
    struct stat st;
    struct timespec rt;
    time_t build = (time_t)PF_SOURCE_DATE_EPOCH;
    time_t now;
    int fd;
    const char *safe = "SAFE\n";
    dir[0] = 0;
    CHECK(safe_floor_dir(dir, sizeof dir) == 0);
    snprintf(path, sizeof path, "%s/clock.floor", dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    snprintf(victim, sizeof victim, "%s/victim", dir);
    fd = open(victim, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, safe, 5) == 5);
        close(fd);
    }
    pf_time_test_floor_path(path);
    /* A symlink temp is unlinked and not followed. The victim stays. */
    CHECK(symlink(victim, tmp) == 0);
    CHECK(pf_time_floor_write(build + 1000) == 0);
    CHECK(lstat(tmp, &st) != 0);
    CHECK(file_is(victim, safe));
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode));
    unlink(path);
    CHECK(symlink(victim, path) == 0);
    CHECK(pf_time_floor_write(build + 1000) != 0);
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(file_is(victim, safe));
    unlink(path);

    CHECK(clock_gettime(CLOCK_REALTIME, &rt) == 0);
    now = rt.tv_sec;
    CHECK(now >= build && now <= build + (time_t)PF_TIME_HORIZON);
    snprintf(num, sizeof num, "%lld", (long long)now);
    argv[0] = "out/bin/pf1007-timeset";
    argv[1] = "floor";
    argv[2] = num;
    argv[3] = path;
    argv[4] = NULL;
    CHECK(symlink(victim, tmp) == 0);
    CHECK(timeset_status(argv) == PF_TIMESET_FLOOR_WRITTEN);
    CHECK(lstat(tmp, &st) != 0);
    CHECK(file_is(victim, safe));
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode));
    unlink(path);
    CHECK(symlink(victim, path) == 0);
    CHECK(timeset_status(argv) == PF_TIMESET_FLOOR_FAILED);
    CHECK(lstat(path, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(file_is(victim, safe));
    unlink(path);

    CHECK(pf_time_floor_write(build + 1000) == 0);
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode));
    CHECK((st.st_mode & 0777) == 0644);
    CHECK(st.st_uid == geteuid());
    CHECK(access(tmp, F_OK) != 0);
    unlink(path);
    fd = open(path, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
    CHECK(fd >= 0);
    if (fd >= 0) close(fd);
    CHECK(pf_time_floor_write(build + 2000) == 0);
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0644);
    unlink(path);
    CHECK(chmod(dir, 0770) == 0);
    CHECK(pf_time_floor_write(now) != 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(chmod(dir, 01770) == 0);
    CHECK(pf_time_floor_write(now) != 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(chmod(dir, 0750) == 0);
    CHECK(pf_time_floor_write(now) == 0);
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0644);
    CHECK(timeset_status(argv) == PF_TIMESET_FLOOR_WRITTEN);
    CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0644);
    CHECK(chmod(dir, 0700) == 0);
    unlink(path);
    unlink(victim);
    rm_tree(dir);
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");

    CHECK(pf_time_floor_dir_ok(0, 0, 0755) == 1);
    CHECK(pf_time_floor_dir_ok(0, 0, 0750) == 1);
    CHECK(pf_time_floor_dir_ok(0, 0, 0700) == 1);
    CHECK(pf_time_floor_dir_ok(0, 0, 0770) == 0);
    CHECK(pf_time_floor_dir_ok(0, 0, 0777) == 0);
    CHECK(pf_time_floor_dir_ok(0, 0, 01770) == 1);
    CHECK(pf_time_floor_dir_ok(0, 0, 01777) == 1);
    CHECK(pf_time_floor_dir_ok(0, 1000, 0755) == 0);
    CHECK(pf_time_floor_dir_ok(0, 1000, 01770) == 0);
    CHECK(pf_time_floor_dir_ok(1000, 1000, 0700) == 1);
    CHECK(pf_time_floor_dir_ok(1000, 0, 0755) == 1);
    CHECK(pf_time_floor_dir_ok(1000, 1000, 0777) == 0);
    CHECK(pf_time_floor_dir_ok(1000, 1000, 01777) == 1);
    CHECK(pf_time_floor_dir_ok(1000, 1000, 0770) == 0);
}

static void test_floor_defenses(void) {
    char dir[512], path[640], tmp[660], body[80];
    char real[640], linkpath[640], marker[768], mid[640], leaf[768], nested[1024];
    char dotdot[1024], base[256], tmpdir[384];
    if (pf_tmp_template(tmpdir, sizeof tmpdir, "pf1007-floor-reject-XXXXXX") != 0) tmpdir[0] = 0;
    struct stat st;
    time_t build = (time_t)PF_SOURCE_DATE_EPOCH;
    time_t upper = build + (time_t)PF_TIME_HORIZON;
    time_t got = 0;
    const char *slash;
    int fd;
    dir[0] = 0;
    pf_time_test_fail_dir_fsync(0);
    pf_time_test_floor_owner((uid_t)-1);
    CHECK(safe_floor_dir(dir, sizeof dir) == 0);
    snprintf(path, sizeof path, "%s/clock.floor", dir);
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    pf_time_test_floor_path(path);

    CHECK(write_raw(tmp, "STALE\n") == 0);
    CHECK(pf_time_floor_write(build + 90) == 0);
    CHECK(access(tmp, F_OK) != 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 90);
    unlink(path);
    CHECK(mkdir(tmp, 0700) == 0);
    CHECK(pf_time_floor_write(build + 90) != 0);
    CHECK(lstat(tmp, &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(access(path, F_OK) != 0);
    CHECK(rmdir(tmp) == 0);

    snprintf(real, sizeof real, "%s/real", dir);
    snprintf(linkpath, sizeof linkpath, "%s/link", dir);
    snprintf(marker, sizeof marker, "%s/marker", real);
    CHECK(mkdir(real, 0700) == 0);
    fd = open(marker, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, "NO\n", 3) == 3);
        close(fd);
    }
    CHECK(symlink(real, linkpath) == 0);
    snprintf(nested, sizeof nested, "%s/clock.floor", linkpath);
    pf_time_test_floor_path(nested);
    CHECK(pf_time_floor_write(build + 40) != 0);
    CHECK(lstat(linkpath, &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(file_is(marker, "NO\n"));
    CHECK(access(nested, F_OK) != 0);

    snprintf(mid, sizeof mid, "%s/mid", dir);
    snprintf(leaf, sizeof leaf, "%s/leaf", mid);
    CHECK(mkdir(mid, 0700) == 0);
    CHECK(mkdir(leaf, 0700) == 0);
    snprintf(nested, sizeof nested, "%s/clock.floor", leaf);
    pf_time_test_floor_path(nested);
    CHECK(chmod(mid, 0770) == 0);
    CHECK(pf_time_floor_write(build + 40) != 0);
    CHECK(access(nested, F_OK) != 0);
    CHECK(chmod(mid, 01770) == 0);
    CHECK(pf_time_floor_write(build + 40) != 0);
    CHECK(access(nested, F_OK) != 0);
    CHECK(chmod(mid, 0750) == 0);
    CHECK(pf_time_floor_write(build + 40) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 40);
    unlink(nested);

    slash = strrchr(dir, '/');
    CHECK(slash && slash[1]);
    snprintf(base, sizeof base, "%s", slash ? slash + 1 : "");
    snprintf(dotdot, sizeof dotdot, "%s/../%s/clock.floor", dir, base);
    pf_time_test_floor_path(dotdot);
    CHECK(pf_time_floor_write(build + 40) != 0);

    CHECK(mkdtemp(tmpdir) != NULL);
    snprintf(nested, sizeof nested, "%s/clock.floor", tmpdir);
    pf_time_test_floor_path(nested);
    CHECK(pf_time_floor_write(build + 40) != 0);
    CHECK(access(nested, F_OK) != 0);
    rmdir(tmpdir);

    pf_time_test_floor_path(path);
    pf_time_test_floor_owner(1);
    CHECK(pf_time_floor_write(build + 40) != 0);
    CHECK(access(path, F_OK) != 0);
    pf_time_test_floor_owner((uid_t)-1);
    CHECK(pf_time_floor_write(build + 40) == 0);
    unlink(path);

    CHECK(write_raw(path, "") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, "\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    snprintf(body, sizeof body, "%lldxyz\n", (long long)(build + 1000));
    CHECK(write_raw(path, body) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, "+5\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, "-1\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, " 10\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, "10 \n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, "10\n\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    CHECK(write_raw(path, "99999999999999999999\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    snprintf(body, sizeof body, "%lld\n", (long long)upper + 1);
    CHECK(write_raw(path, body) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    snprintf(body, sizeof body, "%lld\n", (long long)upper);
    CHECK(write_raw(path, body) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == upper);
    CHECK(write_raw(path, "1\n") == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build);
    snprintf(body, sizeof body, "%lld\n", (long long)build + 50);
    CHECK(write_raw(path, body) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 50);

    pf_time_test_fail_dir_fsync(1);
    CHECK(pf_time_floor_write(build + 80) == -1);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 80);
    pf_time_test_fail_dir_fsync(0);
    CHECK(pf_time_floor_write(build + 80) == 0);
    CHECK(pf_time_floor_read(&got) == 0 && got == build + 80);

    CHECK(source_has("src/net/timepol.c", "O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC"));
    CHECK(source_has("src/net/timepol.c", "unlinkat"));
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");
    pf_time_test_fail_dir_fsync(0);
    pf_time_test_floor_owner((uid_t)-1);
    rm_tree(dir);
}

void test_sec(int *n, int *fail) {
    g_n = n;
    g_fail = fail;
    test_dns_bind_retries_occupied_port();
    test_ciso_spec();
    test_verify_selfsigned_flags();
    pf_time_test_verify(1);
    pf_time_restart();
    pf_time_test_floor_path("/tmp/pf1007-sec-floor-absent");
    pf_clock_test_hooks(sec_now, sec_deny);
    g_now = 1792368000;
    test_chains();
    test_ca_pin();
    test_ca_hash_doc();
    test_ids();
    test_index_files();
    test_sy_index_and_backfill();
    test_http_limits();
    test_time_rules();
    test_floor_chain();
    test_recorded_excludes_anchor();
    test_floor_extra_not_before();
    test_timeset_prod_rejects_path();
    test_published_hashes();
    test_dns();
    test_jpeg();
    test_owner_and_wipe();
    test_corpus();
    test_storage_constants();
    test_timeset_harden();
    test_floor_temp_path();
    test_floor_defenses();
    pf_ca_test_hook(NULL, NULL, 0);
    pf_time_test_floor_path(NULL);
    pf_time_test_helper_path(NULL);
    pf_clock_test_hooks(NULL, NULL);
}
