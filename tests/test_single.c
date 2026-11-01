#define _GNU_SOURCE
#include "ready.h"
#include "single.h"
#include "supervise.h"
#include "worker.h"
#include "tmp_sweep.h"
#include "fbdev_test.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int *g_n;
static int *g_fail;

#define CHECK(cond) do { \
    (*g_n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*g_fail)++; \
    } \
} while (0)

static int64_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static void reap(pid_t pid) {
    int st;
    if (pid <= 0) return;
    kill(pid, SIGKILL);
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
}

static int read_fd(int fd, char *buf, size_t n) {
    size_t off = 0;
    if (!buf || n == 0) return -1;
    while (off + 1 < n) {
        ssize_t r = read(fd, buf + off, n - 1 - off);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        off += (size_t)r;
    }
    buf[off] = 0;
    return (int)off;
}

static int wait_byte(int fd, int ms) {
    struct pollfd pfd;
    char b = 0;
    int pr;
    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    pr = poll(&pfd, 1, ms);
    if (pr != 1) return -1;
    if (read(fd, &b, 1) != 1) return -1;
    return b == '1' ? 0 : -1;
}

static void empty_dir(const char *dir) {
    DIR *d;
    struct dirent *de;
    d = opendir(dir);
    if (!d) return;
    while ((de = readdir(d)) != NULL) {
        char path[512];
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        snprintf(path, sizeof path, "%s/%s", dir, de->d_name);
        unlink(path);
    }
    closedir(d);
    rmdir(dir);
}

static int make_dir(char *dir, size_t n) {
    int w = snprintf(dir, n, "%s/ui-lock-XXXXXX", pf_tmp_root());
    if (w < 0 || (size_t)w >= n) return -1;
    if (!mkdtemp(dir)) return -1;
    return 0;
}

/* Ready dir stays on dir. The lock file is dir/ui.lock via the test override. */
static int arm_lock(const char *dir) {
    char path[640];
    int w;
    pf_ready_set_dir(dir);
    w = snprintf(path, sizeof path, "%s/ui.lock", dir);
    if (w < 0 || (size_t)w >= sizeof path) return -1;
    pf_single_test_set_lock_path(path);
    return 0;
}

static void hold_forever(const char *dir, int wfd) {
    char b = '1';
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    pf_single_test_reset();
    if (arm_lock(dir) != 0) _exit(2);
    if (pf_single_acquire() != 0) _exit(2);
    if (write(wfd, &b, 1) != 1) _exit(3);
    for (;;) pause();
}

static pid_t spawn_hold(const char *dir) {
    int sp[2];
    pid_t pid;
    if (pipe(sp) != 0) return -1;
    pid = fork();
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        return -1;
    }
    if (pid == 0) {
        close(sp[0]);
        hold_forever(dir, sp[1]);
        _exit(2);
    }
    close(sp[1]);
    if (wait_byte(sp[0], 2000) != 0) {
        close(sp[0]);
        reap(pid);
        return -1;
    }
    close(sp[0]);
    return pid;
}

static int one_line(const char *err, const char *want) {
    size_t n;
    if (!err || !want) return 0;
    n = strlen(want);
    if (strncmp(err, want, n) != 0) return 0;
    return err[n] == '\n' && err[n + 1] == 0;
}

static int read_text(const char *path, char *buf, size_t n) {
    int fd;
    int k;
    if (!buf || n == 0) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    k = read_fd(fd, buf, n);
    close(fd);
    return k;
}

