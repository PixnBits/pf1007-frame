#include "fw.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Legacy Allwinner boot1 package. spare_boot_ctrl_head is little-endian:
 * jump, magic "uboot", check_sum, align_size, length, uboot_length, version,
 * platform, uboot_start_address. script.bin is the tail from uboot_length
 * to length. The script header parsed here has no byte length, so the tail
 * is not trimmed. The default location is eMMC sector 38192. This command
 * does not scan for the magic. The package must not overlap a data range
 * (a non-extended primary, a logical, or an EBR sector). The extended
 * container is not a data range.
 */
#define BOOT_STAMP 0x5F0A6C39u
#define BOOT_DEFAULT_OFF (38192ull * 512ull)
#define SCRIPT_CAP (1u << 20)
#define BOOT_CHUNK 65536u

static int boot_sum(int fd, uint64_t offset, uint32_t length, uint32_t *out)
{
    unsigned char buf[BOOT_CHUNK];
    uint64_t pos = 0;
    uint32_t sum = 0;

    while (pos < length) {
        size_t n = BOOT_CHUNK;
        size_t i;
        if ((uint64_t)n > (uint64_t)length - pos) {
            n = (size_t)((uint64_t)length - pos);
        }
        if (fw_pread(fd, buf, n, offset + pos) != 0) {
            fprintf(stderr, "short read\n");
            return -1;
        }
        if (n % 4u != 0) {
            fprintf(stderr, "bad length\n");
            return -1;
        }
        for (i = 0; i < n; i += 4) {
            uint32_t word;
            if (fw_u32(buf, n, i, &word) != 0) {
                return -1;
            }
            if (pos + i == 12) {
                word = BOOT_STAMP;
            }
            sum += word;
        }
        pos += n;
    }
    *out = sum;
    return 0;
}

int fw_cmd_bootpkg(const char *path, int has_off, uint64_t offset)
{
    unsigned char hdr[48];
    unsigned char *script = NULL;
    FwPart parts[FW_PART_MAX];
    char value[4096];
    uint64_t size = 0;
    uint64_t pkg_end = 0;
    uint64_t tail = 0;
    uint64_t script_off = 0;
    uint32_t stored = 0;
    uint32_t align = 0;
    uint32_t length = 0;
    uint32_t uboot_length = 0;
    uint32_t sum = 0;
    size_t nval = 0;
    int fd;
    int nparts = 0;
    int i;
    static const char magic[8] = { 'u', 'b', 'o', 'o', 't', 0, 0, 0 };

    if (!has_off) {
        offset = BOOT_DEFAULT_OFF;
    }
    if (offset % 512u != 0) {
        fprintf(stderr, "bad offset\n");
        return 1;
    }
    fd = fw_open_reg(path, &size);
    if (fd < 0) {
        return 1;
    }
    if (offset > size || size - offset < sizeof hdr) {
        fprintf(stderr, "past end of image\n");
        close(fd);
        return 1;
    }
    if (fw_pread(fd, hdr, sizeof hdr, offset) != 0) {
        fprintf(stderr, "short read\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-magic
    if (memcmp(hdr + 4, magic, 8) != 0) {
        fprintf(stderr, "bad magic\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-magic-end
    if (fw_u32(hdr, sizeof hdr, 12, &stored) != 0
        || fw_u32(hdr, sizeof hdr, 16, &align) != 0
        || fw_u32(hdr, sizeof hdr, 20, &length) != 0
        || fw_u32(hdr, sizeof hdr, 24, &uboot_length) != 0) {
        fprintf(stderr, "bad length\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-align
    if (align == 0 || (align & (align - 1u)) != 0) {
        fprintf(stderr, "bad align\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-align-end
    // # mutation-anchor: bootpkg-length
    if (length < 48 || (length & 3u) != 0 || align == 0 || (length % align) != 0) {
        fprintf(stderr, "bad length\n");
        close(fd);
        return 1;
    }
    if (fw_add_u64(offset, length, &pkg_end) != 0 || pkg_end > size) {
        fprintf(stderr, "past end of image\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-length-end
    if (fw_add_u64(offset, length, &pkg_end) != 0) {
        fprintf(stderr, "bad length\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-uboot-length
    if ((uboot_length & 3u) != 0 || uboot_length >= length) {
        fprintf(stderr, "bad uboot_length\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-uboot-length-end
    if (fw_mbr_scan(path, parts, FW_PART_MAX, &nparts, NULL) != 0) {
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-overlap
    for (i = 0; i < nparts; i++) {
        uint64_t part_off = 0;
        uint64_t part_bytes = 0;
        uint64_t part_end = 0;
        if (parts[i].kind == FW_KIND_EXT) {
            continue;
        }
        if (fw_mul_u64(parts[i].start, 512, &part_off) != 0
            || fw_mul_u64(parts[i].count, 512, &part_bytes) != 0
            || fw_add_u64(part_off, part_bytes, &part_end) != 0) {
            fprintf(stderr, "overlaps partition\n");
            close(fd);
            return 1;
        }
        if (offset < part_end && part_off < pkg_end) {
            fprintf(stderr, "overlaps partition\n");
            close(fd);
            return 1;
        }
    }
    // # mutation-anchor: bootpkg-overlap-end
    if (boot_sum(fd, offset, length, &sum) != 0) {
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-checksum
    if (sum != stored) {
        fprintf(stderr, "bad checksum\n");
        close(fd);
        return 1;
    }
    // # mutation-anchor: bootpkg-checksum-end
    tail = (uint64_t)length - uboot_length;
    if (tail > SCRIPT_CAP) {
        fprintf(stderr, "file is too large\n");
        close(fd);
        return 1;
    }
    script = malloc(tail ? (size_t)tail : 1);
    if (!script) {
        close(fd);
        return 1;
    }
    if (fw_add_u64(offset, uboot_length, &script_off) != 0
        || fw_pread(fd, script, (size_t)tail, script_off) != 0) {
        fprintf(stderr, "short read\n");
        free(script);
        close(fd);
        return 1;
    }
    close(fd);
    fd = -1;
    // # mutation-anchor: bootpkg-script
    if (fw_script_lookup(script, (size_t)tail, "ctp_para", "ctp_name",
            value, sizeof value, &nval) != 0) {
        free(script);
        return 1;
    }
    // # mutation-anchor: bootpkg-script-end
    (void)value;
    (void)nval;
    if (fwrite(script, 1, (size_t)tail, stdout) != (size_t)tail) {
        fprintf(stderr, "write failed\n");
        free(script);
        return 1;
    }
    free(script);
    return 0;
}
