#define _GNU_SOURCE
#include "dev_hook.h"

#include "config.h"
#include "store.h"
#include "src/sources/synology.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int g_x, g_y, g_taps;
static char g_text[64];
static char g_how[16];
static int g_hn, g_hdown, g_hup, g_hx, g_hy;
static const char *g_screen_name = "01-welcome";
static const char *screen_fn(void) { return g_screen_name; }
static pf_dev_hook_wifi_row_t g_qrows[8];
static int g_qnrows;
static int wifi_rows_fn(pf_dev_hook_wifi_row_t *out, int cap) {
    int i, n = g_qnrows;
    if (!out || cap <= 0) return 0;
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

static int has_text(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    return strstr(hay, needle) != NULL;
}

static void drain_text(void) {
    while (pf_dev_hook_text_pending()) pf_dev_hook_text_pop();
}

static int queue_is(const char *s) {
    size_t i, n = s ? strlen(s) : 0;
    unsigned char c;
    for (i = 0; i < n; i++) {
        if (!pf_dev_hook_text_peek(&c) || c != (unsigned char)s[i]) return 0;
        pf_dev_hook_text_pop();
    }
    return !pf_dev_hook_text_pending();
}

static int hook_log_begin(const char *path, int *saved) {
    int fd;
    *saved = -1;
    fd = open(path, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    *saved = dup(STDERR_FILENO);
    if (*saved < 0 || dup2(fd, STDERR_FILENO) < 0) {
        close(fd);
        if (*saved >= 0) close(*saved);
        *saved = -1;
        return -1;
    }
    close(fd);
    return 0;
}

static void hook_log_end(int saved) {
    if (saved < 0) return;
    dup2(saved, STDERR_FILENO);
    close(saved);
}

/* Runs out/bin/hookc. dir NULL unsets PF_RUN_DIR in the child. */
static int hookc_run(const char *dir, char *const av[], const void *in, size_t in_n,
                     char *out, size_t out_cap, char *err, size_t err_cap, int *code) {
    int pin[2] = {-1, -1};
    int pout[2] = {-1, -1};
    int perr[2] = {-1, -1};
    pid_t pid;
    size_t no = 0, ne = 0;
    int out_eof = 0, err_eof = 0, done = 0;
    time_t deadline;
    if (!out || out_cap < 2 || !err || err_cap < 2 || !av || !code) return -1;
    out[0] = 0;
    err[0] = 0;
    *code = 128;
    if (pipe(pin) != 0 || pipe(pout) != 0 || pipe(perr) != 0) return -1;
    pid = fork();
    if (pid < 0) {
        close(pin[0]);
        close(pin[1]);
        close(pout[0]);
        close(pout[1]);
        close(perr[0]);
        close(perr[1]);
        return -1;
    }
    if (pid == 0) {
        if (dup2(pin[0], STDIN_FILENO) < 0) _exit(127);
        if (dup2(pout[1], STDOUT_FILENO) < 0) _exit(127);
        if (dup2(perr[1], STDERR_FILENO) < 0) _exit(127);
        close(pin[0]);
        close(pin[1]);
        close(pout[0]);
        close(pout[1]);
        close(perr[0]);
        close(perr[1]);
        if (!dir || !dir[0]) unsetenv("PF_RUN_DIR");
        else if (setenv("PF_RUN_DIR", dir, 1) != 0) _exit(127);
        execv("out/bin/hookc", av);
        _exit(127);
    }
    close(pin[0]);
    close(pout[1]);
    close(perr[1]);
    fcntl(pout[0], F_SETFL, O_NONBLOCK);
    fcntl(perr[0], F_SETFL, O_NONBLOCK);
    if (in && in_n) {
        const char *p = in;
        size_t off = 0;
        while (off < in_n) {
            ssize_t w = write(pin[1], p + off, in_n - off);
            if (w < 0 && errno == EINTR) continue;
            if (w <= 0) break;
            off += (size_t)w;
        }
    }
    close(pin[1]);
    deadline = time(NULL) + 3;
    while (time(NULL) <= deadline) {
        struct pollfd pf[2];
        int np = 0;
        if (!out_eof) {
            pf[np].fd = pout[0];
            pf[np].events = POLLIN;
            np++;
        }
        if (!err_eof) {
            pf[np].fd = perr[0];
            pf[np].events = POLLIN;
            np++;
        }
        if (np) poll(pf, (nfds_t)np, 20);
        if (!out_eof && no + 1 < out_cap) {
            ssize_t r = read(pout[0], out + no, out_cap - 1 - no);
            if (r > 0) {
                no += (size_t)r;
                out[no] = 0;
            } else if (r == 0) {
                out_eof = 1;
            }
        }
        if (!err_eof && ne + 1 < err_cap) {
            ssize_t r = read(perr[0], err + ne, err_cap - 1 - ne);
            if (r > 0) {
                ne += (size_t)r;
                err[ne] = 0;
            } else if (r == 0) {
                err_eof = 1;
            }
        }
        pf_dev_hook_pump();
        if (!done) {
            int st = 0;
            pid_t w = waitpid(pid, &st, WNOHANG);
            if (w == pid) {
                done = 1;
                *code = WIFEXITED(st) ? WEXITSTATUS(st) : 128;
            }
        } else if (out_eof && err_eof) {
            break;
        }
        if (done && out_eof && err_eof) break;
    }
    if (!done) {
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        *code = 128;
    }
    close(pout[0]);
    close(perr[0]);
    return 0;
}

void test_dev_hook(int *n, int *fail) {
    char dir[] = "/tmp/pf1007-hook-XXXXXX";
    char cfg[] = "/tmp/pf1007-seed-XXXXXX";
    char saved[512];
    char path[160];
    char buf[512];
    char big[300];
    unsigned char ch = 0;
    int st;
    be_prefs_t prefs;
    be_source_t src;
    int nsrc = 0;
#define CHECK(cond) do { \
    (*n)++; \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); \
        (*fail)++; \
    } \
} while (0)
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
        char dir2[] = "/tmp/pf1007-hookm-XXXXXX";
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
        char photos[] = "/tmp/pf1007-photo-XXXXXX";
        char parent[] = "/tmp/pf1007-phlp-XXXXXX";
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
    {
        char out[512];
        char err[512];
        char logp[180];
        char passp[180];
        char log[1024];
        char qs[257];
        const char *secret = "example-pass-123";
        char arg0[] = "hookc";
        char arg_text[] = "text";
        char arg_dash[] = "-";
        char arg_file[] = "-f";
        char arg_query[] = "query";
        char arg_extra[] = "extra";
        char *av_in[] = {arg0, arg_text, arg_dash, NULL};
        char *av_file[] = {arg0, arg_text, arg_file, passp, NULL};
        char *av_query[] = {arg0, arg_query, NULL};
        char *av_usage[] = {arg0, NULL};
        char *av_extra[] = {arg0, arg_text, arg_dash, arg_extra, NULL};
        int code = 0;
        int saved = -1;
        int rc;
        FILE *pf;
        FILE *lf;
        size_t ln;
        drain_text();
        snprintf(logp, sizeof logp, "%s/hook.log", dir);
        snprintf(passp, sizeof passp, "%s/pass", dir);
        saved = -1;
        CHECK(hook_log_begin(logp, &saved) == 0);
        rc = hookc_run(dir, av_in, secret, strlen(secret), out, sizeof out, err, sizeof err, &code);
        hook_log_end(saved);
        CHECK(rc == 0 && code == 0);
        CHECK(strcmp(out, "ok\n") == 0);
        CHECK(strcmp(err, "") == 0);
        CHECK(!has_text(out, secret));
        CHECK(!has_text(err, secret));
        log[0] = 0;
        lf = fopen(logp, "r");
        CHECK(lf != NULL);
        if (lf) {
            ln = fread(log, 1, sizeof log - 1, lf);
            log[ln] = 0;
            fclose(lf);
        }
        CHECK(!has_text(log, secret));
        CHECK(queue_is(secret));
        drain_text();
        pf = fopen(passp, "w");
        CHECK(pf != NULL);
        if (pf) {
            fputs(secret, pf);
            fputc('\n', pf);
            fclose(pf);
        }
        CHECK(chmod(passp, 0600) == 0);
        saved = -1;
        CHECK(hook_log_begin(logp, &saved) == 0);
        rc = hookc_run(dir, av_file, NULL, 0, out, sizeof out, err, sizeof err, &code);
        hook_log_end(saved);
        CHECK(rc == 0 && code == 0);
        CHECK(strcmp(out, "ok\n") == 0);
        CHECK(strcmp(err, "") == 0);
        CHECK(!has_text(out, secret));
        CHECK(!has_text(err, secret));
        log[0] = 0;
        lf = fopen(logp, "r");
        CHECK(lf != NULL);
        if (lf) {
            ln = fread(log, 1, sizeof log - 1, lf);
            log[ln] = 0;
            fclose(lf);
        }
        CHECK(!has_text(log, secret));
        CHECK(queue_is(secret));
        drain_text();
        unlink(passp);
        {
            const char *bad = "example-pass-123\nEXTRA";
            rc = hookc_run(dir, av_in, bad, strlen(bad), out, sizeof out, err, sizeof err, &code);
            CHECK(rc == 0 && code != 0);
            CHECK(strcmp(err, "hookc: text rejected\n") == 0);
            CHECK(strcmp(out, "") == 0);
            CHECK(!has_text(out, secret));
            CHECK(!has_text(err, secret));
            CHECK(!has_text(err, "EXTRA"));
            CHECK(!pf_dev_hook_text_pending());
        }
        pf = fopen(passp, "w");
        CHECK(pf != NULL);
        if (pf) {
            fputs(secret, pf);
            fputs("\n\n", pf);
            fclose(pf);
        }
        rc = hookc_run(dir, av_file, NULL, 0, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code != 0);
        CHECK(strcmp(err, "hookc: text rejected\n") == 0);
        CHECK(!has_text(err, secret));
        CHECK(!pf_dev_hook_text_pending());
        unlink(passp);
        memset(qs, 'Q', 257);
        rc = hookc_run(dir, av_in, qs, 257, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code != 0);
        CHECK(strcmp(err, "hookc: text rejected\n") == 0);
        CHECK(strcmp(out, "") == 0);
        CHECK(!pf_dev_hook_text_pending());
        qs[256] = '\n';
        rc = hookc_run(dir, av_in, qs, 257, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code == 0);
        CHECK(strcmp(out, "ok\n") == 0);
        CHECK(strcmp(err, "") == 0);
        qs[256] = 0;
        CHECK(queue_is(qs));
        drain_text();
        g_screen_name = "01-welcome";
        rc = hookc_run(dir, av_query, NULL, 0, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code == 0);
        CHECK(strcmp(out, "{\"screen\":\"01-welcome\",\"key\":\"short\"}\n") == 0);
        rc = hookc_run(NULL, av_query, NULL, 0, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code != 0);
        CHECK(strcmp(err, "hookc: PF_RUN_DIR is unset\n") == 0);
        rc = hookc_run(dir, av_usage, NULL, 0, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code != 0);
        CHECK(strcmp(err, "hookc: usage\n") == 0);
        rc = hookc_run(dir, av_extra, NULL, 0, out, sizeof out, err, sizeof err, &code);
        CHECK(rc == 0 && code != 0);
        CHECK(strcmp(err, "hookc: usage\n") == 0);
        unlink(logp);
        unlink(passp);
    }
    pf_dev_hook_stop();
    rmdir(dir);
    {
        char saved_run[512];
        char priv1[256];
        char priv2[256];
        char good[] = "/tmp/pf1007-runok-XXXXXX";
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
            char xdg[] = "/tmp/pf1007-xdg-XXXXXX";
            char xbad[] = "/tmp/pf1007-xdgw-XXXXXX";
            char parent[] = "/tmp/pf1007-xdgp-XXXXXX";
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
