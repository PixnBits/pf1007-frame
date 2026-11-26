#define _GNU_SOURCE
#include "dev_hook.h"
#include "src/update/fetch.h"
#include "src/update/service.h"

#include "config.h"
#include "store.h"
#include "src/sources/synology.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "tmp_sweep.h"

static int g_x, g_y, g_taps;
static char g_text[64];
static char g_how[16];
static int g_hn, g_hdown, g_hup, g_hx, g_hy;
static const char *g_screen_name = "01-welcome";
static const char *screen_fn(void) { return g_screen_name; }
static pf_dev_hook_wifi_row_t g_qrows[8];
static int g_qnrows;
/* 32 long SSIDs so one query reply is larger than a shrunk send buffer. */
static int g_fat_rows;
static int wifi_rows_fn(pf_dev_hook_wifi_row_t *out, int cap) {
    int i, n = g_qnrows;
    if (!out || cap <= 0) return 0;
    if (g_fat_rows) {
        n = 32;
        if (n > cap) n = cap;
        for (i = 0; i < n; i++) {
            memset(&out[i], 0, sizeof out[i]);
            memset(out[i].ssid, 'W', 63);
            out[i].ssid[63] = 0;
            out[i].sec = 1;
        }
        return n;
    }
    if (n > cap) n = cap;
    if (n < 0) n = 0;
    for (i = 0; i < n; i++) out[i] = g_qrows[i];
    return n;
}
static void on_tap(int x, int y) { g_x = x; g_y = y; g_taps++; }
static void on_text(const char *s) { snprintf(g_text, sizeof g_text, "%s", s ? s : ""); }
static void on_key(const char *how) { snprintf(g_how, sizeof g_how, "%s", how ? how : ""); }
static void on_hold(int n, const int *xs, const int *ys, int down, int64_t now_ms) {
    (void)now_ms;
    g_hn = n;
    if (down) {
        g_hdown++;
        if (xs && ys) {
            g_hx = xs[0];
            g_hy = ys[0];
        }
    } else {
        g_hup++;
    }
}

static int roundtrip(const char *path, const char *cmd, char *buf, size_t cap) {
    int fd;
    struct sockaddr_un addr;
    ssize_t n;
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    if (write(fd, cmd, strlen(cmd)) < 0) {
        close(fd);
        return -1;
    }
    pf_dev_hook_pump();
    {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        if (poll(&pfd, 1, 1000) <= 0) {
            close(fd);
            return -1;
        }
    }
    n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = 0;
    return 0;
}

static int exec_line(const char *line, char *reply, size_t cap) {
    return pf_dev_hook_exec(line, reply, cap);
}

/* Send cmd and close before the server reads it. */
static int push_close(const char *path, const char *cmd) {
    int fd;
    struct sockaddr_un addr;
    size_t n;
    ssize_t w;
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    n = strlen(cmd);
    w = write(fd, cmd, n);
    close(fd);
    if (w < 0 || (size_t)w != n) return -1;
    return 0;
}

/* Matches PUMP_REPLY_CAP and PUMP_BUDGET_MS in platform/dev_hook.c. */
enum { REPLY_CAP = 8, PUMP_MS = 100 };

#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)

static int64_t test_mono_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)ts.tv_nsec / 1000000;
}

static int hook_connect(const char *path) {
    int fd;
    struct sockaddr_un addr;
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof addr.sun_path) {
        close(fd);
        return -1;
    }
    memcpy(addr.sun_path, path, strlen(path) + 1);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int set_nonblock(int fd) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0) return -1;
    return fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int count_nl(const char *s) {
    int c = 0;
    if (!s) return 0;
    for (; *s; s++) if (*s == '\n') c++;
    return c;
}

static int read_avail(int fd, char *buf, size_t cap) {
    size_t n = 0;
    if (!buf || cap < 2) return -1;
    while (n + 1 < cap) {
        ssize_t r = read(fd, buf + n, cap - 1 - n);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (r <= 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    return (int)n;
}

static void on_alrm(int sig) { (void)sig; }

/* Client never reads. A 2 ms SIGALRM storm must not restart the 100 ms poll. */
static int eintr_child(const char *path) {
    struct sigaction sa;
    struct itimerval it;
    int64_t a, b, ms;
    int fd;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_alrm;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if (sigaction(SIGALRM, &sa, NULL) != 0) return 3;
    fd = hook_connect(path);
    if (fd < 0) return 3;
    if (write(fd, "query\n", 6) != 6) {
        close(fd);
        return 3;
    }
    memset(&it, 0, sizeof it);
    it.it_value.tv_sec = 0;
    it.it_value.tv_usec = 5000;
    it.it_interval.tv_sec = 0;
    it.it_interval.tv_usec = 2000;
    if (setitimer(ITIMER_REAL, &it, NULL) != 0) {
        close(fd);
        return 3;
    }
    a = test_mono_ms();
    pf_dev_hook_pump();
    b = test_mono_ms();
    memset(&it, 0, sizeof it);
    setitimer(ITIMER_REAL, &it, NULL);
    close(fd);
    if (a < 0 || b < a) return 3;
    ms = b - a;
    fprintf(stderr, "eintr pump ms=%lld\n", (long long)ms);
    /* Under the deadline the wait is about PUMP_MS. A full restart storm
       does not return. An instant return means the send never blocked. */
    if (ms < 40 || ms >= 400) return 2;
    return 0;
}

static void test_eintr_deadline(int *n, int *fail, const char *path) {
    char big[16384];
    const char *saved = g_screen_name;
    pid_t pid;
    int wst = 0;
    int i, done = 0;
    g_fat_rows = 1;
    g_screen_name = "02-wifi-list";
    CHECK(exec_line("query", big, sizeof big) == 0);
    CHECK(strlen(big) > 2500);
    if (strlen(big) <= 2500) {
        g_fat_rows = 0;
        g_screen_name = saved;
        pf_dev_hook_test_set_sndbuf(0);
        pf_dev_hook_test_set_send_max(0);
        return;
    }
    pf_dev_hook_test_set_sndbuf(1024);
    /* 512-byte sends fill this host's unix buffer (~2048) before the
       ~3KB reply finishes, so poll actually waits. */
    pf_dev_hook_test_set_send_max(512);
    pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) _exit(eintr_child(path));
    g_fat_rows = 0;
    g_screen_name = saved;
    pf_dev_hook_test_set_sndbuf(0);
    pf_dev_hook_test_set_send_max(0);
    if (pid > 0) {
        for (i = 0; i < 40; i++) {
            pid_t r = waitpid(pid, &wst, WNOHANG);
            if (r == pid) {
                done = 1;
                break;
            }
            poll(NULL, 0, 50);
        }
        if (!done) {
            kill(pid, SIGKILL);
            waitpid(pid, &wst, 0);
            CHECK(done);
        } else {
            CHECK(WIFEXITED(wst) && WEXITSTATUS(wst) == 0);
        }
    }
}

static void test_pump_reply_cap(int *n, int *fail, const char *path) {
    char cmd[256];
    char buf[8192];
    int fd, i, total, got, nr;
    size_t k = 0;
    for (i = 0; i < 20; i++) {
        memcpy(cmd + k, "query\n", 6);
        k += 6;
    }
    cmd[k] = 0;
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK(set_nonblock(fd) == 0);
    CHECK(write(fd, cmd, k) == (ssize_t)k);
    pf_dev_hook_pump();
    nr = read_avail(fd, buf, sizeof buf);
    got = count_nl(buf);
    CHECK(nr > 0);
    CHECK(got > 0 && got <= REPLY_CAP);
    CHECK(got < 20);
    total = got;
    for (i = 0; i < 4 && total < 20; i++) {
        pf_dev_hook_pump();
        nr = read_avail(fd, buf, sizeof buf);
        got = nr > 0 ? count_nl(buf) : 0;
        CHECK(got <= REPLY_CAP);
        total += got;
    }
    CHECK(total == 20);
    close(fd);
    pf_dev_hook_pump();
}

struct slow_rd {
    int fd;
    int wake;
    int delay_us;
    int newlines;
    int bytes;
};

static void *slow_rd_main(void *arg) {
    struct slow_rd *sr = arg;
    for (;;) {
        struct pollfd pfd[2];
        char buf[8192];
        int pr;
        pfd[0].fd = sr->fd;
        pfd[0].events = POLLIN;
        pfd[1].fd = sr->wake;
        pfd[1].events = POLLIN;
        pr = poll(pfd, 2, 200);
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0) break;
        if (pfd[1].revents) break;
        if (pfd[0].revents & POLLNVAL) break;
        if (pfd[0].revents & POLLIN) {
            int j;
            /* Sleep only while the server is still writing. A hangup
               means the pump already stopped; drain what it queued. */
            if (!(pfd[0].revents & (POLLHUP | POLLERR)))
                usleep((useconds_t)sr->delay_us);
            for (;;) {
                ssize_t r = read(sr->fd, buf, sizeof buf);
                if (r < 0 && errno == EINTR) continue;
                if (r <= 0) break;
                sr->bytes += (int)r;
                for (j = 0; j < (int)r; j++) if (buf[j] == '\n') sr->newlines++;
            }
        }
        if (pfd[0].revents & (POLLERR | POLLHUP)) break;
    }
    return NULL;
}

