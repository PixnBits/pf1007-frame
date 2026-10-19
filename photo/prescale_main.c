#define _DEFAULT_SOURCE
#include "prescale.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv) {
    int wrote = 0, failed = 0;
    int i = 1;
    while (i < argc && strncmp(argv[i], "--", 2) == 0) {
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
    if (nice(19) < 0) { /* best-effort */ }
    if (pf_prescale_dir(argv[i], argv[i + 1], NULL, NULL, &wrote, &failed) != 0) {
        fprintf(stderr, "pf1007-prescale: cannot open %s\n", argv[i]);
        return 1;
    }
    fprintf(stderr, "prescale wrote %d failed %d\n", wrote, failed);
    return 0;
}
