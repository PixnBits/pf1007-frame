/* Write if= to of= through one O_NOFOLLOW fd.
 * A symlink swapped in at open time is not followed.
 * dd-shaped args: if= of= bs= seek= count= conv=notrunc status=none
 * No O_CREAT and no O_TRUNC. count is in blocks of bs.
 */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BS_MAX (16u * 1024u * 1024u)

static int parse_u64(const char *s, unsigned long long *out)
{
	char *end = NULL;
	unsigned long long v;

	if (s == NULL || *s == '\0')
		return -1;
	errno = 0;
	v = strtoull(s, &end, 10);
	if (errno != 0 || end == s || *end != '\0')
		return -1;
	*out = v;
	return 0;
}

static int write_full(int fd, const unsigned char *buf, size_t n)
{
	size_t off = 0;

	while (off < n) {
		ssize_t w = write(fd, buf + off, n - off);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (w == 0)
			return -1;
		off += (size_t)w;
	}
	return 0;
}

static int fsync_full(int fd)
{
	for (;;) {
		if (fsync(fd) == 0)
			return 0;
		if (errno != EINTR)
			return -1;
	}
}

static int read_full(int fd, unsigned char *buf, size_t n, size_t *got)
{
	size_t off = 0;

	while (off < n) {
		ssize_t r = read(fd, buf + off, n - off);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (r == 0)
			break;
		off += (size_t)r;
	}
	*got = off;
	return 0;
}

int main(int argc, char **argv)
{
	const char *in_path = NULL;
	const char *out_path = NULL;
	unsigned long long bs = 512;
	unsigned long long seek_blocks = 0;
	unsigned long long count = 0;
	int have_count = 0;
	int have_seek = 0;
	int i;
	struct stat st;
	int ofd = -1;
	int ifd = -1;
	unsigned char *buf = NULL;
	unsigned long long off_u;
	off_t off;
	int rc = 1;

	for (i = 1; i < argc; i++) {
		if (strncmp(argv[i], "if=", 3) == 0) {
			in_path = argv[i] + 3;
		} else if (strncmp(argv[i], "of=", 3) == 0) {
			out_path = argv[i] + 3;
		} else if (strncmp(argv[i], "bs=", 3) == 0) {
			if (parse_u64(argv[i] + 3, &bs) != 0 || bs == 0 || bs > BS_MAX)
				goto out;
		} else if (strncmp(argv[i], "seek=", 5) == 0) {
			if (parse_u64(argv[i] + 5, &seek_blocks) != 0)
				goto out;
			have_seek = 1;
		} else if (strncmp(argv[i], "count=", 6) == 0) {
			if (parse_u64(argv[i] + 6, &count) != 0)
				goto out;
			have_count = 1;
		} else if (strcmp(argv[i], "conv=notrunc") == 0) {
			/* The fd is never opened with O_TRUNC. */
		} else if (strcmp(argv[i], "status=none") == 0) {
		} else if (strcmp(argv[i], "oflag=nofollow") == 0) {
			/* Open is always O_NOFOLLOW. The flag cannot turn that off. */
		} else {
			fprintf(stderr, "pf-ofd-dd: bad arg\n");
			goto out;
		}
	}
	if (in_path == NULL || in_path[0] == '\0' || out_path == NULL || out_path[0] == '\0')
		goto out;
	if (bs > (unsigned long long)LLONG_MAX)
		goto out;
	if (have_seek) {
		if (seek_blocks > (unsigned long long)LLONG_MAX / bs)
			goto out;
		off_u = seek_blocks * bs;
	} else {
		off_u = 0;
	}
	off = (off_t)off_u;

	if (lstat(out_path, &st) != 0 || !S_ISREG(st.st_mode))
		goto out;
	ofd = open(out_path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
	if (ofd < 0)
		goto out;
	if (fstat(ofd, &st) != 0 || !S_ISREG(st.st_mode))
		goto out;
	if (have_seek && lseek(ofd, off, SEEK_SET) == (off_t)-1)
		goto out;

	/* Input may be /dev/zero. Do not require O_NOFOLLOW on it. */
	ifd = open(in_path, O_RDONLY | O_CLOEXEC);
	if (ifd < 0)
		goto out;
	buf = malloc((size_t)bs);
	if (buf == NULL)
		goto out;

	if (have_count) {
		while (count > 0) {
			size_t got = 0;
			if (read_full(ifd, buf, (size_t)bs, &got) != 0 || got != (size_t)bs)
				goto out;
			if (write_full(ofd, buf, (size_t)bs) != 0)
				goto out;
			count--;
		}
	} else {
		for (;;) {
			size_t got = 0;
			if (read_full(ifd, buf, (size_t)bs, &got) != 0)
				goto out;
			if (got == 0)
				break;
			if (write_full(ofd, buf, got) != 0)
				goto out;
		}
	}
	// # mutation-anchor: ofd-fsync
	if (fsync_full(ofd) != 0)
		goto out;
	// # mutation-anchor: ofd-fsync-end
	rc = 0;
out:
	free(buf);
	if (ifd >= 0)
		close(ifd);
	if (ofd >= 0) {
		// # mutation-anchor: ofd-close
		if (close(ofd) != 0)
			rc = 1;
		// # mutation-anchor: ofd-close-end
	}
	if (rc != 0)
		fprintf(stderr, "pf-ofd-dd: write failed\n");
	return rc;
}