/* Child holds the lock. A second process is refused after the short wait. */
static void single_second_refused(const char *dir) {
    char err[256];
    char lock[512];
    int sp[2];
    pid_t holder;
    pid_t pid;
    int st = 0;
    int64_t t0;
    int64_t t1;
    const char *line = pf_exit_line(PF_EXIT_RUNNING);

    pf_single_test_reset();
    CHECK(arm_lock(dir) == 0);
    holder = spawn_hold(dir);
    CHECK(holder > 0);
    if (holder <= 0) return;

    CHECK(pipe(sp) == 0);
    t0 = mono_ms();
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        int c;
        if (dup2(sp[1], STDERR_FILENO) < 0) _exit(127);
        close(sp[0]);
        close(sp[1]);
        if (arm_lock(dir) != 0) _exit(2);
        pf_single_test_release();
        pf_single_test_set_wait_ms(250);
        c = pf_single_acquire();
        fflush(stderr);
        _exit(c);
    }
    close(sp[1]);
    if (pid > 0) {
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
        }
    }
    t1 = mono_ms();
    err[0] = 0;
    if (sp[0] >= 0) {
        read_fd(sp[0], err, sizeof err);
        close(sp[0]);
    }
    CHECK(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == PF_EXIT_RUNNING);
    CHECK(one_line(err, line));
    CHECK(t1 - t0 >= 200);
    CHECK(t1 - t0 < 5000);
    snprintf(lock, sizeof lock, "%s/ui.lock", dir);
    {
        char body[64];
        CHECK(read_text(lock, body, sizeof body) > 0);
        CHECK(strstr(body, "pid=") == body);
    }
    reap(holder);
    pf_single_test_reset();
}

/* SIGKILL drops the kernel lock. The next acquire rewrites the pid. */
static void single_after_kill(const char *dir) {
    char lock[512];
    char body[64];
    char mine[64];
    pid_t holder;
    int rc;
    struct stat st;

    pf_single_test_reset();
    CHECK(arm_lock(dir) == 0);
    holder = spawn_hold(dir);
    CHECK(holder > 0);
    if (holder <= 0) return;
    snprintf(lock, sizeof lock, "%s/ui.lock", dir);
    CHECK(read_text(lock, body, sizeof body) > 0);
    snprintf(mine, sizeof mine, "pid=%ld\n", (long)holder);
    CHECK(strcmp(body, mine) == 0);
    kill(holder, SIGKILL);
    while (waitpid(holder, &rc, 0) < 0 && errno == EINTR) {
    }
    CHECK(WIFSIGNALED(rc) && WTERMSIG(rc) == SIGKILL);
    rc = pf_single_acquire();
    CHECK(rc == 0);
    CHECK(read_text(lock, body, sizeof body) > 0);
    snprintf(mine, sizeof mine, "pid=%ld\n", (long)getpid());
    CHECK(strcmp(body, mine) == 0);
    CHECK(stat(lock, &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
    pf_single_test_reset();
}

static int64_t g_child_mono;

static int64_t child_mono(void) {
    return __atomic_load_n(&g_child_mono, __ATOMIC_SEQ_CST);
}

/* Watchdog _exit releases the lock while the replacement is still retrying. */
static void hung_child(const char *dir, int ready_fd) {
    pf_supervise_t *s;
    char b = '1';
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    pf_single_test_reset();
    if (arm_lock(dir) != 0) _exit(2);
    if (pf_single_acquire() != 0) _exit(2);
    s = pf_supervise_new();
    if (!s) _exit(3);
    if (pf_supervise_pump(s, 0, 0, 1) != 0) _exit(4);
    __atomic_store_n(&g_child_mono, (int64_t)0, __ATOMIC_SEQ_CST);
    pf_supervise_test_set_mono(child_mono);
    if (pf_supervise_start(s) != 0) _exit(5);
    if (write(ready_fd, &b, 1) != 1) _exit(6);
    usleep(150000);
    __atomic_store_n(&g_child_mono, (int64_t)10001, __ATOMIC_SEQ_CST);
    for (;;) pause();
}

static void single_hung_supervisor(const char *dir) {
    int sp[2];
    int ep[2];
    pid_t pid;
    int st = 0;
    int rc;
    char err[256];
    char lock[512];
    char body[64];
    char mine[64];

    pf_single_test_reset();
    pf_supervise_test_reset();
    pf_worker_test_wedge(0);
    pf_worker_test_set_live(0, 0);
    CHECK(arm_lock(dir) == 0);
    CHECK(pipe(sp) == 0);
    CHECK(pipe(ep) == 0);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        close(sp[0]);
        close(ep[0]);
        if (dup2(ep[1], STDERR_FILENO) < 0) _exit(127);
        close(ep[1]);
        hung_child(dir, sp[1]);
        _exit(2);
    }
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        close(ep[0]);
        close(ep[1]);
        return;
    }
    close(sp[1]);
    close(ep[1]);
    CHECK(wait_byte(sp[0], 2000) == 0);
    close(sp[0]);
    pf_single_test_set_wait_ms(2000);
    rc = pf_single_acquire();
    kill(pid, SIGKILL);
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
    }
    err[0] = 0;
    read_fd(ep[0], err, sizeof err);
    close(ep[0]);
    CHECK(rc == 0);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == PF_EXIT_FATAL);
    CHECK(strstr(err, "pf1007: main loop heartbeat stale\n") != NULL);
    snprintf(lock, sizeof lock, "%s/ui.lock", dir);
    CHECK(read_text(lock, body, sizeof body) > 0);
    snprintf(mine, sizeof mine, "pid=%ld\n", (long)getpid());
    CHECK(strcmp(body, mine) == 0);
    pf_single_test_reset();
    pf_supervise_test_reset();
    pf_supervise_clear_files();
}

