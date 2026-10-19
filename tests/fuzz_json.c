#include "src/sources/synology.h"

#include <stdio.h>
#include <stdlib.h>

/* One JSON buffer. The length is the caller's; the buffer need not be a C string. */
int pf_fuzz_json(const uint8_t *data, size_t size) {
    int kept = 0, dropped = 0;
    if (!data && size) return 0;
    pf_synology_count_list((const char *)data, size, &kept, &dropped);
    return 0;
}

#if defined(PF_FUZZ_STANDALONE)
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    return pf_fuzz_json(data, size);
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
        pf_fuzz_json(buf, n);
        free(buf);
    }
    return 0;
}
#endif
#endif