static void slow_block_off(const char *saved) {
    g_fat_rows = 0;
    g_screen_name = saved;
    pf_dev_hook_test_set_sndbuf(0);
    pf_dev_hook_test_set_send_max(0);
}

static void test_pump_slow_reader(int *n, int *fail, const char *path) {
    char cmd[128];
    char big[16384];
    const char *saved = g_screen_name;
    struct slow_rd sr;
    pthread_t th;
    int wake[2];
    int fd, i;
    int64_t a, b, ms;
    size_t k;
    g_fat_rows = 1;
    g_screen_name = "02-wifi-list";
    CHECK(exec_line("query", big, sizeof big) == 0);
    CHECK(strlen(big) > 2500);
    if (strlen(big) <= 2500) {
        slow_block_off(saved);
        return;
    }
    pf_dev_hook_test_set_sndbuf(1024);
    pf_dev_hook_test_set_send_max(512);
    /* A short reply is queued first, so a newline is already in the
       socket when the fat reply blocks. Eleven fat queries would each
       cost their own wait without the shared budget. */
    memcpy(cmd, "tap 1 1\n", 8);
    k = 8;
    for (i = 0; i < 11; i++) {
        memcpy(cmd + k, "query\n", 6);
        k += 6;
    }
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd < 0) {
        slow_block_off(saved);
        return;
    }
    if (pipe(wake) != 0) {
        CHECK(0);
        close(fd);
        slow_block_off(saved);
        return;
    }
    CHECK(set_nonblock(fd) == 0);
    memset(&sr, 0, sizeof sr);
    sr.fd = fd;
    sr.wake = wake[0];
    sr.delay_us = 70000;
    if (pthread_create(&th, NULL, slow_rd_main, &sr) != 0) {
        CHECK(0);
        close(wake[0]);
        close(wake[1]);
        close(fd);
        slow_block_off(saved);
        return;
    }
    CHECK(write(fd, cmd, k) == (ssize_t)k);
    a = test_mono_ms();
    pf_dev_hook_pump();
    b = test_mono_ms();
    ms = (a < 0 || b < a) ? -1 : b - a;
    {
        ssize_t woke = write(wake[1], "x", 1);
        if (woke != 1) {
            /* The reader can already have exited on hangup. */
        }
    }
    pthread_join(th, NULL);
    close(wake[0]);
    close(wake[1]);
    close(fd);
    pf_dev_hook_pump();
    slow_block_off(saved);
    if (ms < 40 || ms >= PUMP_MS + 150 || sr.newlines < 1 || sr.newlines >= REPLY_CAP)
        fprintf(stderr, "slow pump ms=%lld newlines=%d bytes=%d\n",
                (long long)ms, sr.newlines, sr.bytes);
    CHECK(ms >= 40 && ms < PUMP_MS + 150);
    CHECK(sr.newlines >= 1 && sr.newlines < REPLY_CAP);
}

static int uid_other(uid_t *uid) {
    uid_t e = (uid_t)geteuid();
    *uid = e + 1;
    if (*uid == e) *uid = 0;
    return 0;
}

static int uid_self(uid_t *uid) {
    *uid = (uid_t)geteuid();
    return 0;
}

static int uid_fail(uid_t *uid) {
    (void)uid;
    return -1;
}

/* No mono hook. The exec delay sleeps so the pump deadline expires
   during the action. The client must still read one full reply line. */
static void test_slow_action_reply(int *n, int *fail, const char *path) {
    char buf[64];
    const char *seed = "seed boothold\n";
    const char *tap = "tap 11 22\n";
    int fd, nr, taps;
    int64_t a, b, ms;

    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK(set_nonblock(fd) == 0);
    CHECK(write(fd, seed, strlen(seed)) == (ssize_t)strlen(seed));
    pf_dev_hook_test_set_exec_delay_ms(1200);
    a = test_mono_ms();
    pf_dev_hook_pump();
    b = test_mono_ms();
    pf_dev_hook_test_set_exec_delay_ms(0);
    nr = read_avail(fd, buf, sizeof buf);
    close(fd);
    pf_dev_hook_pump();
    ms = (a < 0 || b < a) ? -1 : b - a;
    if (nr != 3 || strcmp(buf, "ok\n") != 0)
        fprintf(stderr, "slow seed reply nr=%d buf=%s ms=%lld\n", nr, buf, (long long)ms);
    CHECK(nr == 3 && strcmp(buf, "ok\n") == 0);
    CHECK(ms >= 1100);
    CHECK(pf_dev_boot_hold() == 1);
    CHECK(exec_line("release", buf, sizeof buf) == 0);
    CHECK(pf_dev_boot_hold() == 0);

    taps = g_taps;
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    CHECK(set_nonblock(fd) == 0);
    CHECK(write(fd, tap, strlen(tap)) == (ssize_t)strlen(tap));
    pf_dev_hook_test_set_exec_delay_ms(1200);
    a = test_mono_ms();
    pf_dev_hook_pump();
    b = test_mono_ms();
    pf_dev_hook_test_set_exec_delay_ms(0);
    nr = read_avail(fd, buf, sizeof buf);
    close(fd);
    pf_dev_hook_pump();
    ms = (a < 0 || b < a) ? -1 : b - a;
    if (nr != 3 || strcmp(buf, "ok\n") != 0)
        fprintf(stderr, "slow tap reply nr=%d buf=%s ms=%lld\n", nr, buf, (long long)ms);
    CHECK(nr == 3 && strcmp(buf, "ok\n") == 0);
    CHECK(ms >= 1100);
    CHECK(g_taps == taps + 1 && g_x == 11 && g_y == 22);
}

