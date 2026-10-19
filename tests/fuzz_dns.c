#include "src/net/dns.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One packet. Returns 0. A rejected packet must not keep a parsed answer. */
int pf_fuzz_dns(const uint8_t *data, size_t size) {
    pf_dns_addr out[4];
    char cname[256];
    int n = 0;
    uint16_t id = 0;
    if (!data && size) return 0;
    if (size >= 2) id = (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
    cname[0] = 'x';
    cname[1] = 0;
    pf_dns_parse_response(data, size, id, "example.com", NULL, 1, cname, sizeof cname, out, 4, &n);
    n = 1;
    snprintf(cname, sizeof cname, "%s", "kept.example");
    pf_dns_parse_response(data, size, 0, "name.example", NULL, 28, cname, sizeof cname, out, 4, &n);
    return 0;
}

#if defined(PF_FUZZ_STANDALONE)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    return pf_fuzz_dns(data, size);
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
        pf_fuzz_dns(buf, n);
        free(buf);
    }
    return 0;
}
#endif
#endif
