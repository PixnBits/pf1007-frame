/* First-party FAT16 image formatter and 8.3/LFN file writer.
 * Checked 64-bit arithmetic. Regular files only. No mount.
 */
#define _POSIX_C_SOURCE 200809L
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int add_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a > UINT64_MAX - b) {
        return -1;
    }
    *out = a + b;
    return 0;
}

static int mul_u64(uint64_t a, uint64_t b, uint64_t *out)
{
    if (a != 0 && b > UINT64_MAX / a) {
        return -1;
    }
    *out = a * b;
    return 0;
}

static void wr16(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void wr32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static uint16_t rd16(const unsigned char *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int pwrite_all(int fd, const void *buf, size_t n, uint64_t off)
{
    const unsigned char *p = buf;
    size_t got = 0;
    while (got < n) {
        ssize_t w = pwrite(fd, p + got, n - got, (off_t)(off + got));
        if (w <= 0) {
            return -1;
        }
        got += (size_t)w;
    }
    return 0;
}

static int pread_all(int fd, void *buf, size_t n, uint64_t off)
{
    unsigned char *p = buf;
    size_t got = 0;
    while (got < n) {
        ssize_t r = pread(fd, p + got, n - got, (off_t)(off + got));
        if (r <= 0) {
            return -1;
        }
        got += (size_t)r;
    }
    return 0;
}

typedef struct {
    int fd;
    uint64_t size;
    uint32_t bps;
    uint32_t spc;
    uint32_t reserved;
    uint32_t nfats;
    uint32_t root_ent;
    uint32_t fat_sz;
    uint32_t tot;
    uint32_t root_secs;
    uint32_t first_data;
    uint32_t clusters;
} Fat16;

static int fat16_open(const char *path, Fat16 *f)
{
    unsigned char bpb[512];
    struct stat st;
    uint64_t tmp;
    uint32_t tot16, tot32;

    memset(f, 0, sizeof(*f));
    f->fd = open(path, O_RDWR | O_NOFOLLOW);
    if (f->fd < 0) {
        fprintf(stderr, "open failed\n");
        return -1;
    }
    if (fstat(f->fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 512) {
        fprintf(stderr, "not a regular fat image\n");
        close(f->fd);
        return -1;
    }
    f->size = (uint64_t)st.st_size;
    if (pread_all(f->fd, bpb, 512, 0) != 0) {
        fprintf(stderr, "short read\n");
        close(f->fd);
        return -1;
    }
    if (bpb[510] != 0x55 || bpb[511] != 0xAA) {
        fprintf(stderr, "bad signature\n");
        close(f->fd);
        return -1;
    }
    f->bps = rd16(bpb + 11);
    f->spc = bpb[13];
    f->reserved = rd16(bpb + 14);
    f->nfats = bpb[16];
    f->root_ent = rd16(bpb + 17);
    tot16 = rd16(bpb + 19);
    f->fat_sz = rd16(bpb + 22);
    tot32 = rd32(bpb + 32);
    f->tot = tot16 ? tot16 : tot32;
    if (f->bps != 512 || f->spc == 0 || (f->spc & (f->spc - 1)) != 0
        || f->reserved == 0 || f->nfats == 0 || f->fat_sz == 0
        || f->root_ent == 0 || f->tot == 0) {
        fprintf(stderr, "bad bpb\n");
        close(f->fd);
        return -1;
    }
    if (mul_u64(f->root_ent, 32, &tmp) != 0 || (tmp % f->bps) != 0) {
        fprintf(stderr, "bad root\n");
        close(f->fd);
        return -1;
    }
    f->root_secs = (uint32_t)(tmp / f->bps);
    if (add_u64(f->reserved, (uint64_t)f->nfats * f->fat_sz, &tmp) != 0
        || add_u64(tmp, f->root_secs, &tmp) != 0) {
        fprintf(stderr, "layout overflow\n");
        close(f->fd);
        return -1;
    }
    f->first_data = (uint32_t)tmp;
    if (f->tot <= f->first_data) {
        fprintf(stderr, "no data region\n");
        close(f->fd);
        return -1;
    }
    f->clusters = (f->tot - f->first_data) / f->spc;
    if (f->clusters < 4085 || f->clusters >= 65525) {
        fprintf(stderr, "not fat16 cluster count\n");
        close(f->fd);
        return -1;
    }
    return 0;
}

static void fat16_close(Fat16 *f)
{
    if (f->fd >= 0) {
        close(f->fd);
        f->fd = -1;
    }
}

static int choose_layout(uint32_t tot, uint32_t *spc_out, uint32_t *fat_sz_out,
    uint32_t *clusters_out)
{
    const uint32_t spc_try[] = { 1, 2, 4, 8, 16, 32, 64 };
    unsigned i;
    for (i = 0; i < sizeof(spc_try) / sizeof(spc_try[0]); i++) {
        uint32_t spc = spc_try[i];
        uint32_t fat_sz;
        for (fat_sz = 1; fat_sz < tot; fat_sz++) {
            uint64_t used, data, clusters, need, fat_bytes;
            uint32_t root_secs = 32; /* 512 entries */
            if (add_u64(1, (uint64_t)2 * fat_sz, &used) != 0
                || add_u64(used, root_secs, &used) != 0) {
                return -1;
            }
            if (used >= tot) {
                break;
            }
            data = tot - used;
            clusters = data / spc;
            if (clusters < 4085 || clusters >= 65525) {
                continue;
            }
            if (add_u64(clusters, 2, &fat_bytes) != 0
                || mul_u64(fat_bytes, 2, &fat_bytes) != 0) {
                return -1;
            }
            need = (fat_bytes + 511) / 512;
            if (need == fat_sz) {
                *spc_out = spc;
                *fat_sz_out = fat_sz;
                *clusters_out = (uint32_t)clusters;
                return 0;
            }
        }
    }
    return -1;
}

static int cmd_format(const char *path, uint64_t size)
{
    unsigned char bpb[512];
    unsigned char *fat = NULL;
    int fd;
    uint32_t tot, spc, fat_sz, clusters, root_secs = 32;
    uint64_t fat_off, root_off, i;
    ssize_t w;

    if (size < 4u * 1024u * 1024u || size > 2ull * 1024u * 1024u * 1024u
        || (size % 512) != 0) {
        fprintf(stderr, "size must be 4MiB..2GiB and a multiple of 512\n");
        return 1;
    }
    tot = (uint32_t)(size / 512);
    if (choose_layout(tot, &spc, &fat_sz, &clusters) != 0) {
        fprintf(stderr, "cannot layout fat16\n");
        return 1;
    }
    fd = open(path, O_RDWR | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) {
        fprintf(stderr, "open failed\n");
        return 1;
    }
    if (ftruncate(fd, (off_t)size) != 0) {
        fprintf(stderr, "truncate failed\n");
        close(fd);
        return 1;
    }
    memset(bpb, 0, sizeof(bpb));
    bpb[0] = 0xEB;
    bpb[1] = 0x3C;
    bpb[2] = 0x90;
    memcpy(bpb + 3, "PF1007  ", 8);
    wr16(bpb + 11, 512);
    bpb[13] = (unsigned char)spc;
    wr16(bpb + 14, 1);
    bpb[16] = 2;
    wr16(bpb + 17, 512);
    if (tot < 65536) {
        wr16(bpb + 19, (uint16_t)tot);
    } else {
        wr16(bpb + 19, 0);
        wr32(bpb + 32, tot);
    }
    bpb[21] = 0xF8;
    wr16(bpb + 22, (uint16_t)fat_sz);
    wr16(bpb + 24, 32);
    wr16(bpb + 26, 2);
    bpb[36] = 0x80;
    bpb[38] = 0x29;
    /* Volume id is fixed. No BPB field here is a wall-clock timestamp. */
    wr32(bpb + 39, 0x50F10071u);
    memcpy(bpb + 43, "PFREPORT   ", 11);
    memcpy(bpb + 54, "FAT16   ", 8);
    bpb[510] = 0x55;
    bpb[511] = 0xAA;
    if (pwrite_all(fd, bpb, 512, 0) != 0) {
        fprintf(stderr, "write bpb\n");
        close(fd);
        return 1;
    }
    fat = calloc(fat_sz, 512);
    if (fat == NULL) {
        fprintf(stderr, "oom\n");
        close(fd);
        return 1;
    }
    wr16(fat, 0xFFF8);
    wr16(fat + 2, 0xFFFF);
    fat_off = 512;
    for (i = 0; i < 2; i++) {
        if (pwrite_all(fd, fat, (size_t)fat_sz * 512, fat_off) != 0) {
            fprintf(stderr, "write fat\n");
            free(fat);
            close(fd);
            return 1;
        }
        fat_off += (uint64_t)fat_sz * 512;
    }
    free(fat);
    root_off = 512ull + (uint64_t)2 * fat_sz * 512;
    {
        unsigned char vol[32];
        /* Bytes 12-25 are create/access/write times. They stay zero.
         * mkfat16 does not read the wall clock. A non-zero stamp would
         * have to come from SOURCE_DATE_EPOCH. */
        memset(vol, 0, sizeof(vol));
        memcpy(vol, "PFREPORT   ", 11);
        vol[11] = 0x08;
        if (pwrite_all(fd, vol, 32, root_off) != 0) {
            fprintf(stderr, "write volume label\n");
            close(fd);
            return 1;
        }
    }
    (void)root_secs;
    (void)clusters;
    (void)w;
    if (fsync(fd) != 0) {
        fprintf(stderr, "fsync failed\n");
        close(fd);
        return 1;
    }
    close(fd);
    return 0;
}

static unsigned char lfn_chksum(const unsigned char n[11])
{
    unsigned i;
    unsigned char s = 0;
    for (i = 0; i < 11; i++) {
        s = (unsigned char)(((s & 1) << 7) + (s >> 1) + n[i]);
    }
    return s;
}

static int fat_get(Fat16 *f, uint32_t clus, uint32_t *out)
{
    unsigned char e[2];
    uint64_t off;
    if (clus < 2 || clus > f->clusters + 1) {
        return -1;
    }
    if (mul_u64(f->reserved, f->bps, &off) != 0
        || add_u64(off, (uint64_t)clus * 2, &off) != 0) {
        return -1;
    }
    if (pread_all(f->fd, e, 2, off) != 0) {
        return -1;
    }
    *out = rd16(e);
    return 0;
}

static int fat_set(Fat16 *f, uint32_t clus, uint32_t val)
{
    unsigned char e[2];
    uint64_t off, copy;
    unsigned i;
    if (clus < 2 || clus > f->clusters + 1) {
        return -1;
    }
    wr16(e, (uint16_t)val);
    for (i = 0; i < f->nfats; i++) {
        if (mul_u64(f->reserved, f->bps, &off) != 0
            || mul_u64((uint64_t)i * f->fat_sz, f->bps, &copy) != 0
            || add_u64(off, copy, &off) != 0
            || add_u64(off, (uint64_t)clus * 2, &off) != 0) {
            return -1;
        }
        if (pwrite_all(f->fd, e, 2, off) != 0) {
            return -1;
        }
    }
    return 0;
}

static int alloc_cluster(Fat16 *f, uint32_t *out)
{
    uint32_t c;
    for (c = 2; c < f->clusters + 2; c++) {
        uint32_t v;
        if (fat_get(f, c, &v) != 0) {
            return -1;
        }
        if (v == 0) {
            if (fat_set(f, c, 0xFFFF) != 0) {
                return -1;
            }
            *out = c;
            return 0;
        }
    }
    fprintf(stderr, "disk full\n");
    return -1;
}

static int cluster_off(Fat16 *f, uint32_t clus, uint64_t *off)
{
    uint64_t rel;
    if (clus < 2) {
        return -1;
    }
    if (mul_u64((uint64_t)(clus - 2) * f->spc, f->bps, &rel) != 0
        || mul_u64(f->first_data, f->bps, off) != 0
        || add_u64(*off, rel, off) != 0) {
        return -1;
    }
    return 0;
}

static int make_alias(const char *name, unsigned char out[11])
{
    const char *dot = strrchr(name, '.');
    size_t i, nlen, elen;
    memset(out, ' ', 11);
    if (dot == NULL) {
        nlen = strlen(name);
        elen = 0;
    } else {
        nlen = (size_t)(dot - name);
        elen = strlen(dot + 1);
    }
    if (nlen == 0) {
        return -1;
    }
    for (i = 0; i < nlen && i < 8; i++) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 32);
        }
        if (c == '.') {
            return -1;
        }
        out[i] = (unsigned char)c;
    }
    if (nlen > 8) {
        out[6] = '~';
        out[7] = '1';
    }
    for (i = 0; i < elen && i < 3; i++) {
        char c = dot[1 + i];
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 32);
        }
        out[8 + i] = (unsigned char)c;
    }
    return 0;
}

