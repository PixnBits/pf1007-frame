/* Add SD partition 3 with BLKPG_ADD_PARTITION. First-party, no third-party code.
 * Independently resolves the PF1007 SD. Refuses any other device or partition.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef BLKPG
#define BLKPG _IO(0x12, 105)
#endif
#ifndef BLKPG_ADD_PARTITION
#define BLKPG_ADD_PARTITION 1
#endif

#define PF_ADDP3_PNO 3
#define PF_ADDP3_START_SEC 2295808u /* PF_P3_START in mbr-layout.env */
#define PF_ADDP3_TYPE 0x83u
#define PF_ADDP3_MBR 512
#define PF_ADDP3_SLOT 2

struct blkpg_ioctl_arg {
    int op;
    int flags;
    int datalen;
    void *data;
};

struct blkpg_partition {
    long long start;
    long long length;
    int pno;
    char devname[64];
    char volname[64];
};

static const char *sys_root(void)
{
#ifdef PF_ADDP3_TEST
    const char *s = getenv("PF_SYSFS");

    if (s != NULL && s[0] != '\0') {
        return s;
    }
#endif
    return "/sys";
}

static const char *proc_root(void)
{
#ifdef PF_ADDP3_TEST
    const char *s = getenv("PF_PROC");

    if (s != NULL && s[0] != '\0') {
        return s;
    }
#endif
    return "/proc";
}

static const char *dev_root(void)
{
#ifdef PF_ADDP3_TEST
    const char *s = getenv("PF_DEV_ROOT");

    if (s != NULL && s[0] != '\0') {
        return s;
    }
#endif
    return "/dev";
}

static void say(const char *msg)
{
    ssize_t wr;

    wr = write(STDERR_FILENO, msg, strlen(msg));
    if (wr < 0) {
        return;
    }
    wr = write(STDERR_FILENO, "\n", 1);
    if (wr < 0) {
        return;
    }
}

static int is_whole_mmcblk(const char *base)
{
    /* mutation-anchor: addp3-whole-disk */
    size_t n;

    if (strncmp(base, "mmcblk", 6) != 0) {
        return 0;
    }
    n = 6;
    if (base[n] < '0' || base[n] > '9') {
        return 0;
    }
    n++;
    if (base[n] >= '0' && base[n] <= '9') {
        n++;
    }
    return base[n] == '\0';
    /* mutation-anchor: addp3-whole-disk-end */
}

static int read_small(const char *path, char *buf, size_t cap)
{
    int fd;
    ssize_t n;

    if (path == NULL || buf == NULL || cap < 2) {
        return -1;
    }
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        return -1;
    }
    n = read(fd, buf, cap - 1);
    (void)close(fd);
    if (n <= 0) {
        return -1;
    }
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == '\0')) {
        n--;
        buf[n] = '\0';
    }
    return 0;
}

static int dt_is_pf1007(void)
{
    /* mutation-anchor: addp3-dt */
    char path[256];
    char buf[256];
    const char *p;
    int n;

    n = snprintf(path, sizeof(path), "%s/device-tree/compatible", proc_root());
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    if (read_small(path, buf, sizeof(buf)) != 0) {
        return 0;
    }
    p = buf;
    while ((size_t)(p - buf) < sizeof(buf)) {
        if (strcmp(p, "pixnbits,pf1007") == 0) {
            return 1;
        }
        if (p[0] == '\0') {
            break;
        }
        p += strlen(p) + 1;
        if ((size_t)(p - buf) >= sizeof(buf)) {
            break;
        }
    }
    return strstr(buf, "pixnbits,pf1007") != NULL;
    /* mutation-anchor: addp3-dt-end */
}

static int link_is_sd_host(const char *link)
{
    if (link == NULL || link[0] == '\0') {
        return 0;
    }
    /* mutation-anchor: addp3-ctl-emmc */
    if (strstr(link, "1c11000.mmc") != NULL || strstr(link, "1c10000.mmc") != NULL) {
        return 0;
    }
    /* mutation-anchor: addp3-ctl-emmc-end */
    /* mutation-anchor: addp3-ctl-sd */
    return strstr(link, "1c0f000.mmc") != NULL;
    /* mutation-anchor: addp3-ctl-sd-end */
}

