#include "backend.h"
#include "dev_hook.h"
#include "flow_parse.h"
#include "flow_run.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static flow_t g_flows[FLOW_MAX];
static char g_known[28][8];
static int g_known_n;

static int known_has(const char *id) {
    int i;
    for (i = 0; i < g_known_n; i++) {
        if (strcmp(g_known[i], id) == 0) return 1;
    }
    return 0;
}

static int load_known(void) {
    char err[200];
    int n = flow_known_load("tests/flows/known-failing.txt", g_known, 28, err, sizeof err,
                            g_flows, FLOW_COUNT);
    if (n < 0) {
        fprintf(stderr, "known-failing: %s\n", err[0] ? err : "rejected");
        return -1;
    }
    g_known_n = n;
    return 0;
}

static int parse_flows(void) {
    int n = flow_parse("docs/flows/FLOWS.md", g_flows, FLOW_MAX);
    if (n != FLOW_COUNT) {
        fprintf(stderr, "flow parse: %d\n", n);
        return -1;
    }
    return n;
}

static const flow_t *find_flow(const char *id) {
    int i;
    for (i = 0; i < FLOW_COUNT; i++) {
        if (strcmp(g_flows[i].id, id) == 0) return &g_flows[i];
    }
    return NULL;
}

static int child_main(const char *id, int branch) {
    const flow_t *f;
    char why[240];
    int rc;
    if (parse_flows() != FLOW_COUNT) return 1;
    f = find_flow(id);
    if (!f) {
        printf("%s fail unknown flow\n", id);
        return 1;
    }
    why[0] = 0;
    rc = flow_run_one(f, branch, why, sizeof why);
    if (rc == 0) printf("%s pass\n", f->id);
    else if (rc == 2) printf("%s pending %s\n", f->id, why[0] ? why : "pending");
    else printf("%s fail %s\n", f->id, why[0] ? why : "failed");
    fflush(stdout);
    return rc == 0 ? 0 : (rc == 2 ? 2 : 1);
}

static int read_result(int fd, char *dst, size_t cap) {
    char buf[4096];
    size_t len = 0;
    char *p;
    char *hit = NULL;
    for (;;) {
        char tmp[1024];
        ssize_t n = read(fd, tmp, sizeof tmp);
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if ((size_t)n >= sizeof buf) {
            memcpy(buf, tmp + (size_t)n - (sizeof buf - 1), sizeof buf - 1);
            len = sizeof buf - 1;
        } else if (len + (size_t)n >= sizeof buf) {
            size_t drop = len + (size_t)n - (sizeof buf - 1);
            memmove(buf, buf + drop, len - drop);
            len -= drop;
            memcpy(buf + len, tmp, (size_t)n);
            len += (size_t)n;
        } else {
            memcpy(buf + len, tmp, (size_t)n);
            len += (size_t)n;
        }
    }
    buf[len] = 0;
    p = buf;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        if (strstr(p, " pass") || strstr(p, " pending") || strstr(p, " fail")) hit = p;
        if (!nl) break;
        p = nl + 1;
    }
    if (!hit) return -1;
    snprintf(dst, cap, "%s", hit);
    return 0;
}

static int run_branch(const char *id, int branch, char *line, size_t cap) {
    int sp[2];
    int lfd;
    int st = 0;
    pid_t pid;
    char bbuf[16];
    char logpath[80];
    char exe[4096];
    if (pipe(sp) != 0) {
        snprintf(line, cap, "%s fail pipe", id);
        return 2;
    }
    snprintf(logpath, sizeof logpath, "out/flow-logs/%s.%d", id, branch);
    lfd = open(logpath, O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0644);
    pid = fork();
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        if (lfd >= 0) close(lfd);
        snprintf(line, cap, "%s fail fork", id);
        return 2;
    }
    if (pid == 0) {
        ssize_t n;
        if (lfd >= 0) {
            dup2(lfd, STDERR_FILENO);
            close(lfd);
        }
        dup2(sp[1], STDOUT_FILENO);
        close(sp[0]);
        close(sp[1]);
        n = readlink("/proc/self/exe", exe, sizeof exe - 1);
        if (n < 0) _exit(127);
        exe[n] = 0;
        snprintf(bbuf, sizeof bbuf, "%d", branch);
        execl(exe, "pf1007-flow", "--flow", id, "--branch", bbuf, (char *)NULL);
        _exit(127);
    }
    if (lfd >= 0) close(lfd);
    close(sp[1]);
    if (read_result(sp[0], line, cap) != 0) snprintf(line, cap, "%s fail no result", id);
    close(sp[0]);
    if (waitpid(pid, &st, 0) != pid) {
        snprintf(line, cap, "%s fail wait", id);
        return 2;
    }
    if (!WIFEXITED(st) || (WEXITSTATUS(st) != 0 && WEXITSTATUS(st) != 2)) {
        if (!strstr(line, " fail")) snprintf(line, cap, "%s fail status", id);
        return 2;
    }
    if (WEXITSTATUS(st) == 2) {
        if (!strstr(line, " pending")) snprintf(line, cap, "%s pending", id);
        return 1;
    }
    return 0;
}

