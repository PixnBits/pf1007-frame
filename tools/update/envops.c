#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "envops.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Fixed absolute tools. No shell, and the child does not inherit environ. */
#define PF_UPD_FW_PRINT "/usr/sbin/fw_printenv"
#define PF_UPD_FW_SET "/usr/sbin/fw_setenv"

static int64_t mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static int name_ok(const char *name) {
    if (!name) return 0;
    return strcmp(name, "boot_slot") == 0 || strcmp(name, "bootcount") == 0 ||
           strcmp(name, "upgrade_available") == 0;
}

static int digits_ok(const char *s) {
    size_t i, n;
    if (!s || !s[0]) return 0;
    n = strlen(s);
    if (n > 16) return 0;
    for (i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
    }
    return 1;
}

static int slot_ok(const char *s) {
    return s && s[0] && !s[1] && (s[0] == 'a' || s[0] == 'b');
}

/* Run argv (absolute, no shell). stdin_buf is optional. stdout is captured
   up to cap-1 and always drained so the child cannot block. 0 and *out_n
   set, or -1. The deadline is 5s, then SIGKILL. */
static int run_tool(char *const argv[], const char *stdin_buf, size_t stdin_n, char *stdout_buf,
                    size_t stdout_cap, size_t *out_n) {
    int in_p[2] = {-1, -1};
    int out_p[2] = {-1, -1};
    int devnull = -1;
    pid_t pid;
    int status = 0;
    int eof = 0, overflow = 0;
    int64_t deadline;
    size_t in_off = 0, got = 0;
    char junk[256];
    char *envp[] = {"PATH=/usr/sbin:/usr/bin:/bin", "LC_ALL=C", NULL};
    if (out_n) *out_n = 0;
    if (!argv || !argv[0] || !stdout_buf || stdout_cap < 2) return -1;
    stdout_buf[0] = 0;
    if (stdin_buf && pipe2(in_p, O_CLOEXEC) != 0) return -1;
    if (pipe2(out_p, O_CLOEXEC) != 0) {
        if (in_p[0] >= 0) close(in_p[0]);
        if (in_p[1] >= 0) close(in_p[1]);
        return -1;
    }
    pid = fork();
    if (pid < 0) {
        if (in_p[0] >= 0) close(in_p[0]);
        if (in_p[1] >= 0) close(in_p[1]);
        close(out_p[0]);
        close(out_p[1]);
        return -1;
    }
    if (pid == 0) {
        if (stdin_buf) {
            if (dup2(in_p[0], STDIN_FILENO) < 0) _exit(127);
        } else {
            devnull = open("/dev/null", O_RDONLY | O_CLOEXEC);
            if (devnull < 0 || dup2(devnull, STDIN_FILENO) < 0) _exit(127);
        }
        if (dup2(out_p[1], STDOUT_FILENO) < 0) _exit(127);
        devnull = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull < 0 || dup2(devnull, STDERR_FILENO) < 0) _exit(127);
        execve(argv[0], argv, envp);
        _exit(127);
    }
    if (in_p[0] >= 0) close(in_p[0]);
    close(out_p[1]);
    if (!stdin_buf && in_p[1] >= 0) {
        close(in_p[1]);
        in_p[1] = -1;
    }
    deadline = mono_ms() + 5000;
    while (!eof) {
        struct pollfd fds[2];
        int nf = 0, ix_in = -1, ix_out = -1;
        int64_t now = mono_ms();
        int wait, pr;
        if (now >= deadline) break;
        wait = (int)(deadline - now);
        if (wait > 200) wait = 200;
        if (in_p[1] >= 0) {
            fds[nf].fd = in_p[1];
            fds[nf].events = POLLOUT;
            ix_in = nf++;
        }
        fds[nf].fd = out_p[0];
        fds[nf].events = POLLIN;
        ix_out = nf++;
        pr = poll(fds, (nfds_t)nf, wait);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ix_in >= 0 && (fds[ix_in].revents & (POLLOUT | POLLERR | POLLHUP))) {
            if (in_off >= stdin_n) {
                close(in_p[1]);
                in_p[1] = -1;
            } else {
                ssize_t w = write(in_p[1], stdin_buf + in_off, stdin_n - in_off);
                if (w < 0) {
                    if (errno == EINTR) continue;
                    close(in_p[1]);
                    in_p[1] = -1;
                } else {
                    in_off += (size_t)w;
                    if (in_off >= stdin_n) {
                        close(in_p[1]);
                        in_p[1] = -1;
                    }
                }
            }
        }
        if (fds[ix_out].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r;
            if (got + 1 < stdout_cap) {
                r = read(out_p[0], stdout_buf + got, stdout_cap - 1 - got);
            } else {
                r = read(out_p[0], junk, sizeof junk);
                if (r > 0) overflow = 1;
            }
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) eof = 1;
            else if (got + 1 < stdout_cap) got += (size_t)r;
        }
    }
    if (in_p[1] >= 0) close(in_p[1]);
    stdout_buf[got] = 0;
    if (out_n) *out_n = got;
    close(out_p[0]);
    if (!eof || mono_ms() >= deadline) kill(pid, SIGKILL);
    for (;;) {
        pid_t w = waitpid(pid, &status, 0);
        if (w == pid) break;
        if (w < 0 && errno == EINTR) continue;
        return -1;
    }
    if (overflow) return -1;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return -1;
    return 0;
}