static void lfn_store(unsigned char *ent, int seq, int last, unsigned char sum,
    const char *name)
{
    static const int pos[] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    int base = (seq - 1) * 13;
    int i;
    memset(ent, 0, 32);
    ent[0] = (unsigned char)(seq | (last ? 0x40 : 0));
    ent[11] = 0x0F;
    ent[13] = sum;
    for (i = 0; i < 13; i++) {
        unsigned int cp;
        size_t ni = (size_t)(base + i);
        if (name[ni] == 0 && (i == 0 || name[ni - 1] == 0)) {
            cp = 0xFFFF;
            if (i == 0 || name[ni - 1] != 0) {
                /* first unused slot after the NUL is 0x0000, rest 0xFFFF */
            }
        }
        if (ni == strlen(name)) {
            cp = 0;
        } else if (ni > strlen(name)) {
            cp = 0xFFFF;
        } else {
            cp = (unsigned char)name[ni];
        }
        ent[pos[i]] = (unsigned char)cp;
        ent[pos[i] + 1] = (unsigned char)(cp >> 8);
    }
}

static int find_free_root(Fat16 *f, uint32_t need, uint32_t *slot)
{
    uint64_t root_off;
    uint32_t i, empty = 0, start = 0;
    if (mul_u64((uint64_t)f->reserved + (uint64_t)f->nfats * f->fat_sz,
            f->bps, &root_off) != 0) {
        return -1;
    }
    for (i = 0; i < f->root_ent; i++) {
        unsigned char e[32];
        if (pread_all(f->fd, e, 32, root_off + (uint64_t)i * 32) != 0) {
            return -1;
        }
        if (e[0] == 0x00 || e[0] == 0xE5) {
            if (empty == 0) {
                start = i;
            }
            empty++;
            if (empty >= need) {
                *slot = start;
                return 0;
            }
        } else {
            empty = 0;
        }
    }
    fprintf(stderr, "root full\n");
    return -1;
}

