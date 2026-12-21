#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "screens.h"
#include "screens_copy.h"
#include "qr.h"
#include "ui_log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

/* Drop a short line on a tty or kmsg without waiting for a reader.
 * Allowed paths are the installer mirror targets. Tests may pass
 * PF_NBWRITE_ANY=1 for a non-/dev path. A missing node or EAGAIN is
 * success: the caller must not block. */
static int nb_path_ok(const char *path)
{
#ifdef PF_INSTALLER_TEST
    /* Host tests must not open the host /dev/kmsg or a tty.
     * PF_NBWRITE_ANY=1 allows a regular file so a test can read it back.
     * The frame binary is built without this branch. */
    if (getenv("PF_NBWRITE_ANY") != NULL && strncmp(path, "/dev/", 5) != 0) {
        return 1;
    }
    return 0;
#else
    return strcmp(path, "/dev/kmsg") == 0 || strcmp(path, "/dev/ttyGS0") == 0;
#endif
}

static int nbwrite_fd(const char *path)
{
    int fd;
    char buf[512];
    ssize_t n;

    if (path == NULL || path[0] == '\0' || !nb_path_ok(path)) {
        return 0;
    }
    /* O_APPEND keeps a regular-file mirror from erasing earlier lines.
     * A tty or kmsg ignores the offset and still takes one message per write. */
    fd = open(path, O_WRONLY | O_NONBLOCK | O_NOCTTY | O_APPEND);
    if (fd < 0) {
        return 0;
    }
    /* u_serial close() waits GS_CLOSE_TIMEOUT (15 s) to drain when the
     * host is not reading. Skip the write unless DTR says the host has
     * the gadget open. An empty close is then short. */
    if (strcmp(path, "/dev/ttyGS0") == 0) {
        int m = 0;
        if (ioctl(fd, TIOCMGET, &m) != 0 || (m & TIOCM_DTR) == 0) {
            close(fd);
            return 0;
        }
    }
    for (;;) {
        n = read(STDIN_FILENO, buf, sizeof(buf));
        if (n == 0) {
            break;
        }
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        {
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = write(fd, buf + off, (size_t)(n - off));
                if (w < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    close(fd);
                    return 0;
                }
                off += w;
            }
        }
    }
    if (strcmp(path, "/dev/ttyGS0") == 0) {
        tcflush(fd, TCOFLUSH);
    }
    close(fd);
    return 0;
}

static int tmp_or_run_path(const char *path)
{
    if (path == NULL || path[0] != '/') {
        return 0;
    }
    if (strstr(path, "..") != NULL) {
        return 0;
    }
    if (strncmp(path, "/tmp/", 5) == 0 || strcmp(path, "/tmp") == 0) {
        return 1;
    }
    if (strncmp(path, "/run/", 5) == 0 || strcmp(path, "/run") == 0) {
        return 1;
    }
    return 0;
}

static int write_dump(const char *path, const char *text)
{
    FILE *fp;
    if (path == NULL || path[0] == 0) {
        fputs(text, stdout);
        return 0;
    }
#ifdef PF_TARGET_FRAME
    {
        int fd;
        struct stat st;
        // # mutation-anchor: dump-path-prefix
        if (!tmp_or_run_path(path)) {
            return -1;
        }
        // # mutation-anchor: dump-path-prefix-end
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd < 0) {
            return -1;
        }
        if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
            close(fd);
            return -1;
        }
        fp = fdopen(fd, "w");
        if (fp == NULL) {
            close(fd);
            return -1;
        }
        if (fputs(text, fp) < 0) {
            fclose(fp);
            return -1;
        }
        if (fclose(fp) != 0) {
            return -1;
        }
        return 0;
    }
#else
    fp = fopen(path, "w");
    if (fp == NULL) {
        return -1;
    }
    fputs(text, fp);
    fclose(fp);
    return 0;
#endif
}

static int parse_u64(const char *s, unsigned long long *out)
{
    char *end = NULL;
    unsigned long long v;
    if (s == NULL || s[0] < '0' || s[0] > '9') {
        return -1;
    }
    errno = 0;
    v = strtoull(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') {
        return -1;
    }
    *out = v;
    return 0;
}

#if !defined(PF_INSTALLER_TEST)
static void apply_check_status(const char *path, const char *raw_s, const char *gz_s)
{
    unsigned long long raw = 0;
    unsigned long long gz = 0;
    if (path == NULL || path[0] == 0) {
        pf_installer_set_check_status(NULL, 0, 0);
        return;
    }
    if (parse_u64(raw_s, &raw) != 0) {
        raw = 0;
    }
    if (parse_u64(gz_s, &gz) != 0) {
        gz = 0;
    }
    pf_installer_set_check_status(path, raw, gz);
}
#endif