int pf_upd_env_get(const char *name, char *buf, size_t n) {
    char raw[128];
    char name_buf[32];
    size_t got = 0, len;
    char *argv[4];
    if (!name_ok(name) || !buf || n < 2) return -1;
    if (strlen(name) >= sizeof name_buf) return -1;
    memcpy(name_buf, name, strlen(name) + 1);
    argv[0] = (char *)PF_UPD_FW_PRINT;
    argv[1] = (char *)"-n";
    argv[2] = name_buf;
    argv[3] = NULL;
    if (run_tool(argv, NULL, 0, raw, sizeof raw, &got) != 0) return -1;
    if (got > 0 && raw[got - 1] == '\n') {
        got--;
        raw[got] = 0;
    }
    if (got == 0 || memchr(raw, '\n', got) || memchr(raw, '\0', got)) return -1;
    len = got;
    if (len + 1 > n) return -1;
    memcpy(buf, raw, len + 1);
    return 0;
}

int pf_upd_env_set3(const char *boot_slot, const char *bootcount, const char *upgrade_available) {
    char script[128];
    char sink[32];
    int n;
    size_t got = 0;
    char *argv[4];
    if (!slot_ok(boot_slot) || !digits_ok(bootcount) || !digits_ok(upgrade_available)) return -1;
    if (strcmp(upgrade_available, "0") != 0 && strcmp(upgrade_available, "1") != 0) return -1;
    n = snprintf(script, sizeof script, "boot_slot %s\nbootcount %s\nupgrade_available %s\n", boot_slot,
                 bootcount, upgrade_available);
    if (n < 0 || (size_t)n >= sizeof script) return -1;
    argv[0] = (char *)PF_UPD_FW_SET;
    argv[1] = (char *)"-s";
    argv[2] = (char *)"-";
    argv[3] = NULL;
    if (run_tool(argv, script, (size_t)n, sink, sizeof sink, &got) != 0) return -1;
    return 0;
}

static int real_get(void *ctx, const char *name, char *buf, size_t n) {
    (void)ctx;
    return pf_upd_env_get(name, buf, n);
}

static int real_set3(void *ctx, const char *boot_slot, const char *bootcount,
                     const char *upgrade_available) {
    (void)ctx;
    return pf_upd_env_set3(boot_slot, bootcount, upgrade_available);
}

void pf_upd_env_real(pf_upd_env_ops *ops) {
    if (!ops) return;
    ops->get = real_get;
    ops->set3 = real_set3;
    ops->ctx = NULL;
}
