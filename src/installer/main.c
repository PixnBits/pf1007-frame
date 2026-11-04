#include "screens.h"
#include "qr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int write_dump(const char *path, const char *text)
{
    FILE *fp;
    if (path == NULL || path[0] == 0) {
        fputs(text, stdout);
        return 0;
    }
    fp = fopen(path, "w");
    if (fp == NULL) {
        return -1;
    }
    fputs(text, fp);
    fclose(fp);
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
        "usage: pf1007-installer --error CODE --what TEXT --why TEXT [--need TEXT] [--dump FILE]\n"
        "       pf1007-installer --consent --sha TEXT --size TEXT --fw TEXT --question TEXT [--risk TEXT] [--dump FILE] [--decision VAL]\n"
        "       pf1007-installer --notnow [--dump FILE]\n"
        "       pf1007-installer --unavailable [--dump FILE]\n");
}

int main(int argc, char **argv)
{
    const char *mode = NULL;
    const char *code = NULL;
    const char *what = NULL;
    const char *why = NULL;
    const char *need = NULL;
    const char *sha = NULL;
    const char *size = NULL;
    const char *fw = NULL;
    const char *question = NULL;
    const char *risk = NULL;
    const char *dump = NULL;
    const char *decision = NULL;
    const char *env_dec;
    char text[8192];
    int i;
    PfQr qr;

    env_dec = getenv("PF_INSTALLER_DECISION");
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--error") == 0 && i + 1 < argc) {
            mode = "error";
            code = argv[++i];
        } else if (strcmp(argv[i], "--consent") == 0) {
            mode = "consent";
        } else if (strcmp(argv[i], "--notnow") == 0) {
            mode = "notnow";
        } else if (strcmp(argv[i], "--unavailable") == 0) {
            mode = "unavailable";
        } else if (strcmp(argv[i], "--what") == 0 && i + 1 < argc) {
            what = argv[++i];
        } else if (strcmp(argv[i], "--why") == 0 && i + 1 < argc) {
            why = argv[++i];
        } else if (strcmp(argv[i], "--need") == 0 && i + 1 < argc) {
            need = argv[++i];
        } else if (strcmp(argv[i], "--sha") == 0 && i + 1 < argc) {
            sha = argv[++i];
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            size = argv[++i];
        } else if (strcmp(argv[i], "--fw") == 0 && i + 1 < argc) {
            fw = argv[++i];
        } else if (strcmp(argv[i], "--question") == 0 && i + 1 < argc) {
            question = argv[++i];
        } else if (strcmp(argv[i], "--risk") == 0 && i + 1 < argc) {
            risk = argv[++i];
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump = argv[++i];
        } else if (strcmp(argv[i], "--decision") == 0 && i + 1 < argc) {
            decision = argv[++i];
        } else {
            usage();
            return 2;
        }
    }
    if (mode == NULL) {
        usage();
        return 2;
    }
    if (pf_qr_encode(&qr, (const unsigned char *)PF_INSTALL_URL,
            strlen(PF_INSTALL_URL)) != 0) {
        fprintf(stderr, "qr encode failed\n");
        return 1;
    }
    if (strcmp(mode, "error") == 0) {
        if (code == NULL) {
            usage();
            return 2;
        }
        pf_installer_error_text(text, sizeof(text), code, what, why, need);
        snprintf(text + strlen(text), sizeof(text) - strlen(text),
            "QR version %d size %d\n", qr.version, qr.size);
        if (write_dump(dump, text) != 0) {
            return 1;
        }
#ifdef PF_INSTALLER_TEST
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_error(code, what, why, need);
#endif
    }
    if (strcmp(mode, "consent") == 0) {
        pf_installer_consent1_text(text, sizeof(text), sha, size, fw);
        pf_installer_consent2_text(text + strlen(text),
            sizeof(text) - strlen(text), question, risk);
        if (write_dump(dump, text) != 0) {
            return 1;
        }
        if (decision == NULL) {
            decision = env_dec;
        }
        if (decision == NULL || decision[0] == 0) {
#ifdef PF_INSTALLER_TEST
            fprintf(stderr, "consent needs --decision in test mode\n");
            return 2;
#else
            if (getenv("PF_INSTALLER_TEST")) {
                fprintf(stderr, "consent needs --decision in test mode\n");
                return 2;
            }
            {
                char dbuf[16];
                dbuf[0] = 0;
                if (pf_installer_run_consent(sha, size, fw, question, risk,
                        dbuf, sizeof(dbuf)) != 0) {
                    return 1;
                }
                printf("DECISION %s\n", dbuf);
                return 0;
            }
#endif
        }
        if (strcmp(decision, "install") != 0 && strcmp(decision, "notnow") != 0) {
            fprintf(stderr, "decision must be install or notnow\n");
            return 2;
        }
        printf("DECISION %s\n", decision);
        return 0;
    }
    if (strcmp(mode, "notnow") == 0) {
        pf_installer_notnow_text(text, sizeof(text));
        return write_dump(dump, text) == 0 ? 0 : 1;
    }
    if (strcmp(mode, "unavailable") == 0) {
        pf_installer_unavailable_text(text, sizeof(text));
        return write_dump(dump, text) == 0 ? 0 : 1;
    }
    usage();
    return 2;
}
