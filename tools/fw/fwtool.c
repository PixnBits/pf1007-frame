#include "fw.h"

#include <stdio.h>
#include <string.h>

static void usage(void)
{
    fprintf(stderr,
        "usage: fwtool mbr IMG\n"
        "       fwtool scriptbin FILE SECTION KEY\n"
        "       fwtool gsl KO VARIANT OUT\n"
        "       fwtool gsl KO --list\n"
        "       fwtool fat IMG PATH\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }
    if (strcmp(argv[1], "mbr") == 0) {
        if (argc != 3) {
            usage();
            return 2;
        }
        return fw_cmd_mbr(argv[2]);
    }
    if (strcmp(argv[1], "scriptbin") == 0) {
        if (argc != 5) {
            usage();
            return 2;
        }
        return fw_cmd_scriptbin(argv[2], argv[3], argv[4]);
    }
    if (strcmp(argv[1], "gsl") == 0) {
        if (argc == 4 && strcmp(argv[3], "--list") == 0) {
            return fw_cmd_gsl(argv[2], NULL, NULL, 1);
        }
        if (argc != 5) {
            usage();
            return 2;
        }
        return fw_cmd_gsl(argv[2], argv[3], argv[4], 0);
    }
    if (strcmp(argv[1], "fat") == 0) {
        if (argc != 4) {
            usage();
            return 2;
        }
        return fw_cmd_fat(argv[2], argv[3]);
    }
    usage();
    return 2;
}