/* A leftover file with a dead pid and no holder does not block. */
static void single_stale_file(const char *dir) {
    char lock[512];
    char body[64];
    char mine[64];
    pid_t pid;
    int st = 0;
    int fd;
    int rc;
    mode_t old;
    struct stat sb;

    pf_single_test_reset();
    CHECK(arm_lock(dir) == 0);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) _exit(0);
    if (pid > 0) {
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
        }
    }
    CHECK(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    snprintf(lock, sizeof lock, "%s/ui.lock", dir);
    snprintf(body, sizeof body, "pid=%ld\n", (long)pid);
    fd = open(lock, O_CREAT | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0644);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, body, strlen(body)) == (ssize_t)strlen(body));
        close(fd);
    }
    old = umask(077);
    rc = pf_single_acquire();
    umask(old);
    CHECK(rc == 0);
    CHECK(read_text(lock, body, sizeof body) > 0);
    snprintf(mine, sizeof mine, "pid=%ld\n", (long)getpid());
    CHECK(strcmp(body, mine) == 0);
    CHECK(stat(lock, &sb) == 0);
    CHECK((sb.st_mode & 0777) == 0600);
    pf_single_test_reset();
}

/* A symlink is refused and its target is not written. */
static void single_symlink(const char *dir) {
    char lock[512];
    char target[512];
    char err[256];
    char before[64];
    char after[64];
    int sp[2];
    int fd;
    int saved;
    int rc;
    struct stat st_before;
    struct stat st_link;
    const char *mark = "untouched-marker\n";

    pf_single_test_reset();
    CHECK(arm_lock(dir) == 0);
    snprintf(target, sizeof target, "%s/lock-target", dir);
    snprintf(lock, sizeof lock, "%s/ui.lock", dir);
    fd = open(target, O_CREAT | O_WRONLY | O_CLOEXEC | O_NOFOLLOW, 0600);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(write(fd, mark, strlen(mark)) == (ssize_t)strlen(mark));
        close(fd);
    }
    CHECK(symlink(target, lock) == 0);
    CHECK(lstat(lock, &st_link) == 0 && S_ISLNK(st_link.st_mode));
    CHECK(stat(target, &st_before) == 0);
    CHECK(read_text(target, before, sizeof before) > 0);
    CHECK(strcmp(before, mark) == 0);

    CHECK(pipe(sp) == 0);
    fflush(stderr);
    saved = dup(STDERR_FILENO);
    CHECK(saved >= 0);
    if (saved >= 0) dup2(sp[1], STDERR_FILENO);
    close(sp[1]);
    pf_single_test_set_wait_ms(200);
    rc = pf_single_acquire();
    fflush(stderr);
    if (saved >= 0) {
        dup2(saved, STDERR_FILENO);
        close(saved);
    }
    err[0] = 0;
    read_fd(sp[0], err, sizeof err);
    close(sp[0]);

    CHECK(rc == PF_EXIT_RUNNING);
    CHECK(one_line(err, "pf1007: ui lock refused"));
    CHECK(lstat(lock, &st_link) == 0 && S_ISLNK(st_link.st_mode));
    CHECK(read_text(target, after, sizeof after) > 0);
    CHECK(strcmp(after, mark) == 0);
    {
        struct stat st_after;
        CHECK(stat(target, &st_after) == 0);
        CHECK(st_before.st_ino == st_after.st_ino);
        CHECK(st_before.st_size == st_after.st_size);
    }
    pf_single_test_reset();
}

