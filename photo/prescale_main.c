#define _DEFAULT_SOURCE
#include "prescale.h"

#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv) {
    int wrote = 0, failed = 0;
    if (argc != 3) {
        fprintf(stderr, "usage: pf1007-prescale <src_dir> <out_dir>\n");
        return 1;
    }
    if (nice(19) < 0) { /* best-effort */ }
    if (pf_prescale_dir(argv[1], argv[2], NULL, NULL, &wrote, &failed) != 0) {
        fprintf(stderr, "pf1007-prescale: cannot open %s\n", argv[1]);
        return 1;
    }
    fprintf(stderr, "prescale wrote %d failed %d\n", wrote, failed);
    return 0;
}
