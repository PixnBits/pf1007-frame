#include "fw.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(void)
{
    fprintf(stderr,
        "usage: fwtool mbr IMG\n"
        "       fwtool scriptbin FILE SECTION KEY\n"
        "       fwtool gsl KO VARIANT OUT\n"
        "       fwtool gsl KO --list\n"
        "       fwtool fat IMG PATH [START COUNT]\n"
        "       fwtool ext4 IMG START COUNT\n"
        "       fwtool ext4map IMG START COUNT PATH\n"
        "       fwtool bootpkg IMG [BYTE_OFFSET]\n");
}

static int parse_u64(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v;

    if (!s || !s[0] || s[0] == '-') {
        return -1;
    }
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') {
        return -1;
    }
    *out = (uint64_t)v;
    return 0;
}

int main(int argc, char **argv)
{
    uint64_t start = 0;
    uint64_t count = 0;
    uint64_t offset = 0;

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
        if (argc == 4) {
            return fw_cmd_fat(argv[2], argv[3], 0, 0, 0);
        }
        if (argc == 6 && parse_u64(argv[4], &start) == 0 && parse_u64(argv[5], &count) == 0) {
            return fw_cmd_fat(argv[2], argv[3], 1, start, count);
        }
        usage();
        return 2;
    }
    if (strcmp(argv[1], "ext4") == 0) {
        if (argc != 5 || parse_u64(argv[3], &start) != 0 || parse_u64(argv[4], &count) != 0) {
            usage();
            return 2;
        }
        return fw_cmd_ext4(argv[2], start, count);
    }
    if (strcmp(argv[1], "ext4map") == 0) {
        if (argc != 6 || parse_u64(argv[3], &start) != 0 || parse_u64(argv[4], &count) != 0) {
            usage();
            return 2;
        }
        return fw_cmd_ext4map(argv[2], start, count, argv[5]);
    }
    if (strcmp(argv[1], "bootpkg") == 0) {
        if (argc == 3) {
            return fw_cmd_bootpkg(argv[2], 0, 0);
        }
        if (argc == 4 && parse_u64(argv[3], &offset) == 0) {
            return fw_cmd_bootpkg(argv[2], 1, offset);
        }
        usage();
        return 2;
    }
    usage();
    return 2;
}