static char *slurp(const char *path) {
    FILE *f;
    long n;
    char *b;
    f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    n = ftell(f);
    if (n < 0 || n > 2000000) {
        fclose(f);
        return NULL;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    b = (char *)malloc((size_t)n + 1);
    if (!b) {
        fclose(f);
        return NULL;
    }
    if (fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        fclose(f);
        return NULL;
    }
    b[n] = 0;
    fclose(f);
    return b;
}

/* The lock call in main sits before every fb, input, and hook-socket open. */
static void single_order(void) {
    char *src;
    char *mk;
    const char *main_at;
    const char *acq;
    const char *list;
    const char *needles[] = {
        "pf_dev_hook_ui_prepare(",
        "lv_linux_fbdev_set_file(",
        "map_fb()",
        "open_touch_fd(",
        "open_named(",
        "pf_dev_hook_ui_open_prepared("
    };
    size_t i;

    src = slurp("platform/fbdev_main.c");
    CHECK(src != NULL);
    if (!src) return;
    main_at = strstr(src, "int main(");
    CHECK(main_at != NULL);
    if (!main_at) {
        free(src);
        return;
    }
    acq = strstr(main_at, "pf_single_acquire(");
    list = strstr(main_at, "cli.list");
    CHECK(acq != NULL);
    CHECK(list != NULL && list < acq);
    for (i = 0; i < sizeof needles / sizeof needles[0]; i++) {
        const char *hit = strstr(main_at, needles[i]);
        CHECK(hit != NULL && acq < hit);
    }
    CHECK(strstr(src, "open(\"/dev/fb0\"") != NULL);
    free(src);

    src = slurp("platform/headless.c");
    CHECK(src != NULL && strstr(src, "pf_single") == NULL);
    free(src);
    src = slurp("platform/sim_sdl.c");
    CHECK(src != NULL && strstr(src, "pf_single") == NULL);
    free(src);

    mk = slurp("Makefile");
    CHECK(mk != NULL);
    if (mk) {
        CHECK(strstr(mk, "platform/supervise.c platform/single.c") != NULL);
        CHECK(strstr(mk, "tests/test_single.c") != NULL);
        free(mk);
    }

    src = slurp("platform/single.c");
    CHECK(src != NULL);
    if (src) {
        CHECK(strstr(src, "\"/run/pf1007/ui.lock\"") != NULL);
        CHECK(strstr(src, "pf_ready_dir(") == NULL);
        free(src);
    }
}

static pid_t spawn_fn(void (*fn)(const char *, const char *, int), const char *lock_file, const char *run_dir) {
    int sp[2];
    pid_t pid;
    if (pipe(sp) != 0) return -1;
    pid = fork();
    if (pid < 0) {
        close(sp[0]);
        close(sp[1]);
        return -1;
    }
    if (pid == 0) {
        close(sp[0]);
        fn(lock_file, run_dir, sp[1]);
        _exit(2);
    }
    close(sp[1]);
    if (wait_byte(sp[0], 2000) != 0) {
        close(sp[0]);
        reap(pid);
        return -1;
    }
    close(sp[0]);
    return pid;
}

static void hold_env(const char *lock_file, const char *run_dir, int wfd) {
    char b = '1';
    if (setenv("PF_RUN_DIR", run_dir, 1) != 0) _exit(2);
    pf_single_test_reset();
    pf_ready_set_dir(run_dir);
    pf_single_test_set_lock_path(lock_file);
    if (pf_single_acquire() != 0) _exit(4);
    if (write(wfd, &b, 1) != 1) _exit(3);
    for (;;) pause();
}

/* Different PF_RUN_DIR values, one shared override. The second acquire is exit 6. */
static void single_runDir_conflict(const char *base) {
    char run_a[512];
    char run_b[512];
    char lock_dir[512];
    char lock_file[640];
    char stray_a[640];
    char stray_b[640];
    char err[256];
    int sp[2];
    pid_t holder;
    pid_t pid;
    int st = 0;
    const char *line = pf_exit_line(PF_EXIT_RUNNING);

    snprintf(run_a, sizeof run_a, "%s/run-a", base);
    snprintf(run_b, sizeof run_b, "%s/run-b", base);
    snprintf(lock_dir, sizeof lock_dir, "%s/lock", base);
    snprintf(lock_file, sizeof lock_file, "%s/ui.lock", lock_dir);
    snprintf(stray_a, sizeof stray_a, "%s/ui.lock", run_a);
    snprintf(stray_b, sizeof stray_b, "%s/ui.lock", run_b);
    CHECK(mkdir(run_a, 0700) == 0);
    CHECK(mkdir(run_b, 0700) == 0);
    CHECK(mkdir(lock_dir, 0700) == 0);
    CHECK(strcmp(run_a, run_b) != 0);

    holder = spawn_fn(hold_env, lock_file, run_a);
    CHECK(holder > 0);
    if (holder <= 0) return;

    CHECK(pipe(sp) == 0);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        int c;
        if (dup2(sp[1], STDERR_FILENO) < 0) _exit(127);
        close(sp[0]);
        close(sp[1]);
        if (setenv("PF_RUN_DIR", run_b, 1) != 0) _exit(2);
        pf_single_test_reset();
        pf_ready_set_dir(run_b);
        pf_single_test_set_lock_path(lock_file);
        pf_single_test_release();
        pf_single_test_set_wait_ms(200);
        c = pf_single_acquire();
        fflush(stderr);
        _exit(c);
    }
    close(sp[1]);
    if (pid > 0) {
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
        }
    }
    err[0] = 0;
    if (sp[0] >= 0) {
        read_fd(sp[0], err, sizeof err);
        close(sp[0]);
    }
    CHECK(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == PF_EXIT_RUNNING);
    CHECK(one_line(err, line));
    CHECK(access(stray_a, F_OK) != 0);
    CHECK(access(stray_b, F_OK) != 0);
    CHECK(access(lock_file, F_OK) == 0);
    reap(holder);
    unlink(lock_file);
    rmdir(lock_dir);
    rmdir(run_a);
    rmdir(run_b);
    pf_single_test_reset();
}

