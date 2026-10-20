#define _DEFAULT_SOURCE
#include "prescale.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static int heic_path(const char *path) {
    const char *base;
    size_t n;
    if (!path) return 0;
    base = strrchr(path, '/');
    base = base ? base + 1 : path;
    n = strlen(base);
    if (n >= 5 && strcasecmp(base + n - 5, ".heic") == 0) return 1;
    if (n >= 5 && strcasecmp(base + n - 5, ".heif") == 0) return 1;
    return 0;
}

static void host_nice(void) {
#ifndef PF_TARGET_FRAME
    if (nice(19) < 0) { /* best-effort */ }
#else
    /* The frame parent already set nice 10 and the address limit. */
#endif
}

int main(int argc, char **argv) {
    int wrote = 0, failed = 0;
    int i = 1;
    while (i < argc && strncmp(argv[i], "--", 2) == 0) {
        if (strcmp(argv[i], "--file") == 0) {
            const char *src, *out, *stem, *album;
            if (argc - i < 4) {
                fprintf(stderr, "usage: pf1007-prescale --file <src> <out_dir> <stem> [album]\n");
                return 1;
            }
            src = argv[i + 1];
            out = argv[i + 2];
            stem = argv[i + 3];
            album = (argc - i >= 5) ? argv[i + 4] : "";
            if (heic_path(src)) return 2;
            host_nice();
            if (pf_prescale_file(src, out, stem, album) != 0) return 1;
            return 0;
        }
        if (strcmp(argv[i], "--quality") == 0 && i + 1 < argc) {
            pf_prescale_set_quality(atoi(argv[++i]));
            i++;
            continue;
        }
        if (strcmp(argv[i], "--keep-exif") == 0) {
            pf_prescale_set_keep_exif(1);
            i++;
            continue;
        }
        fprintf(stderr, "usage: pf1007-prescale [--quality N] [--keep-exif] <src_dir> <out_dir>\n");
        return 1;
    }
    if (argc - i != 2) {
        fprintf(stderr, "usage: pf1007-prescale [--quality N] [--keep-exif] <src_dir> <out_dir>\n");
        return 1;
    }
    host_nice();
    if (pf_prescale_dir(argv[i], argv[i + 1], NULL, NULL, &wrote, &failed) != 0) {
        fprintf(stderr, "pf1007-prescale: cannot open %s\n", argv[i]);
        return 1;
    }
    fprintf(stderr, "prescale wrote %d failed %d\n", wrote, failed);
    return 0;
}