static void test_peer_uid(int *n, int *fail, const char *path) {
    char buf[64];
    int fd, taps, nr;
    taps = g_taps;
    pf_dev_hook_test_set_peer_uid(uid_other);
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        struct pollfd pfd;
        CHECK(write(fd, "tap 3 4\n", 8) == 8);
        pf_dev_hook_pump();
        pfd.fd = fd;
        pfd.events = POLLIN;
        CHECK(poll(&pfd, 1, 1000) > 0);
        nr = (int)read(fd, buf, sizeof buf);
        /* Close with the command still unread. Linux answers with RST. */
        if (!(nr == 0 || (nr < 0 && errno == ECONNRESET)))
            fprintf(stderr, "peer read nr=%d errno=%d\n", nr, errno);
        CHECK(nr == 0 || (nr < 0 && errno == ECONNRESET));
        close(fd);
        CHECK(g_taps == taps);
    }
    pf_dev_hook_test_set_peer_uid(uid_fail);
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        struct pollfd pfd;
        CHECK(write(fd, "tap 5 6\n", 8) == 8);
        pf_dev_hook_pump();
        pfd.fd = fd;
        pfd.events = POLLIN;
        CHECK(poll(&pfd, 1, 1000) > 0);
        nr = (int)read(fd, buf, sizeof buf);
        if (!(nr == 0 || (nr < 0 && errno == ECONNRESET)))
            fprintf(stderr, "peer read nr=%d errno=%d\n", nr, errno);
        CHECK(nr == 0 || (nr < 0 && errno == ECONNRESET));
        close(fd);
        CHECK(g_taps == taps);
    }
    pf_dev_hook_test_set_peer_uid(uid_self);
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(set_nonblock(fd) == 0);
        CHECK(write(fd, "tap 7 8\n", 8) == 8);
        pf_dev_hook_pump();
        nr = read_avail(fd, buf, sizeof buf);
        CHECK(nr >= 3 && strcmp(buf, "ok\n") == 0);
        close(fd);
        pf_dev_hook_pump();
        CHECK(g_taps == taps + 1);
    }
    pf_dev_hook_test_set_peer_uid(NULL);
    fd = hook_connect(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        CHECK(set_nonblock(fd) == 0);
        CHECK(write(fd, "tap 9 10\n", 9) == 9);
        pf_dev_hook_pump();
        nr = read_avail(fd, buf, sizeof buf);
        CHECK(nr >= 3 && strcmp(buf, "ok\n") == 0);
        close(fd);
        pf_dev_hook_pump();
        CHECK(g_taps == taps + 2);
    }
}

static void test_update_hook_cmds(int *n, int *fail) {
    char reply[64];
    pf_update_status_t before, st;
    memset(&before, 0, sizeof before);
    memset(&st, 0, sizeof st);
    CHECK(pf_update_status(&before) == 0);
    CHECK(pf_dev_hook_exec("update-state READY 0 1.1.0 1700000000", reply, sizeof reply) == 0);
    CHECK(strcmp(reply, "ok") == 0);
    CHECK(pf_update_status(&st) == 0);
    CHECK(st.state == PF_UPD_ST_READY);
    CHECK(strcmp(st.version, "1.1.0") == 0);
    CHECK(st.error == PF_UPF_OK);
    CHECK(st.last_check == 1700000000);
    CHECK(pf_dev_hook_exec("update-state FAILED NOTFOUND", reply, sizeof reply) == 0);
    CHECK(pf_update_status(&st) == 0);
    CHECK(st.state == PF_UPD_ST_FAILED && st.error == PF_UPF_NOTFOUND);
    CHECK(pf_dev_hook_exec("update-reboot-fail on", reply, sizeof reply) == 0);
    CHECK(pf_update_dev_reboot_blocked() == 1);
    CHECK(pf_dev_hook_exec("update-reboot-fail off", reply, sizeof reply) == 0);
    CHECK(pf_update_dev_reboot_blocked() == 0);
    CHECK(pf_dev_hook_exec("update-state off", reply, sizeof reply) == 0);
    CHECK(pf_update_status(&st) == 0);
    CHECK(st.state == before.state);
    CHECK(st.last_check == before.last_check);
    CHECK(pf_update_dev_reboot_blocked() == 0);
    CHECK(pf_dev_hook_exec("update-state NOPE", reply, sizeof reply) != 0);
}