/* A missing parent of the fixed path is exit 6. The directory is not created. */
static void single_missing_dir(const char *base) {
    char nest[640];
    char path[700];
    char stray[700];
    char err[256];
    int sp[2];
    int saved;
    int rc;
    struct stat st;

    snprintf(nest, sizeof nest, "%s/no-such", base);
    snprintf(path, sizeof path, "%s/ui.lock", nest);
    snprintf(stray, sizeof stray, "%s/ui.lock", base);
    pf_single_test_reset();
    pf_ready_set_dir(base);
    pf_single_test_set_lock_path(path);
    CHECK(pipe(sp) == 0);
    fflush(stderr);
    saved = dup(STDERR_FILENO);
    CHECK(saved >= 0);
    if (saved >= 0) dup2(sp[1], STDERR_FILENO);
    close(sp[1]);
    pf_single_test_set_wait_ms(200);
    rc = pf_single_acquire();
    fflush(stderr);
    if (saved >= 0) {
        dup2(saved, STDERR_FILENO);
        close(saved);
    }
    err[0] = 0;
    read_fd(sp[0], err, sizeof err);
    close(sp[0]);
    CHECK(rc == PF_EXIT_RUNNING);
    CHECK(one_line(err, "pf1007: ui lock refused"));
    CHECK(stat(nest, &st) != 0);
    CHECK(access(path, F_OK) != 0);
    CHECK(access(stray, F_OK) != 0);
    pf_single_test_reset();
}