static int cmd_put(const char *img, const char *src, const char *name)
{
    Fat16 f;
    struct stat st;
    int sfd;
    unsigned char alias[11];
    unsigned char sum;
    uint32_t n_lfn, need, slot, first = 0, prev = 0;
    uint64_t root_off, remain;
    unsigned char *data = NULL;
    size_t nlen;
    int rc = 1;
    uint32_t clus_need, ci;

    if (strchr(name, '/') != NULL || strchr(name, '\\') != NULL
        || strcmp(name, "..") == 0 || name[0] == 0) {
        fprintf(stderr, "bad name\n");
        return 1;
    }
    nlen = strlen(name);
    if (nlen > 255) {
        fprintf(stderr, "name too long\n");
        return 1;
    }
    if (fat16_open(img, &f) != 0) {
        return 1;
    }
    sfd = open(src, O_RDONLY | O_NOFOLLOW);
    if (sfd < 0) {
        fprintf(stderr, "open source\n");
        fat16_close(&f);
        return 1;
    }
    if (fstat(sfd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
        fprintf(stderr, "source not regular\n");
        close(sfd);
        fat16_close(&f);
        return 1;
    }
    if ((uint64_t)st.st_size > 0xFFFFFFFFull) {
        fprintf(stderr, "file too large\n");
        close(sfd);
        fat16_close(&f);
        return 1;
    }
    data = malloc((size_t)st.st_size + 1);
    if (st.st_size > 0 && data == NULL) {
        fprintf(stderr, "oom\n");
        close(sfd);
        fat16_close(&f);
        return 1;
    }
    if (st.st_size > 0 && read(sfd, data, (size_t)st.st_size) != st.st_size) {
        fprintf(stderr, "short source\n");
        goto done;
    }
    close(sfd);
    sfd = -1;
    if (make_alias(name, alias) != 0) {
        fprintf(stderr, "bad 8.3\n");
        goto done;
    }
    sum = lfn_chksum(alias);
    n_lfn = (uint32_t)((nlen + 12) / 13);
    if (n_lfn == 0) {
        n_lfn = 1;
    }
    need = n_lfn + 1;
    if (find_free_root(&f, need, &slot) != 0) {
        goto done;
    }
    if (mul_u64((uint64_t)f.reserved + (uint64_t)f.nfats * f.fat_sz, f.bps,
            &root_off) != 0) {
        goto done;
    }
    remain = (uint64_t)st.st_size;
    clus_need = 0;
    if (remain > 0) {
        uint64_t clsz = (uint64_t)f.spc * f.bps;
        clus_need = (uint32_t)((remain + clsz - 1) / clsz);
    }
    for (ci = 0; ci < clus_need; ci++) {
        uint32_t cl;
        uint64_t off;
        uint64_t take;
        if (alloc_cluster(&f, &cl) != 0) {
            goto done;
        }
        if (first == 0) {
            first = cl;
        }
        if (prev != 0) {
            if (fat_set(&f, prev, cl) != 0) {
                goto done;
            }
        }
        if (cluster_off(&f, cl, &off) != 0) {
            goto done;
        }
        take = remain;
        if (take > (uint64_t)f.spc * f.bps) {
            take = (uint64_t)f.spc * f.bps;
        }
        if (pwrite_all(f.fd, data + (st.st_size - (off_t)remain), (size_t)take,
                off) != 0) {
            fprintf(stderr, "write cluster\n");
            goto done;
        }
        remain -= take;
        prev = cl;
    }
    if (prev != 0 && fat_set(&f, prev, 0xFFFF) != 0) {
        goto done;
    }
    {
        uint32_t seq;
        for (seq = n_lfn; seq >= 1; seq--) {
            unsigned char ent[32];
            lfn_store(ent, (int)seq, seq == n_lfn, sum, name);
            if (pwrite_all(f.fd, ent, 32,
                    root_off + (uint64_t)(slot + (n_lfn - seq)) * 32) != 0) {
                goto done;
            }
        }
    }
    {
        unsigned char ent[32];
        /* Directory time fields (offsets 14, 16, 18, 22) stay zero. */
        memset(ent, 0, 32);
        memcpy(ent, alias, 11);
        ent[11] = 0x20;
        wr16(ent + 26, (uint16_t)first);
        wr32(ent + 28, (uint32_t)st.st_size);
        if (pwrite_all(f.fd, ent, 32,
                root_off + (uint64_t)(slot + n_lfn) * 32) != 0) {
            goto done;
        }
    }
    if (fsync(f.fd) != 0) {
        fprintf(stderr, "fsync failed\n");
        goto done;
    }
    rc = 0;
done:
    if (sfd >= 0) {
        close(sfd);
    }
    free(data);
    fat16_close(&f);
    return rc;
}

static void usage(void)
{
    fprintf(stderr,
        "usage: mkfat16 format IMAGE SIZE_BYTES\n"
        "       mkfat16 put IMAGE SRC NAME\n");
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "format") == 0) {
        char *end = NULL;
        unsigned long long sz;
        errno = 0;
        sz = strtoull(argv[3], &end, 10);
        if (errno != 0 || end == argv[3] || *end != '\0') {
            usage();
            return 2;
        }
        return cmd_format(argv[2], (uint64_t)sz);
    }
    if (argc == 5 && strcmp(argv[1], "put") == 0) {
        return cmd_put(argv[2], argv[3], argv[4]);
    }
    usage();
    return 2;
}