static void usage(void)
{
    fprintf(stderr,
        "usage: pf1007-installer --nbwrite DEVICE\n"
        "       pf1007-installer --error CODE --what TEXT --why TEXT [--need TEXT] [--dump FILE]\n"
#ifdef PF_TARGET_FRAME
        "       pf1007-installer --consent --sha TEXT --size TEXT [--gz-size TEXT] --fw TEXT --question TEXT [--risk TEXT] [--dump FILE]\n"
#else
        "       pf1007-installer --consent --sha TEXT --size TEXT [--gz-size TEXT] --fw TEXT --question TEXT [--risk TEXT] [--dump FILE] [--decision VAL]\n"
#endif
        "       pf1007-installer --notnow [--dump FILE]\n"
        "       pf1007-installer --unavailable [--dump FILE]\n"
        "       pf1007-installer --progress STEP\n"
        "       pf1007-installer --checking PHASE PCT HINT [--dump FILE]\n"
#ifndef PF_TARGET_FRAME
        "       pf1007-installer --checking-est RAW [GZ]\n"
#endif
        "       pf1007-installer --done\n");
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
    const char *gz = NULL;
    const char *fw = NULL;
    const char *question = NULL;
    const char *risk = NULL;
    const char *dump = NULL;
#ifndef PF_TARGET_FRAME
    const char *decision = NULL;
    const char *env_dec;
#endif
    const char *step = NULL;
    const char *check_phase = NULL;
    const char *check_pct = NULL;
    const char *check_hint = NULL;
    const char *check_status = NULL;
    char text[8192];
    int i;
    PfQr qr;

    pf_ui_log_init();
#ifndef PF_TARGET_FRAME
    if (argc >= 3 && strcmp(argv[1], "--checking-est") == 0) {
        unsigned long long raw = 0;
        unsigned long long gz = 0;
        if (parse_u64(argv[2], &raw) != 0) {
            usage();
            return 2;
        }
        if (argc == 4) {
            if (parse_u64(argv[3], &gz) != 0) {
                usage();
                return 2;
            }
        } else if (argc != 3) {
            usage();
            return 2;
        }
        printf("%d\n", pf_copy_check_est_minutes(raw, gz));
        return 0;
    }
#endif
    if (argc >= 2 && strcmp(argv[1], "--nbwrite") == 0) {
        if (argc != 3) {
            usage();
            return 2;
        }
        return nbwrite_fd(argv[2]);
    }
    if (argc >= 2 && strcmp(argv[1], "--ui-events") == 0) {
#ifdef PF_INSTALLER_TEST
        return pf_ui_events_script();
#else
        usage();
        return 2;
#endif
    }
    if (argc >= 3 && strcmp(argv[1], "--ui-spam") == 0) {
#ifdef PF_INSTALLER_TEST
        {
            char *end = NULL;
            unsigned long n;
            int clicks_only = 0;

            errno = 0;
            n = strtoul(argv[2], &end, 10);
            if (errno != 0 || end == argv[2] || *end != '\0' || n > 100000ul) {
                usage();
                return 2;
            }
            if (argc >= 4 && strcmp(argv[3], "clicks") == 0) {
                clicks_only = 1;
            }
            return pf_ui_spam((int)n, clicks_only);
        }
#else
        usage();
        return 2;
#endif
    }

#ifndef PF_TARGET_FRAME
    env_dec = getenv("PF_INSTALLER_DECISION");
#endif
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
        } else if (strcmp(argv[i], "--progress") == 0 && i + 1 < argc) {
            mode = "progress";
            step = argv[++i];
        } else if (strcmp(argv[i], "--checking") == 0 && i + 3 < argc) {
            mode = "checking";
            check_phase = argv[++i];
            check_pct = argv[++i];
            check_hint = argv[++i];
        } else if (strcmp(argv[i], "--check-status") == 0 && i + 1 < argc) {
            check_status = argv[++i];
        } else if (strcmp(argv[i], "--done") == 0) {
            mode = "done";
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
        } else if (strcmp(argv[i], "--gz-size") == 0 && i + 1 < argc) {
            gz = argv[++i];
        } else if (strcmp(argv[i], "--fw") == 0 && i + 1 < argc) {
            fw = argv[++i];
        } else if (strcmp(argv[i], "--question") == 0 && i + 1 < argc) {
            question = argv[++i];
        } else if (strcmp(argv[i], "--risk") == 0 && i + 1 < argc) {
            risk = argv[++i];
        } else if (strcmp(argv[i], "--dump") == 0 && i + 1 < argc) {
            dump = argv[++i];
#ifndef PF_TARGET_FRAME
        } else if (strcmp(argv[i], "--decision") == 0 && i + 1 < argc) {
            decision = argv[++i];
#endif
        } else {
            usage();
            return 2;
        }
    }
    if (mode == NULL) {
        usage();
        return 2;
    }
    if (check_status != NULL && strcmp(mode, "consent") != 0) {
        usage();
        return 2;
    }
    if (check_status != NULL && !tmp_or_run_path(check_status)) {
        usage();
        return 2;
    }
    /* Progress and done paint once and leave. They do not encode a QR,
     * print DECISION, or write --dump. */
    if (strcmp(mode, "progress") == 0) {
        if (pf_copy_step_index(step) < 0 &&
            pf_copy_install_line(step, text, sizeof text) != 0) {
            usage();
            return 2;
        }
#if defined(PF_TARGET_FRAME)
        return pf_installer_run_progress(step);
#elif defined(PF_INSTALLER_TEST)
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_progress(step);
#endif
    }
    if (strcmp(mode, "checking") == 0) {
        char hintbuf[128];
        char *end = NULL;
        long pct;
        int phase_done;
        int show;
        if (check_phase == NULL || check_pct == NULL || check_hint == NULL) {
            usage();
            return 2;
        }
        if (strcmp(check_phase, "1") != 0 && strcmp(check_phase, "2") != 0
            && strcmp(check_phase, "done") != 0) {
            usage();
            return 2;
        }
        errno = 0;
        pct = strtol(check_pct, &end, 10);
        if (errno != 0 || end == check_pct || *end != '\0' || pct < 0 || pct > 100) {
            usage();
            return 2;
        }
        if (pf_copy_check_hint_text(hintbuf, sizeof hintbuf, check_hint) != 0) {
            usage();
            return 2;
        }
        phase_done = strcmp(check_phase, "done") == 0;
        show = pf_copy_check_show_pct(phase_done, (int)pct);
        if (pf_installer_checking_text(text, sizeof text, check_phase, show,
                check_hint) != 0) {
            usage();
            return 2;
        }
        if (write_dump(dump, text) != 0) {
            return 1;
        }
#if defined(PF_TARGET_FRAME)
        return pf_installer_run_checking(check_phase, show, check_hint);
#elif defined(PF_INSTALLER_TEST)
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_checking(check_phase, show, check_hint);
#endif
    }
    if (strcmp(mode, "done") == 0) {
#if defined(PF_TARGET_FRAME)
        return pf_installer_run_done();
#elif defined(PF_INSTALLER_TEST)
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_done();
#endif
    }
    if (strcmp(mode, "error") == 0) {
        char url[160];
        if (code == NULL) {
            usage();
            return 2;
        }
        pf_err_qr_url(url, sizeof url, code);
        if (pf_qr_encode(&qr, (const unsigned char *)url, strlen(url)) != 0) {
            fprintf(stderr, "qr encode failed\n");
            return 1;
        }
        pf_installer_error_text(text, sizeof(text), code, what, why, need);
        snprintf(text + strlen(text), sizeof(text) - strlen(text),
            "QR version %d size %d\n", qr.version, qr.size);
        if (write_dump(dump, text) != 0) {
            return 1;
        }
#if defined(PF_TARGET_FRAME)
        return pf_installer_run_error(code, what, why, need);
#elif defined(PF_INSTALLER_TEST)
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_error(code, what, why, need);
#endif
    }
    if (strcmp(mode, "consent") == 0) {
        pf_installer_consent1_text(text, sizeof(text), sha, size, gz, fw);
        pf_installer_consent2_text(text + strlen(text),
            sizeof(text) - strlen(text), question, risk);
        if (write_dump(dump, text) != 0) {
            return 1;
        }
#ifdef PF_TARGET_FRAME
        /* Touch UI only. No environment or argv decision override. */
        {
            char dbuf[32];
            const char *env_dec = NULL;

            // mutation-anchor: frame-no-env
            (void)env_dec;
            // mutation-anchor: frame-no-env-end
            dbuf[0] = 0;
            apply_check_status(check_status, size, gz);
            if (pf_installer_run_consent(sha, size, gz, fw, question, risk,
                    dbuf, sizeof(dbuf)) != 0) {
                return 1;
            }
            printf("DECISION %s\n", dbuf);
            return 0;
        }
#else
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
                char dbuf[32];
                dbuf[0] = 0;
                apply_check_status(check_status, size, gz);
                if (pf_installer_run_consent(sha, size, gz, fw, question, risk,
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
#endif
    }
    if (strcmp(mode, "notnow") == 0) {
        pf_installer_notnow_text(text, sizeof(text));
        if (write_dump(dump, text) != 0) {
            return 1;
        }
#if defined(PF_TARGET_FRAME)
        return pf_installer_run_notnow();
#elif defined(PF_INSTALLER_TEST)
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_notnow();
#endif
    }
    if (strcmp(mode, "unavailable") == 0) {
        pf_installer_unavailable_text(text, sizeof(text));
        if (write_dump(dump, text) != 0) {
            return 1;
        }
#if defined(PF_TARGET_FRAME)
        return pf_installer_run_unavailable();
#elif defined(PF_INSTALLER_TEST)
        return 0;
#else
        if (getenv("PF_INSTALLER_TEST")) {
            return 0;
        }
        return pf_installer_run_unavailable();
#endif
    }
    usage();
    return 2;
}