void test_dev_hook(int *n, int *fail) {
    test_update_hook_cmds(n, fail);
    char dir[384];
    if (pf_tmp_template(dir, sizeof dir, "pf1007-hook-XXXXXX") != 0) dir[0] = 0;
    char cfg[384];
    if (pf_tmp_template(cfg, sizeof cfg, "pf1007-seed-XXXXXX") != 0) cfg[0] = 0;
    char saved[512];
    char path[160];
    char buf[512];
    char big[300];
    unsigned char ch = 0;
    int st;
    be_prefs_t prefs;
    be_source_t src;
    int nsrc = 0;
    saved[0] = 0;
    snprintf(saved, sizeof saved, "%s", pf_config_dir());
    CHECK(mkdtemp(dir) != NULL);
    snprintf(path, sizeof path, "%s/dev-hook.sock", dir);
    pf_dev_hook_set_screen(screen_fn);
    pf_dev_hook_set_wifi(wifi_rows_fn);
    pf_dev_hook_set_tap(on_tap);
    pf_dev_hook_set_text(on_text);
    pf_dev_hook_set_key(on_key);
    pf_dev_hook_set_hold(on_hold);
    CHECK(pf_dev_hook_start(dir) == 0);
    {
        struct stat sst;
        CHECK(stat(path, &sst) == 0);
        CHECK(S_ISSOCK(sst.st_mode));
        CHECK((sst.st_mode & 0777) == 0600);
    }
    {
        mode_t prev = umask(027);
        mode_t now;
        char dir2[384];
        if (pf_tmp_template(dir2, sizeof dir2, "pf1007-hookm-XXXXXX") != 0) dir2[0] = 0;
        char sock[80];
        struct stat sst;
        CHECK(mkdtemp(dir2) != NULL);
        pf_dev_hook_stop();
        CHECK(pf_dev_hook_start(dir2) == 0);
        now = umask(prev);
        CHECK((now & 0777) == 027);
        snprintf(sock, sizeof sock, "%s/dev-hook.sock", dir2);
        CHECK(lstat(sock, &sst) == 0);
        CHECK(S_ISSOCK(sst.st_mode));
        CHECK((sst.st_mode & 0777 & ~0600) == 0);
        pf_dev_hook_stop();
        unlink(sock);
        rmdir(dir2);
        CHECK(pf_dev_hook_start(dir) == 0);
    }
    CHECK(roundtrip(path, "query\n", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "{\"screen\":\"01-welcome\",\"key\":\"up\"}\n") == 0);
    /* Reap that client so the child pumps only the connection it closes. */
    pf_dev_hook_pump();
    {
        pid_t pid;
        int wst = 0;
        const char *want = "{\"screen\":\"01-welcome\",\"key\":\"up\"}\n";
        pid = fork();
        CHECK(pid >= 0);
        if (pid == 0) {
            char got[512];
            (void)signal(SIGPIPE, SIG_DFL);
            if (push_close(path, "query\n") != 0) _exit(1);
            pf_dev_hook_pump();
            pf_dev_hook_pump();
            if (roundtrip(path, "query\n", got, sizeof got) != 0) _exit(2);
            if (strcmp(got, want) != 0) _exit(3);
            if (push_close(path, "query\nquery\nquery\n") != 0) _exit(4);
            pf_dev_hook_pump();
            pf_dev_hook_pump();
            if (roundtrip(path, "query\n", got, sizeof got) != 0) _exit(5);
            if (strcmp(got, want) != 0) _exit(6);
            _exit(0);
        }
        if (pid > 0) {
            CHECK(waitpid(pid, &wst, 0) == pid);
            CHECK(WIFEXITED(wst) && WEXITSTATUS(wst) == 0);
            CHECK(!(WIFSIGNALED(wst) && WTERMSIG(wst) == SIGPIPE));
        }
    }
    CHECK(roundtrip(path, "query\n", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "{\"screen\":\"01-welcome\",\"key\":\"up\"}\n") == 0);
    CHECK(roundtrip(path, "tap 12 34\n", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "ok\n") == 0);
    CHECK(g_taps == 1 && g_x == 12 && g_y == 34);
    g_text[0] = 0;
    CHECK(roundtrip(path, "text hi\n", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "ok\n") == 0);
    CHECK(g_text[0] == 0);
    CHECK(pf_dev_hook_text_pending());
    CHECK(pf_dev_hook_poll_ms() == 50);
    CHECK(pf_dev_hook_text_peek(&ch) && ch == 'h');
    pf_dev_hook_text_pop();
    CHECK(pf_dev_hook_text_peek(&ch) && ch == 'i');
    pf_dev_hook_text_pop();
    CHECK(!pf_dev_hook_text_pending());
    CHECK(pf_dev_hook_poll_ms() == 80);
    CHECK(roundtrip(path, "key POWER short\n", buf, sizeof buf) == 0);
    CHECK(strcmp(g_how, "short") == 0);
    CHECK(roundtrip(path, "query\n", buf, sizeof buf) == 0);
    CHECK(strstr(buf, "\"key\":\"short\"") != NULL);

    memcpy(big, "text ", 5);
    memset(big + 5, 'a', 256);
    big[261] = 0;
    CHECK(exec_line(big, buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "ok") == 0);
    CHECK(pf_dev_hook_text_pending());
    big[261] = 'b';
    big[262] = 0;
    CHECK(exec_line(big, buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err overflow") == 0);
    CHECK(pf_dev_hook_text_peek(&ch) && ch == 'a');
    while (pf_dev_hook_text_pending()) pf_dev_hook_text_pop();
    CHECK(pf_dev_hook_poll_ms() == 80);
    CHECK(exec_line("text", buf, sizeof buf) == 0);
    CHECK(!pf_dev_hook_text_pending());

    CHECK(exec_line("hold2 10 20 30 40 0", buf, sizeof buf) == 0);
    CHECK(pf_dev_hook_hold_pending());
    CHECK(pf_dev_hook_poll_ms() == 50);
    pf_dev_hook_hold_service(1000);
    CHECK(g_hdown == 1 && g_hn == 2 && g_hx == 10 && g_hy == 20);
    CHECK(pf_dev_hook_hold_pending());
    pf_dev_hook_hold_service(1000);
    CHECK(!pf_dev_hook_hold_pending() && g_hup == 1);
    CHECK(exec_line("hold2 1 2 3 4 500", buf, sizeof buf) == 0);
    CHECK(exec_line("hold2 1 2 3 4 500", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err busy") == 0);
    pf_dev_hook_hold_service(0);
    pf_dev_hook_hold_service(499);
    CHECK(pf_dev_hook_hold_pending());
    pf_dev_hook_hold_service(500);
    CHECK(!pf_dev_hook_hold_pending());
    CHECK(exec_line("hold2 1 2", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err") == 0);
    CHECK(exec_line("hold2 10001 0 0 0 0", buf, sizeof buf) != 0);
    CHECK(pf_dev_hook_poll_ms() == 80);

    g_hdown = 0;
    g_hup = 0;
    g_hn = 0;
    CHECK(exec_line("hold 10 20 250", buf, sizeof buf) == 0);
    CHECK(strcmp(buf, "ok") == 0);
    CHECK(pf_dev_hook_hold_pending());
    CHECK(pf_dev_hook_poll_ms() == 50);
    pf_dev_hook_hold_service(1000);
    CHECK(g_hdown == 1 && g_hn == 1 && g_hx == 10 && g_hy == 20);
    CHECK(exec_line("hold 1 2 3", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err busy") == 0);
    CHECK(exec_line("hold2 1 2 3 4 10", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err busy") == 0);
    pf_dev_hook_hold_service(1249);
    CHECK(pf_dev_hook_hold_pending());
    pf_dev_hook_hold_service(1250);
    CHECK(!pf_dev_hook_hold_pending() && g_hup == 1 && g_hn == 1);
    CHECK(exec_line("hold 1 2", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err") == 0);
    CHECK(pf_dev_hook_poll_ms() == 80);

    CHECK(mkdtemp(cfg) != NULL);
    pf_config_set_dir(cfg);
    for (st = 0; st <= 14; st++) {
        const char *nm = pf_synology_state_name(st);
        char line[64];
        snprintf(line, sizeof line, "fault syno %s", nm);
        CHECK(exec_line(line, buf, sizeof buf) == 0);
        CHECK(strcmp(buf, "ok") == 0);
    }
    CHECK(exec_line("fault syno not_a_state", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err") == 0);
    CHECK(exec_line("fault syno unreachable", buf, sizeof buf) == 0);
    {
        int link = -1;
        CHECK(pf_dev_fault_take_link(&link) == 1);
        CHECK(link == BE_LINK_UNREACHABLE);
    }
    CHECK(pf_config_read("synology.state", buf, sizeof buf, NULL) == 0);
    CHECK(strstr(buf, "state=unreachable\n") != NULL);
    CHECK(exec_line("fault syno self_signed", buf, sizeof buf) == 0);
    {
        int link = -1;
        CHECK(pf_dev_fault_take_link(&link) == 1);
        CHECK(link == BE_LINK_SELFSIGNED);
    }
    CHECK(pf_config_read("synology.state", buf, sizeof buf, NULL) == 0);
    CHECK(strstr(buf, "state=tls_failed\n") != NULL);
    CHECK(exec_line("fault syno clock_closed", buf, sizeof buf) == 0);
    {
        int link = -1;
        CHECK(pf_dev_fault_take_link(&link) == 1);
        CHECK(link == BE_LINK_CLOCK);
    }
    CHECK(pf_config_read("synology.state", buf, sizeof buf, NULL) != 0);
    CHECK(exec_line("fault wifi open", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_OPEN);
    {
        char ssid[64];
        int sec = -1, hidden = -1, rows = -1;
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(rows == 1 && hidden == 0 && strcmp(ssid, "example-open") == 0);
        CHECK(sec == BE_SEC_OPEN);
    }
    CHECK(exec_line("fault wifi no_such", buf, sizeof buf) != 0);
    CHECK(exec_line("fault wifi no_ntp", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_NO_NTP);
    CHECK(pf_dev_fault_wifi_scan(NULL, 0, NULL, NULL, NULL) == 0);
    CHECK(exec_line("fault wifi joined", buf, sizeof buf) != 0);
    CHECK(exec_line("fault wifi joined \"Smith Home\"", buf, sizeof buf) != 0);
    CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_JOINED);
    {
        char ssid[64];
        ssid[0] = 0;
        CHECK(pf_dev_fault_wifi_joined(ssid, sizeof ssid) == 1);
        CHECK(strcmp(ssid, "Smith Home") == 0);
    }
    CHECK(exec_line("fault wifi open", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_OPEN);
    CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
    {
        char ssid[40];
        char line[80];
        memset(ssid, 'A', 32);
        ssid[32] = 0;
        snprintf(line, sizeof line, "fault wifi joined %s", ssid);
        CHECK(exec_line(line, buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi_joined(ssid, sizeof ssid) == 1);
        CHECK(strlen(ssid) == 32);
        memset(ssid, 'B', 33);
        ssid[33] = 0;
        snprintf(line, sizeof line, "fault wifi joined %s", ssid);
        CHECK(exec_line(line, buf, sizeof buf) != 0);
        CHECK(strcmp(buf, "err") == 0);
        CHECK(exec_line("fault wifi joined Smith Home ", buf, sizeof buf) != 0);
        CHECK(strcmp(buf, "err") == 0);
    }
    CHECK(exec_line("fault wifi connect ok", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
    CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_JOINED);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
    CHECK(exec_line("fault wifi connect wrong", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_WRONG);
    CHECK(exec_line("fault wifi open", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_OPEN);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_WRONG);
    CHECK(exec_line("fault wifi connect unreachable", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_UNREACHABLE);
    CHECK(exec_line("fault wifi connect later", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err") == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_UNREACHABLE);
    CHECK(exec_line("fault clock night", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_clock_night() == 1);
    CHECK(pf_dev_fault_clock_closed() == 0);
    CHECK(exec_line("fault clock not_set", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_clock_closed() == 1);
    CHECK(pf_dev_fault_clock_night() == 0);
    CHECK(exec_line("fault clock later", buf, sizeof buf) != 0);
    CHECK(exec_line("fault clear", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_NONE);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OFF);
    CHECK(pf_dev_fault_wifi_connect_ms() == 400);
    CHECK(exec_line("fault wifi connect ok 0", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
    CHECK(pf_dev_fault_wifi_connect_ms() == 0);
    CHECK(exec_line("fault wifi connect ok 30000", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect_ms() == 30000);
    CHECK(exec_line("fault wifi connect ok 30001", buf, sizeof buf) != 0);
    CHECK(strcmp(buf, "err") == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
    CHECK(pf_dev_fault_wifi_connect_ms() == 30000);
    CHECK(exec_line("fault wifi connect wrong -1", buf, sizeof buf) != 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
    CHECK(pf_dev_fault_wifi_connect_ms() == 30000);
    CHECK(exec_line("fault wifi connect ok abc", buf, sizeof buf) != 0);
    CHECK(exec_line("fault wifi connect ok 10 extra", buf, sizeof buf) != 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
    CHECK(pf_dev_fault_wifi_connect_ms() == 30000);
    CHECK(exec_line("fault wifi connect unreachable", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect_ms() == 400);
    CHECK(exec_line("fault clear", buf, sizeof buf) == 0);
    CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OFF);
    CHECK(pf_dev_fault_wifi_connect_ms() == 400);
    CHECK(pf_dev_fault_clock_closed() == 0);
    CHECK(pf_dev_fault_take_link(NULL) == 0);
    {
        char ssid[64];
        char joined[64];
        char line[96];
        int sec = -1, hidden = -1, rows = -1;
        CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_JOINED);
        CHECK(exec_line("fault wifi secured", buf, sizeof buf) != 0);
        CHECK(strcmp(buf, "err") == 0);
        CHECK(exec_line("fault wifi secured \"Example Net\"", buf, sizeof buf) != 0);
        CHECK(exec_line("fault wifi secured Example Net ", buf, sizeof buf) != 0);
        CHECK(exec_line("fault wifi secured Example_Net", buf, sizeof buf) != 0);
        CHECK(exec_line("fault wifi secured Example\tNet", buf, sizeof buf) != 0);
        CHECK(exec_line("fault wifi  secured Example Net", buf, sizeof buf) != 0);
        memset(ssid, 'B', 33);
        ssid[33] = 0;
        snprintf(line, sizeof line, "fault wifi secured %s", ssid);
        CHECK(exec_line(line, buf, sizeof buf) != 0);
        CHECK(strcmp(buf, "err") == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_JOINED);
        joined[0] = 0;
        CHECK(pf_dev_fault_wifi_joined(joined, sizeof joined) == 1);
        CHECK(strcmp(joined, "Smith Home") == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 0);
        CHECK(exec_line("fault wifi secured Example Net", buf, sizeof buf) == 0);
        CHECK(strcmp(buf, "ok") == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_SECURED);
        CHECK(pf_dev_fault_wifi_joined(joined, sizeof joined) == 1);
        CHECK(strcmp(joined, "Smith Home") == 0);
        sec = hidden = rows = -1;
        ssid[0] = 0;
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(rows == 1 && hidden == 0 && sec == BE_SEC_WPA2);
        CHECK(strcmp(ssid, "Example Net") == 0);
        CHECK(exec_line("fault wifi joined Smith Home 2", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_SECURED);
        CHECK(pf_dev_fault_wifi_joined(joined, sizeof joined) == 1);
        CHECK(strcmp(joined, "Smith Home 2") == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(strcmp(ssid, "Example Net") == 0 && hidden == 0 && sec == BE_SEC_WPA2);
        CHECK(exec_line("fault wifi secured Example Net ", buf, sizeof buf) != 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_SECURED);
        CHECK(pf_dev_fault_wifi_joined(joined, sizeof joined) == 1);
        CHECK(strcmp(joined, "Smith Home 2") == 0);
        CHECK(strcmp(ssid, "Example Net") == 0);
        CHECK(exec_line("fault wifi connect ok", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OK);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_SECURED);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 1);
        CHECK(exec_line("fault clear", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(pf_dev_fault_wifi_scan(NULL, 0, NULL, NULL, NULL) == 0);
        CHECK(exec_line("fault wifi secured Example Net", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_SECURED);
        CHECK(pf_dev_fault_wifi_joined(joined, sizeof joined) == 1);
        CHECK(strcmp(joined, "Smith Home") == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(strcmp(ssid, "Example Net") == 0 && rows == 1 && hidden == 0);
        CHECK(exec_line("fault wifi open", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_OPEN);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(strcmp(ssid, "example-open") == 0 && sec == BE_SEC_OPEN && hidden == 0);
        CHECK(exec_line("fault wifi secured Example Net", buf, sizeof buf) == 0);
        CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
        CHECK(exec_line("fault wifi hidden", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_HIDDEN);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(hidden == 1 && strcmp(ssid, "hidden") == 0);
        CHECK(exec_line("fault wifi secured Example Net", buf, sizeof buf) == 0);
        CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
        CHECK(exec_line("fault wifi down", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_DOWN);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(pf_dev_fault_wifi_scan(NULL, 0, NULL, NULL, NULL) == 0);
        CHECK(exec_line("fault wifi secured Example Net", buf, sizeof buf) == 0);
        CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
        CHECK(exec_line("fault wifi empty", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(rows == 0);
        CHECK(exec_line("fault wifi joined Smith Home", buf, sizeof buf) == 0);
        memset(ssid, 'A', 32);
        ssid[32] = 0;
        snprintf(line, sizeof line, "fault wifi secured %s", ssid);
        CHECK(exec_line(line, buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_SECURED);
        CHECK(pf_dev_fault_wifi_joined(joined, sizeof joined) == 1);
        CHECK(strcmp(joined, "Smith Home") == 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(strlen(ssid) == 32 && hidden == 0 && sec == BE_SEC_WPA2);
        memset(ssid, 'B', 33);
        ssid[33] = 0;
        snprintf(line, sizeof line, "fault wifi secured %s", ssid);
        CHECK(exec_line(line, buf, sizeof buf) != 0);
        CHECK(pf_dev_fault_wifi_scan(ssid, sizeof ssid, &sec, &hidden, &rows) == 1);
        CHECK(strlen(ssid) == 32 && ssid[0] == 'A');
        CHECK(exec_line("fault clear", buf, sizeof buf) == 0);
        CHECK(pf_dev_fault_wifi() == PF_DEV_WIFI_NONE);
        CHECK(pf_dev_fault_wifi_joined(NULL, 0) == 0);
        CHECK(pf_dev_fault_wifi_scan(NULL, 0, NULL, NULL, NULL) == 0);
        CHECK(pf_dev_fault_wifi_connect() == PF_DEV_CONN_OFF);
        CHECK(pf_dev_fault_wifi_connect_ms() == 400);
    }
    CHECK(exec_line("seed boothold", buf, sizeof buf) == 0);
    CHECK(pf_dev_boot_hold() == 1);
    CHECK(exec_line("release", buf, sizeof buf) == 0);
    CHECK(pf_dev_boot_hold() == 0);
    CHECK(exec_line("release", buf, sizeof buf) == 0);
    CHECK(setenv("PF_DEV_SEED", "boothold", 1) == 0);
    CHECK(pf_dev_hook_apply_env_seed() == 0);
    CHECK(pf_dev_boot_hold() == 1);
    CHECK(exec_line("release", buf, sizeof buf) == 0);
    CHECK(pf_dev_boot_hold() == 0);
    unsetenv("PF_DEV_SEED");

    CHECK(exec_line("seed firstboot", buf, sizeof buf) == 0);
    CHECK(pf_store_prefs_get(&prefs) == 0);
    CHECK(prefs.setup_done == 0);
    CHECK(exec_line("seed source none", buf, sizeof buf) == 0);
    CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
    CHECK(nsrc == 0);
    CHECK(exec_line("seed source synology", buf, sizeof buf) == 0);
    nsrc = 0;
    CHECK(pf_store_sources(&src, 1, &nsrc) == 0);
    CHECK(nsrc == 1);
    CHECK(strcmp(src.id, "smithphotos") == 0);
    CHECK(strcmp(src.host, "photos.example.invalid") == 0);
    CHECK(strcmp(src.kind, "synology") == 0);
    {
        char sec[256];
        size_t sn = 0;
        CHECK(pf_config_read("secrets/synology.conf", sec, sizeof sec, &sn) == 0);
        if (sn < sizeof sec) sec[sn] = 0;
        else sec[sizeof sec - 1] = 0;
        CHECK(strstr(sec, "https://smithphotos.quickconnect.to/mo/sharing/Xk4pR2mQe") != NULL);
        CHECK(strstr(sec, "example.invalid") == NULL);
    }
    /* Header contract: healthy only while no syno fault is armed. */
    CHECK(pf_dev_seed_healthy() == 1);
    CHECK(exec_line("fault syno unreachable", buf, sizeof buf) == 0);
    CHECK(pf_dev_seed_healthy() == 0);
    CHECK(exec_line("fault syno ok", buf, sizeof buf) == 0);
    CHECK(pf_dev_seed_healthy() == 0);
    CHECK(exec_line("fault clear", buf, sizeof buf) == 0);
    CHECK(pf_dev_seed_healthy() == 1);
    CHECK(exec_line("seed source nope!", buf, sizeof buf) != 0);
    CHECK(exec_line("seed source", buf, sizeof buf) != 0);
    {
        char photos[384];
        if (pf_tmp_template(photos, sizeof photos, "pf1007-photo-XXXXXX") != 0) photos[0] = 0;
        char parent[384];
        if (pf_tmp_template(parent, sizeof parent, "pf1007-phlp-XXXXXX") != 0) parent[0] = 0;
        char link[80];
        char line[96];
        char json[128];
        FILE *jf;
        int nw;
        CHECK(mkdtemp(photos) != NULL);
        CHECK(chmod(photos, 0755) == 0);
        nw = snprintf(line, sizeof line, "%s\n", photos);
        CHECK(nw > 0 && pf_config_write("photo_dir", line, (size_t)nw, 0) == 0);
        CHECK(exec_line("seed photo", buf, sizeof buf) == 0);
        snprintf(json, sizeof json, "%s/one.land.jpg", photos);
        CHECK(access(json, F_OK) == 0);
        snprintf(json, sizeof json, "%s/one.port.jpg", photos);
        CHECK(access(json, F_OK) == 0);
        snprintf(json, sizeof json, "%s/one.json", photos);
        jf = fopen(json, "r");
        CHECK(jf != NULL);
        if (jf) {
            char jbuf[4096];
            size_t got = fread(jbuf, 1, sizeof jbuf - 1, jf);
            fclose(jf);
            jbuf[got] = 0;
            CHECK(strstr(jbuf, "\"datetime_original\":\"\"") != NULL);
        }
        CHECK(mkdtemp(parent) != NULL);
        snprintf(link, sizeof link, "%s/link", parent);
        CHECK(symlink(photos, link) == 0);
        nw = snprintf(line, sizeof line, "%s\n", link);
        CHECK(nw > 0 && pf_config_write("photo_dir", line, (size_t)nw, 0) == 0);
        CHECK(exec_line("seed photo", buf, sizeof buf) != 0);
        CHECK(strcmp(buf, "err") == 0);
        nw = snprintf(line, sizeof line, "/tmp/pf1007-photo-missing-no\n");
        CHECK(nw > 0 && pf_config_write("photo_dir", line, (size_t)nw, 0) == 0);
        CHECK(exec_line("seed photo", buf, sizeof buf) != 0);
        unlink(json);
        snprintf(json, sizeof json, "%s/one.land.jpg", photos);
        unlink(json);
        snprintf(json, sizeof json, "%s/one.port.jpg", photos);
        unlink(json);
        unlink(link);
        rmdir(photos);
        rmdir(parent);
        pf_config_remove("photo_dir");
    }

    CHECK(setenv("PF_DEV_SEED", "firstboot,source none", 1) == 0);
    CHECK(pf_dev_hook_apply_env_seed() == 0);
    CHECK(pf_store_prefs_get(&prefs) == 0);
    CHECK(prefs.setup_done == 0);
    nsrc = 99;
    CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
    CHECK(nsrc == 0);
    {
        char seedp[160];
        char linkp[180];
        FILE *sf;
        snprintf(seedp, sizeof seedp, "%s/seed.txt", cfg);
        sf = fopen(seedp, "w");
        CHECK(sf != NULL);
        if (sf) {
            fputs("seed source synology\n", sf);
            fclose(sf);
        }
        CHECK(setenv("PF_DEV_SEED", seedp, 1) == 0);
        CHECK(chmod(seedp, 0644) == 0);
        CHECK(pf_dev_hook_apply_env_seed() == 0);
        nsrc = 0;
        CHECK(pf_store_sources(&src, 1, &nsrc) == 0);
        CHECK(nsrc == 1 && strcmp(src.kind, "synology") == 0);
        sf = fopen(seedp, "w");
        CHECK(sf != NULL);
        if (sf) {
            fputs("seed source none\n", sf);
            fclose(sf);
        }
        CHECK(chmod(seedp, 0666) == 0);
        CHECK(pf_dev_hook_apply_env_seed() != 0);
        nsrc = 0;
        CHECK(pf_store_sources(&src, 1, &nsrc) == 0);
        CHECK(nsrc == 1 && strcmp(src.kind, "synology") == 0);
        CHECK(chmod(seedp, 0620) == 0);
        CHECK(pf_dev_hook_apply_env_seed() != 0);
        nsrc = 0;
        CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
        CHECK(nsrc == 1);
        CHECK(chmod(seedp, 0602) == 0);
        CHECK(pf_dev_hook_apply_env_seed() != 0);
        nsrc = 0;
        CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
        CHECK(nsrc == 1);
        CHECK(setenv("PF_DEV_SEED", cfg, 1) == 0);
        CHECK(pf_dev_hook_apply_env_seed() != 0);
        nsrc = 0;
        CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
        CHECK(nsrc == 1);
        CHECK(chmod(seedp, 0600) == 0);
        snprintf(linkp, sizeof linkp, "%s/seed.link", cfg);
        CHECK(symlink(seedp, linkp) == 0);
        CHECK(setenv("PF_DEV_SEED", linkp, 1) == 0);
        CHECK(pf_dev_hook_apply_env_seed() != 0);
        nsrc = 0;
        CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
        CHECK(nsrc == 1);
        CHECK(setenv("PF_DEV_SEED", seedp, 1) == 0);
        CHECK(pf_dev_hook_apply_env_seed() == 0);
        nsrc = 99;
        CHECK(pf_store_sources(NULL, 0, &nsrc) == 0);
        CHECK(nsrc == 0);
    }
    unsetenv("PF_DEV_SEED");
    exec_line("fault clear", buf, sizeof buf);
    {
        char junk[200];
        const char *names[] = {"sources.txt", "prefs.txt", "synology.state", "seed.txt",
                                "seed.link", "secrets/synology.conf"};
        size_t i;
        for (i = 0; i < sizeof names / sizeof names[0]; i++) {
            snprintf(junk, sizeof junk, "%s/%s", cfg, names[i]);
            unlink(junk);
        }
        snprintf(junk, sizeof junk, "%s/secrets", cfg);
        rmdir(junk);
        rmdir(cfg);
    }
    if (saved[0]) pf_config_set_dir(saved);
    {
        char qbuf[2048];
        const char *escaped =
            "{\"screen\":\"02-wifi-list\",\"key\":\"short\",\"wifi\":["
            "{\"i\":0,\"ssid\":\"Example \\\"Net\\\"\",\"sec\":1},"
            "{\"i\":1,\"ssid\":\"a\\\\b\",\"sec\":0},"
            "{\"i\":2,\"ssid\":\"A\\u0009B\",\"sec\":1}]}";
        g_screen_name = "01-welcome";
        g_qnrows = 1;
        memset(&g_qrows[0], 0, sizeof g_qrows[0]);
        snprintf(g_qrows[0].ssid, sizeof g_qrows[0].ssid, "Example Net");
        g_qrows[0].sec = 1;
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strcmp(qbuf, "{\"screen\":\"01-welcome\",\"key\":\"short\"}") == 0);
        g_screen_name = "03-wifi-password";
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strcmp(qbuf, "{\"screen\":\"03-wifi-password\",\"key\":\"short\"}") == 0);
        CHECK(strstr(qbuf, "\"wifi\"") == NULL);
        g_screen_name = "02e-wifi-none";
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strstr(qbuf, "\"wifi\"") == NULL);
        g_screen_name = "02-wifi-list";
        g_qnrows = 0;
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strcmp(qbuf, "{\"screen\":\"02-wifi-list\",\"key\":\"short\",\"wifi\":[]}") == 0);
        memset(g_qrows, 0, sizeof g_qrows);
        snprintf(g_qrows[0].ssid, sizeof g_qrows[0].ssid, "Example \"Net\"");
        g_qrows[0].sec = 1;
        snprintf(g_qrows[1].ssid, sizeof g_qrows[1].ssid, "a\\b");
        g_qrows[1].sec = 0;
        snprintf(g_qrows[2].ssid, sizeof g_qrows[2].ssid, "A\tB");
        g_qrows[2].sec = 5;
        g_qnrows = 3;
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strcmp(qbuf, escaped) == 0);
        g_screen_name = "02-wifi-list-scanning";
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strstr(qbuf, "\"wifi\":[{\"i\":0,\"ssid\":\"Example \\\"Net\\\"\",\"sec\":1}") != NULL);
        g_screen_name = "02-wifi-list-looking";
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strstr(qbuf, "\"ssid\":\"A\\u0009B\",\"sec\":1}") != NULL);
        g_screen_name = "36-settings-wifi";
        CHECK(exec_line("query", qbuf, sizeof qbuf) == 0);
        CHECK(strstr(qbuf, "\"i\":1,\"ssid\":\"a\\\\b\",\"sec\":0") != NULL);
        g_screen_name = "01-welcome";
        g_qnrows = 0;
    }
    test_peer_uid(n, fail, path);
    test_pump_reply_cap(n, fail, path);
    test_eintr_deadline(n, fail, path);
    test_pump_slow_reader(n, fail, path);
    test_slow_action_reply(n, fail, path);
    g_fat_rows = 0;
    g_screen_name = "01-welcome";
    pf_dev_hook_test_set_peer_uid(NULL);
    pf_dev_hook_test_set_sndbuf(0);
    pf_dev_hook_test_set_send_max(0);
    pf_dev_hook_test_set_exec_delay_ms(0);
    pf_dev_hook_stop();
    rmdir(dir);
    {
        char own[384];
        if (pf_tmp_template(own, sizeof own, "pf1007-hookown-XXXXXX") != 0) own[0] = 0;
        char sock[96];
        struct stat st;
        CHECK(mkdtemp(own) != NULL);
        snprintf(sock, sizeof sock, "%s/dev-hook.sock", own);
        CHECK(pf_dev_hook_start(own) == 0);
        CHECK(lstat(sock, &st) == 0 && S_ISSOCK(st.st_mode));
        pf_dev_hook_stop();
        CHECK(lstat(sock, &st) != 0);
        rmdir(own);
    }
    {
        char rep[384];
        if (pf_tmp_template(rep, sizeof rep, "pf1007-hookrep-XXXXXX") != 0) rep[0] = 0;
        char sock[96];
        struct stat before, after;
        struct sockaddr_un addr;
        int fd = -1;
        CHECK(mkdtemp(rep) != NULL);
        snprintf(sock, sizeof sock, "%s/dev-hook.sock", rep);
        CHECK(pf_dev_hook_start(rep) == 0);
        CHECK(unlink(sock) == 0);
        fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        CHECK(fd >= 0);
        memset(&before, 0, sizeof before);
        memset(&after, 0, sizeof after);
        if (fd >= 0) {
            memset(&addr, 0, sizeof addr);
            addr.sun_family = AF_UNIX;
            snprintf(addr.sun_path, sizeof addr.sun_path, "%s", sock);
            CHECK(bind(fd, (struct sockaddr *)&addr, sizeof addr) == 0);
            CHECK(lstat(sock, &before) == 0 && S_ISSOCK(before.st_mode));
        }
        pf_dev_hook_stop();
        if (fd >= 0 && before.st_ino != 0) {
            CHECK(lstat(sock, &after) == 0);
            CHECK(S_ISSOCK(after.st_mode));
            CHECK(after.st_dev == before.st_dev && after.st_ino == before.st_ino);
            unlink(sock);
        }
        if (fd >= 0) close(fd);
        rmdir(rep);
    }
    {
        char fil[384];
        if (pf_tmp_template(fil, sizeof fil, "pf1007-hookfil-XXXXXX") != 0) fil[0] = 0;
        char sock[96];
        struct stat before, after;
        FILE *f;
        CHECK(mkdtemp(fil) != NULL);
        snprintf(sock, sizeof sock, "%s/dev-hook.sock", fil);
        CHECK(pf_dev_hook_start(fil) == 0);
        CHECK(unlink(sock) == 0);
        f = fopen(sock, "w");
        CHECK(f != NULL);
        if (f) fclose(f);
        memset(&before, 0, sizeof before);
        memset(&after, 0, sizeof after);
        CHECK(lstat(sock, &before) == 0 && S_ISREG(before.st_mode));
        pf_dev_hook_stop();
        if (before.st_ino != 0) {
            CHECK(lstat(sock, &after) == 0);
            CHECK(S_ISREG(after.st_mode));
            CHECK(after.st_dev == before.st_dev && after.st_ino == before.st_ino);
        }
        unlink(sock);
        rmdir(fil);
    }
    {
        char saved_run[512];
        char priv1[256];
        char priv2[256];
        char good[384];
        if (pf_tmp_template(good, sizeof good, "pf1007-runok-XXXXXX") != 0) good[0] = 0;
        char link[300];
        char file[300];
        const char *env;
        const char *old = getenv("PF_RUN_DIR");
        const char *old_xdg = getenv("XDG_RUNTIME_DIR");
        char saved_xdg[512];
        struct stat st;
        FILE *nf;
        saved_run[0] = 0;
        saved_xdg[0] = 0;
        if (old) snprintf(saved_run, sizeof saved_run, "%s", old ? old : "");
        if (old_xdg) snprintf(saved_xdg, sizeof saved_xdg, "%s", old_xdg);
        unsetenv("XDG_RUNTIME_DIR");
        unsetenv("PF_RUN_DIR");
        CHECK(pf_dev_hook_prepare_run() == 0);
        env = getenv("PF_RUN_DIR");
        CHECK(env != NULL && strcmp(env, "/tmp/pf1007-run") != 0);
        CHECK(env != NULL && strncmp(env, "/tmp/pf1007-run-", 16) == 0);
        snprintf(priv1, sizeof priv1, "%s", env ? env : "");
        CHECK(lstat(priv1, &st) == 0);
        CHECK(S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode));
        CHECK(st.st_uid == geteuid());
        CHECK((st.st_mode & 0777) == 0700);
        unsetenv("PF_RUN_DIR");
        CHECK(pf_dev_hook_prepare_run() == 0);
        env = getenv("PF_RUN_DIR");
        snprintf(priv2, sizeof priv2, "%s", env ? env : "");
        CHECK(priv2[0] && strcmp(priv1, priv2) != 0);
        rmdir(priv1);
        rmdir(priv2);
        CHECK(mkdtemp(good) != NULL);
        CHECK(chmod(good, 0755) == 0);
        CHECK(setenv("PF_RUN_DIR", good, 1) == 0);
        CHECK(pf_dev_hook_prepare_run() != 0);
        CHECK(chmod(good, 0700) == 0);
        CHECK(pf_dev_hook_prepare_run() == 0);
        CHECK(strcmp(getenv("PF_RUN_DIR"), good) == 0);
        snprintf(link, sizeof link, "%s/link", good);
        CHECK(symlink(good, link) == 0);
        CHECK(setenv("PF_RUN_DIR", link, 1) == 0);
        CHECK(pf_dev_hook_prepare_run() != 0);
        unlink(link);
        snprintf(file, sizeof file, "%s/notdir", good);
        nf = fopen(file, "w");
        CHECK(nf != NULL);
        if (nf) fclose(nf);
        CHECK(chmod(file, 0700) == 0);
        CHECK(setenv("PF_RUN_DIR", file, 1) == 0);
        CHECK(pf_dev_hook_prepare_run() != 0);
        unlink(file);
        CHECK(setenv("PF_RUN_DIR", "/tmp/pf1007-run-missing-no-such", 1) == 0);
        CHECK(pf_dev_hook_prepare_run() != 0);
        CHECK(lstat("/tmp/pf1007-run-missing-no-such", &st) != 0);
        rmdir(good);
        {
            char xdg[384];
            if (pf_tmp_template(xdg, sizeof xdg, "pf1007-xdg-XXXXXX") != 0) xdg[0] = 0;
            char xbad[384];
            if (pf_tmp_template(xbad, sizeof xbad, "pf1007-xdgw-XXXXXX") != 0) xbad[0] = 0;
            char parent[384];
            if (pf_tmp_template(parent, sizeof parent, "pf1007-xdgp-XXXXXX") != 0) parent[0] = 0;
            char link[80];
            CHECK(mkdtemp(xdg) != NULL);
            CHECK(chmod(xdg, 0700) == 0);
            unsetenv("PF_RUN_DIR");
            CHECK(setenv("XDG_RUNTIME_DIR", xdg, 1) == 0);
            CHECK(pf_dev_hook_prepare_run() == 0);
            env = getenv("PF_RUN_DIR");
            CHECK(env != NULL && strncmp(env, xdg, strlen(xdg)) == 0);
            CHECK(env != NULL && strstr(env, "/pf1007-run-") != NULL);
            CHECK(lstat(env, &st) == 0);
            CHECK(S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode));
            CHECK(st.st_uid == geteuid());
            CHECK((st.st_mode & 0777) == 0700);
            rmdir(env);
            CHECK(mkdtemp(parent) != NULL);
            snprintf(link, sizeof link, "%s/link", parent);
            CHECK(symlink(xdg, link) == 0);
            unsetenv("PF_RUN_DIR");
            CHECK(setenv("XDG_RUNTIME_DIR", link, 1) == 0);
            CHECK(pf_dev_hook_prepare_run() != 0);
            CHECK(getenv("PF_RUN_DIR") == NULL);
            CHECK(mkdtemp(xbad) != NULL);
            CHECK(chmod(xbad, 0755) == 0);
            unsetenv("PF_RUN_DIR");
            CHECK(setenv("XDG_RUNTIME_DIR", xbad, 1) == 0);
            CHECK(pf_dev_hook_prepare_run() != 0);
            CHECK(getenv("PF_RUN_DIR") == NULL);
            unsetenv("XDG_RUNTIME_DIR");
            unsetenv("PF_RUN_DIR");
            CHECK(pf_dev_hook_prepare_run() == 0);
            env = getenv("PF_RUN_DIR");
            CHECK(env != NULL && strncmp(env, "/tmp/pf1007-run-", 16) == 0);
            rmdir(env);
            unlink(link);
            rmdir(parent);
            rmdir(xdg);
            rmdir(xbad);
        }
        if (saved_run[0]) CHECK(setenv("PF_RUN_DIR", saved_run, 1) == 0);
        else unsetenv("PF_RUN_DIR");
        if (saved_xdg[0]) CHECK(setenv("XDG_RUNTIME_DIR", saved_xdg, 1) == 0);
        else unsetenv("XDG_RUNTIME_DIR");
    }
#undef CHECK
}