static int run_other_ui(void) {
    char exe[4096];
    ssize_t n;
    pid_t pid;
    int st;
    n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0 || n >= (ssize_t)sizeof exe) {
        fprintf(stderr, "other-network ui: exe\n");
        return -1;
    }
    exe[n] = 0;
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl(exe, exe, "--other-network-ui", (char *)NULL);
        _exit(127);
    }
    if (waitpid(pid, &st, 0) < 0) return -1;
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "other-network ui child failed\n");
        return -1;
    }
    return 0;
}

static int run_saved_ui(void) {
    char exe[4096];
    ssize_t n;
    pid_t pid;
    int st;
    n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0 || n >= (ssize_t)sizeof exe) {
        fprintf(stderr, "saved-tap ui: exe\n");
        return -1;
    }
    exe[n] = 0;
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl(exe, exe, "--saved-tap-ui", (char *)NULL);
        _exit(127);
    }
    if (waitpid(pid, &st, 0) < 0) return -1;
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "saved-tap ui child failed\n");
        return -1;
    }
    return 0;
}

static int run_stale_ui(void) {
    char exe[4096];
    ssize_t n;
    pid_t pid;
    int st;
    n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n < 0 || n >= (ssize_t)sizeof exe) {
        fprintf(stderr, "stale-key ui: exe\n");
        return -1;
    }
    exe[n] = 0;
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl(exe, exe, "--stale-key-ui", (char *)NULL);
        _exit(127);
    }
    if (waitpid(pid, &st, 0) < 0) return -1;
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "stale-key ui child failed\n");
        return -1;
    }
    return 0;
}

