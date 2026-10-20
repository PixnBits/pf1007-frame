#define _GNU_SOURCE
#include "prescale_run.h"

#include "prescale.h"
#include "worker.h"

#include <errno.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { PF_PRESCALE_TIMEOUT_MS = 60000, PF_PRESCALE_NICE = 10 };
enum { PF_PRESCALE_MEM = 128 * 1024 * 1024 };

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int heic_name(const char *path) {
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

int pf_prescale_apply_limits(uint64_t mem_bytes, int ui_cpu, int nice_val) {
    int rc = 0;
    if (mem_bytes > 0) {
        struct rlimit rl;
        rl.rlim_cur = (rlim_t)mem_bytes;
        rl.rlim_max = (rlim_t)mem_bytes;
        if (setrlimit(RLIMIT_AS, &rl) != 0) rc = -1;
    }
    if (nice_val > 0 && setpriority(PRIO_PROCESS, 0, nice_val) != 0) rc = -1;
    if (ui_cpu >= 0) {
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        cpu_set_t set;
        int i, nset = 0;
        if (ncpu > 1 && ui_cpu < ncpu) {
            CPU_ZERO(&set);
            for (i = 0; i < (int)ncpu; i++) {
                if (i == ui_cpu) continue;
                CPU_SET(i, &set);
                nset++;
            }
            if (nset > 0 && sched_setaffinity(0, sizeof set, &set) != 0) rc = -1;
        }
    }
    return rc;
}

int pf_prescale_job(const pf_prescale_job_t *job, pf_prescale_job_result_t *out) {
    const char *bin;
    int timeout;
    uint64_t mem;
    int nice_val;
    int ui;
    pid_t pid;
    int64_t start;
    if (!job || !out) return -1;
    memset(out, 0, sizeof *out);
    out->exit_code = -1;
    if (job->src && heic_name(job->src)) {
        out->unsupported = 1;
        out->failed = 0;
        out->exit_code = 2;
        return 0;
    }
    bin = (job->bin && job->bin[0]) ? job->bin : "/usr/bin/pf1007-prescale";
    timeout = job->timeout_ms > 0 ? job->timeout_ms : PF_PRESCALE_TIMEOUT_MS;
    mem = job->mem_bytes ? job->mem_bytes : (uint64_t)PF_PRESCALE_MEM;
    nice_val = job->nice_val > 0 ? job->nice_val : PF_PRESCALE_NICE;
    ui = job->ui_cpu >= 0 ? job->ui_cpu : pf_worker_ui_cpu();
    pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        pf_prescale_apply_limits(mem, ui, nice_val);
        if (job->stem && job->stem[0])
            execl(bin, bin, "--file", job->src ? job->src : "", job->out_dir ? job->out_dir : "",
                  job->stem, job->album ? job->album : "", (char *)NULL);
        else if (job->arg && job->arg[0])
            execl(bin, bin, job->arg, (char *)NULL);
        else
            execl(bin, bin, (char *)NULL);
        _exit(127);
    }
    start = mono_ms();
    for (;;) {
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            out->timed_out = 0;
            if (WIFEXITED(st)) out->exit_code = WEXITSTATUS(st);
            else out->exit_code = 128;
            out->failed = out->exit_code != 0;
            break;
        }
        if (r < 0 && errno != EINTR) {
            out->failed = 1;
            break;
        }
        if (mono_ms() - start >= timeout) {
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
            out->timed_out = 1;
            out->failed = 1;
            out->exit_code = -1;
            break;
        }
        poll(NULL, 0, 20);
    }
    if (out->failed && !out->unsupported && job->out_dir && job->out_dir[0] && job->stem &&
        job->stem[0])
        pf_prescale_mark_failed(job->out_dir, job->stem, job->src ? job->src : job->stem);
    return 0;
}