/* Lock held: the real main returns 6 and does not open fb or input. */
static void single_main_blocked(const char *base) {
    char run_hold[512];
    char run_main[512];
    char lock_dir[512];
    char lock_file[640];
    char stray[640];
    char err[256];
    char counts[64];
    int ep[2];
    int rp[2];
    pid_t holder;
    pid_t pid;
    int st = 0;
    int fb = -1;
    int in = -1;
    const char *line = pf_exit_line(PF_EXIT_RUNNING);

    snprintf(run_hold, sizeof run_hold, "%s/run-hold", base);
    snprintf(run_main, sizeof run_main, "%s/run-main", base);
    snprintf(lock_dir, sizeof lock_dir, "%s/lock", base);
    snprintf(lock_file, sizeof lock_file, "%s/ui.lock", lock_dir);
    snprintf(stray, sizeof stray, "%s/ui.lock", run_main);
    CHECK(mkdir(run_hold, 0700) == 0);
    CHECK(mkdir(run_main, 0700) == 0);
    CHECK(mkdir(lock_dir, 0700) == 0);
    holder = spawn_fn(hold_env, lock_file, run_hold);
    CHECK(holder > 0);
    if (holder <= 0) return;

    CHECK(pipe(ep) == 0);
    CHECK(pipe(rp) == 0);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        char arg0[] = "pf1007-ui";
        char *av[2];
        int c;
        av[0] = arg0;
        av[1] = NULL;
        if (dup2(ep[1], STDERR_FILENO) < 0) _exit(127);
        close(ep[0]);
        close(ep[1]);
        close(rp[0]);
        if (setenv("PF_RUN_DIR", run_main, 1) != 0) _exit(2);
        pf_fbdev_test_reset();
        pf_single_test_reset();
        pf_ready_set_dir(run_main);
        pf_single_test_set_lock_path(lock_file);
        pf_single_test_release();
        pf_single_test_set_wait_ms(200);
        c = pf_fbdev_main(1, av);
        dprintf(rp[1], "%d %d\n", pf_fbdev_test_fb_opens(), pf_fbdev_test_input_opens());
        close(rp[1]);
        fflush(stderr);
        _exit(c);
    }
    close(ep[1]);
    close(rp[1]);
    if (pid > 0) {
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {
        }
    }
    err[0] = 0;
    counts[0] = 0;
    if (ep[0] >= 0) {
        read_fd(ep[0], err, sizeof err);
        close(ep[0]);
    }
    if (rp[0] >= 0) {
        read_fd(rp[0], counts, sizeof counts);
        close(rp[0]);
    }
    if (sscanf(counts, "%d %d", &fb, &in) != 2) {
        fb = -1;
        in = -1;
    }
    CHECK(pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == PF_EXIT_RUNNING);
    CHECK(one_line(err, line));
    CHECK(fb == 0);
    CHECK(in == 0);
    CHECK(access(stray, F_OK) != 0);
    reap(holder);
    unlink(lock_file);
    rmdir(lock_dir);
    rmdir(run_hold);
    rmdir(run_main);
    pf_single_test_reset();
    pf_fbdev_test_reset();
}

void test_single(int *n, int *fail) {
    char dir[512];
    g_n = n;
    g_fail = fail;
    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    pf_ready_set_dir(dir);
    single_second_refused(dir);
    empty_dir(dir);

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_after_kill(dir);
    empty_dir(dir);

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_hung_supervisor(dir);
    empty_dir(dir);

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_stale_file(dir);
    empty_dir(dir);

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_symlink(dir);
    empty_dir(dir);

    single_order();

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_runDir_conflict(dir);
    empty_dir(dir);

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_missing_dir(dir);
    empty_dir(dir);

    if (make_dir(dir, sizeof dir) != 0) {
        CHECK(0);
        return;
    }
    single_main_blocked(dir);
    empty_dir(dir);

    pf_single_test_reset();
    pf_fbdev_test_reset();
    pf_supervise_test_reset();
}
