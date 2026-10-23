/* Host client for $PF_RUN_DIR/dev-hook.sock. Not installed on the frame. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* TEXT_CAP in platform/dev_hook.c. A password is not a command-line argument. */
enum { TEXT_CAP = 256, LINE_CAP = 1024, REPLY_CAP = 8192 };

static void fail(const char *msg) {
    fprintf(stderr, "hookc: %s\n", msg);
    exit(1);
}

/* 0 ok, -1 read error, -2 rejected. Strips one trailing newline. */
static int read_payload(int fd, char *buf, size_t *out_n) {
    size_t n = 0;
    size_t i;
    while (n < (size_t)TEXT_CAP + 1) {
        ssize_t r = read(fd, buf + n, (size_t)TEXT_CAP + 1 - n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) break;
        n += (size_t)r;
    }
    if (n == (size_t)TEXT_CAP + 1) {
        char extra;
        ssize_t r;
        do {
            r = read(fd, &extra, 1);
        } while (r < 0 && errno == EINTR);
        if (r < 0) return -1;
        if (r > 0) return -2;
    }
    if (n > 0 && buf[n - 1] == '\n') n--;
    if (n > TEXT_CAP) return -2;
    for (i = 0; i < n; i++) {
        if (buf[i] == '\n' || buf[i] == '\0') return -2;
    }
    buf[n] = 0;
    *out_n = n;
    return 0;
}

static int load_text(int from_file, const char *path, char *payload, size_t *n) {
    int fd = STDIN_FILENO;
    int rc;
    if (from_file) {
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
    }
    rc = read_payload(fd, payload, n);
    if (from_file) close(fd);
    return rc;
}

static int write_all(int fd, const char *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, buf + off, n - off);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (w == 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

static int read_reply(int fd, char *buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (r == 0) break;
        buf[n++] = c;
        if (c == '\n') break;
    }
    buf[n] = 0;
    return (int)n;
}

int main(int argc, char **argv) {
    char payload[TEXT_CAP + 2];
    char line[LINE_CAP];
    char reply[REPLY_CAP];
    char path[108];
    const char *run;
    size_t nline = 0;
    int fd;
    struct sockaddr_un addr;
    int rn;
    if (argc < 2) fail("usage");
    if (strcmp(argv[1], "text") == 0 && argc >= 3 &&
        (strcmp(argv[2], "-") == 0 || strcmp(argv[2], "-f") == 0)) {
        size_t pn = 0;
        int rc;
        int file = strcmp(argv[2], "-f") == 0;
        if (file) {
            if (argc != 4 || !argv[3][0]) fail("usage");
        } else if (argc != 3) {
            fail("usage");
        }
        rc = load_text(file, file ? argv[3] : NULL, payload, &pn);
        if (rc == -2) fail("text rejected");
        if (rc != 0) fail("cannot read text");
        if (pn + 6 >= sizeof line) fail("text rejected");
        memcpy(line, "text ", 5);
        if (pn) memcpy(line + 5, payload, pn);
        line[5 + pn] = '\n';
        nline = 6 + pn;
    } else {
        int i;
        for (i = 1; i < argc; i++) {
            size_t k = strlen(argv[i]);
            if (nline && nline + 1 >= sizeof line) fail("usage");
            if (nline) line[nline++] = ' ';
            if (nline + k >= sizeof line) fail("usage");
            memcpy(line + nline, argv[i], k);
            nline += k;
        }
        if (nline + 1 >= sizeof line) fail("usage");
        line[nline++] = '\n';
    }
    run = getenv("PF_RUN_DIR");
    if (!run || !run[0]) fail("PF_RUN_DIR is unset");
    if (strlen(run) + strlen("/dev-hook.sock") >= sizeof path) fail("cannot connect");
    snprintf(path, sizeof path, "%s/dev-hook.sock", run);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) fail("cannot connect");
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        fail("cannot connect");
    }
    if (write_all(fd, line, nline) != 0) {
        close(fd);
        fail("cannot connect");
    }
    rn = read_reply(fd, reply, sizeof reply);
    close(fd);
    if (rn < 0) fail("cannot connect");
    if (rn > 0 && write_all(STDOUT_FILENO, reply, (size_t)rn) != 0) fail("cannot connect");
    if (rn == 0 || reply[rn - 1] != '\n') {
        if (write_all(STDOUT_FILENO, "\n", 1) != 0) fail("cannot connect");
    }
    return 0;
}