static int sysfs_is_sd(const char *base, char *linkbuf, size_t linkcap)
{
    char path[384];
    char typ[32];
    char link[PATH_MAX];
    int n;

    n = snprintf(path, sizeof(path), "%s/block/%s/device/type", sys_root(), base);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    if (read_small(path, typ, sizeof(typ)) != 0) {
        return 0;
    }
    /* mutation-anchor: addp3-type-sd */
    if (strcmp(typ, "SD") != 0) {
        return 0;
    }
    /* mutation-anchor: addp3-type-sd-end */
    n = snprintf(path, sizeof(path), "%s/block/%s/device", sys_root(), base);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        return 0;
    }
    memset(link, 0, sizeof(link));
    if (realpath(path, link) == NULL) {
        return 0;
    }
    if (!link_is_sd_host(link)) {
        return 0;
    }
    if (linkbuf != NULL && linkcap > 0) {
        strncpy(linkbuf, link, linkcap - 1);
        linkbuf[linkcap - 1] = '\0';
    }
    return 1;
}

static int resolve_sd(char *name, size_t namelen)
{
    char dirpath[384];
    char found[32];
    DIR *dp;
    struct dirent *de;
    int n;
    int hits = 0;

    if (name == NULL || namelen < 8) {
        return -1;
    }
    name[0] = '\0';
    found[0] = '\0';
    n = snprintf(dirpath, sizeof(dirpath), "%s/block", sys_root());
    if (n < 0 || (size_t)n >= sizeof(dirpath)) {
        return -1;
    }
    dp = opendir(dirpath);
    if (dp == NULL) {
        return -1;
    }
    while ((de = readdir(dp)) != NULL) {
        if (!is_whole_mmcblk(de->d_name)) {
            continue;
        }
        if (!sysfs_is_sd(de->d_name, NULL, 0)) {
            continue;
        }
        hits++;
        if (hits == 1) {
            if (strlen(de->d_name) >= sizeof(found)) {
                closedir(dp);
                return -1;
            }
            memcpy(found, de->d_name, strlen(de->d_name) + 1);
        }
    }
    closedir(dp);
    /* mutation-anchor: addp3-resolve-one */
    if (hits != 1) {
        return -1;
    }
    /* mutation-anchor: addp3-resolve-one-end */
    if (strlen(found) >= namelen) {
        return -1;
    }
    memcpy(name, found, strlen(found) + 1);
    return 0;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

static int read_p3(int fd, uint32_t *start, uint32_t *size)
{
    unsigned char mbr[PF_ADDP3_MBR];
    const unsigned char *ent;
    ssize_t n;

    if (lseek(fd, 0, SEEK_SET) < 0) {
        return -1;
    }
    n = read(fd, mbr, sizeof(mbr));
    if (n != (ssize_t)sizeof(mbr)) {
        return -1;
    }
    if (mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return -1;
    }
    ent = mbr + 446 + PF_ADDP3_SLOT * 16;
    /* mutation-anchor: addp3-mbr-type */
    if (ent[4] != PF_ADDP3_TYPE || ent[0] != 0) {
        return -1;
    }
    /* mutation-anchor: addp3-mbr-type-end */
    *start = le32(ent + 8);
    *size = le32(ent + 12);
    /* mutation-anchor: addp3-mbr-start */
    if (*start != PF_ADDP3_START_SEC || *size == 0) {
        return -1;
    }
    /* mutation-anchor: addp3-mbr-start-end */
    if (*start > (UINT32_MAX - *size)) {
        return -1;
    }
    return 0;
}

#ifdef PF_ADDP3_TEST
static int pf_addp3_test_ioctl(int fd, unsigned long req, struct blkpg_ioctl_arg *arg)
{
    const char *logp;
    const char *fail;
    FILE *f;
    struct blkpg_partition *part;

    (void)fd;
    logp = getenv("PF_ADDP3_IOCTL_LOG");
    part = (arg != NULL) ? (struct blkpg_partition *)arg->data : NULL;
    if (logp != NULL && logp[0] != '\0' && arg != NULL && part != NULL) {
        f = fopen(logp, "w");
        if (f != NULL) {
            fprintf(f, "req=%lu op=%d pno=%d start=%lld length=%lld\n",
                req, arg->op, part->pno, part->start, part->length);
            (void)fclose(f);
        }
    }
    fail = getenv("PF_ADDP3_IOCTL_FAIL");
    if (fail != NULL && fail[0] == '1') {
        errno = EBUSY;
        return -1;
    }
    return 0;
}
#endif

static int add_partition(int fd, uint64_t start_bytes, uint64_t length_bytes)
{
    struct blkpg_partition part;
    struct blkpg_ioctl_arg arg;
    int rc;

    memset(&part, 0, sizeof(part));
    part.start = (long long)start_bytes;
    part.length = (long long)length_bytes;
    /* mutation-anchor: addp3-pno */
    part.pno = PF_ADDP3_PNO;
    /* mutation-anchor: addp3-pno-end */
    memset(&arg, 0, sizeof(arg));
    /* mutation-anchor: addp3-ioctl-add */
    arg.op = BLKPG_ADD_PARTITION;
    /* mutation-anchor: addp3-ioctl-add-end */
    arg.datalen = (int)sizeof(part);
    arg.data = &part;
#ifdef PF_ADDP3_TEST
    rc = pf_addp3_test_ioctl(fd, (unsigned long)BLKPG, &arg);
#else
    rc = ioctl(fd, BLKPG, &arg);
#endif
    if (rc != 0 && errno == EEXIST) {
        return 0;
    }
    return rc;
}

int main(int argc, char **argv)
{
    char name[32];
    char want[96];
    char path[96];
    struct stat st;
    uint32_t start = 0;
    uint32_t size = 0;
    uint64_t start_b;
    uint64_t len_b;
    int fd;
    int n;

    if (argc > 2) {
        say("addp3: refuse extra arguments");
        return 1;
    }
    if (argc == 2 && (argv[1][0] == '\0' || argv[1][0] == '-')) {
        say("addp3: refuse argument");
        return 1;
    }
    if (!dt_is_pf1007()) {
        say("addp3: refuse host");
        return 1;
    }
    if (resolve_sd(name, sizeof(name)) != 0) {
        say("addp3: refuse device");
        return 1;
    }
    n = snprintf(want, sizeof(want), "%s/%s", dev_root(), name);
    if (n < 0 || (size_t)n >= sizeof(want)) {
        say("addp3: refuse device");
        return 1;
    }
    /* mutation-anchor: addp3-resolve-match */
    if (argc == 2 && strcmp(argv[1], want) != 0) {
        say("addp3: refuse device");
        return 1;
    }
    /* mutation-anchor: addp3-resolve-match-end */
    n = snprintf(path, sizeof(path), "%s/%s", dev_root(), name);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        say("addp3: refuse device");
        return 1;
    }
    fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        say("addp3: refuse open");
        return 1;
    }
    if (fstat(fd, &st) != 0) {
        (void)close(fd);
        say("addp3: refuse stat");
        return 1;
    }
    /* mutation-anchor: addp3-blk */
#ifdef PF_ADDP3_TEST
    if (getenv("PF_ADDP3_ALLOW_REG") == NULL || getenv("PF_ADDP3_ALLOW_REG")[0] != '1') {
        if (!S_ISBLK(st.st_mode)) {
            (void)close(fd);
            say("addp3: refuse not-block");
            return 1;
        }
    }
#else
    if (!S_ISBLK(st.st_mode)) {
        (void)close(fd);
        say("addp3: refuse not-block");
        return 1;
    }
#endif
    /* mutation-anchor: addp3-blk-end */
    if (read_p3(fd, &start, &size) != 0) {
        (void)close(fd);
        say("addp3: refuse p3");
        return 1;
    }
    start_b = (uint64_t)start * 512ull;
    len_b = (uint64_t)size * 512ull;
    if (add_partition(fd, start_b, len_b) != 0) {
        (void)close(fd);
        say("addp3: ioctl failed");
        return 2;
    }
    (void)close(fd);
    return 0;
}