/* Proves fault clear drops a committed fake link and a not-yet-ready join. */
static int flow_wifi_fake_reset_check(void) {
    char reply[32];
    be_status_t st = BE_ERR;
    if (pf_dev_hook_exec("fault wifi connect ok", reply, sizeof reply) != 0 ||
        strcmp(reply, "ok") != 0) {
        fprintf(stderr, "wifi fake reset: arm failed\n");
        return -1;
    }
    if (be_wifi_connect("NETGEAR-42", "example-pass-123") != BE_OK) {
        fprintf(stderr, "wifi fake reset: connect failed\n");
        return -1;
    }
    be_wifi_pump(1000);
    if (!be_wifi_link_up()) {
        fprintf(stderr, "wifi fake reset: link did not come up\n");
        return -1;
    }
    if (pf_dev_hook_exec("fault clear", reply, sizeof reply) != 0 ||
        be_wifi_link_up() || be_wifi_connect_take(&st) != 0) {
        fprintf(stderr, "wifi fake reset: state survived clear\n");
        return -1;
    }
    if (pf_dev_hook_exec("fault wifi connect ok", reply, sizeof reply) != 0 ||
        be_wifi_connect("NETGEAR-42", "example-pass-123") != BE_OK) {
        fprintf(stderr, "wifi fake reset: second arm failed\n");
        return -1;
    }
    be_wifi_pump(100);
    if (pf_dev_hook_exec("fault clear", reply, sizeof reply) != 0) {
        fprintf(stderr, "wifi fake reset: second clear failed\n");
        return -1;
    }
    be_wifi_pump(10000);
    if (be_wifi_link_up() || be_wifi_connect_take(&st) != 0) {
        fprintf(stderr, "wifi fake reset: pending survived clear\n");
        return -1;
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *id = NULL;
    int branch = 0;
    int i;
    int npass = 0, npend = 0, nfail = 0;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--other-network-ui") == 0) {
            char why[240];
            if (flow_other_network_ui(why, sizeof why) != 0) {
                fprintf(stderr, "other-network ui fail %s\n", why);
                printf("other-network ui fail %s\n", why);
                return 1;
            }
            printf("other-network ui pass\n");
            return 0;
        }
        if (strcmp(argv[i], "--saved-tap-ui") == 0) {
            char why[240];
            if (flow_saved_tap_ui(why, sizeof why) != 0) {
                fprintf(stderr, "saved-tap ui fail %s\n", why);
                printf("saved-tap ui fail %s\n", why);
                return 1;
            }
            printf("saved-tap ui pass\n");
            return 0;
        }
        if (strcmp(argv[i], "--stale-key-ui") == 0) {
            char why[240];
            if (flow_stale_key_ui(why, sizeof why) != 0) {
                fprintf(stderr, "stale-key ui fail %s\n", why);
                printf("stale-key ui fail %s\n", why);
                return 1;
            }
            printf("stale-key ui pass\n");
            return 0;
        }
        if (strcmp(argv[i], "--flow") == 0 && i + 1 < argc) id = argv[++i];
        else if (strcmp(argv[i], "--branch") == 0 && i + 1 < argc) branch = atoi(argv[++i]);
    }
    if (flow_wifi_fake_reset_check() != 0) return 1;
    /* --flow children must not repeat this. The UI test is its own exec. */
    if (!id && run_saved_ui() != 0) return 1;
    if (!id && run_stale_ui() != 0) return 1;
    if (!id && run_other_ui() != 0) return 1;
    if (id) return child_main(id, branch);
    if (parse_flows() != FLOW_COUNT) return 1;
    if (load_known() != 0) return 1;
    mkdir("out", 0755);
    mkdir("out/flow-logs", 0755);
    {
        int nknown = 0, nunexpected = 0;
        for (i = 0; i < FLOW_COUNT; i++) {
            int nb = flow_branch_count(&g_flows[i]);
            int b;
            int worst = 0;
            int listed = known_has(g_flows[i].id);
            char shown[300];
            char reason[240];
            snprintf(shown, sizeof shown, "%s pass", g_flows[i].id);
            reason[0] = 0;
            for (b = 0; b < nb; b++) {
                char line[300];
                int rank = run_branch(g_flows[i].id, b, line, sizeof line);
                if (rank >= worst) {
                    const char *sp;
                    worst = rank;
                    snprintf(shown, sizeof shown, "%s", line);
                    reason[0] = 0;
                    sp = strchr(line, ' ');
                    if (sp && sp[1]) {
                        const char *rest = sp + 1;
                        if (strncmp(rest, "pass", 4) == 0) rest += 4;
                        else if (strncmp(rest, "pending", 7) == 0) rest += 7;
                        else if (strncmp(rest, "fail", 4) == 0) rest += 4;
                        while (*rest == ' ') rest++;
                        snprintf(reason, sizeof reason, "%s", rest);
                    }
                }
            }
            /* Listed + pending stays pending. A listed pass is not silent. */
            if (listed && worst == 0) {
                char banner[200];
                snprintf(banner, sizeof banner,
                         "!!! KNOWN-FAILING FLOW NOW PASSES: %s -- remove it from tests/flows/known-failing.txt !!!",
                         g_flows[i].id);
                fprintf(stderr, "%s\n", banner);
                printf("%s\n", banner);
                if (reason[0]) printf("%s unexpected-pass %s\n", g_flows[i].id, reason);
                else printf("%s unexpected-pass\n", g_flows[i].id);
                nunexpected++;
            } else if (listed && worst >= 2) {
                if (reason[0]) printf("%s known-failing %s\n", g_flows[i].id, reason);
                else printf("%s known-failing\n", g_flows[i].id);
                nknown++;
            } else if (worst >= 2) {
                printf("%s\n", shown);
                nfail++;
            } else if (worst == 1) {
                printf("%s\n", shown);
                npend++;
            } else {
                printf("%s\n", shown);
                npass++;
            }
            fflush(stdout);
        }
        printf("flows: %d pass, %d pending, %d known-failing, %d unexpected-pass, %d fail\n",
               npass, npend, nknown, nunexpected, nfail);
        if (npass + npend + nknown + nunexpected + nfail != FLOW_COUNT) {
            fprintf(stderr, "flow summary does not add up to %d\n", FLOW_COUNT);
            return 1;
        }
        return nfail ? 1 : 0;
    }
}
