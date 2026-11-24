/* Write if= to of= through one O_NOFOLLOW fd.
 * A symlink swapped in at open time is not followed.
 * dd-shaped args: if= of= bs= seek= count= conv=notrunc status=none
 * No O_CREAT and no O_TRUNC. count is in blocks of bs.
 * Numbers are decimal digits. A repeated key is refused.
 * The write must end at or before the current end of of=.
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
	const char *p;
	unsigned long long v = 0;

	// # mutation-anchor: ofd-parse
	if (s == NULL || *s == '\0')
		return -1;
	for (p = s; *p != '\0'; p++) {
		unsigned int d;

		if (*p < '0' || *p > '9')
			return -1;
		d = (unsigned int)(*p - '0');
		if (v > (ULLONG_MAX - d) / 10)
			return -1;
		v = v * 10u + d;
	}
	*out = v;
	return 0;
	// # mutation-anchor: ofd-parse-end
}

static int claim(int *seen)
{
	// # mutation-anchor: ofd-dup
	if (*seen)
		return -1;
	// # mutation-anchor: ofd-dup-end
	*seen = 1;
	return 0;
}

/* Return 1 when the byte range fits in size. at_eof refuses a seek
 * that starts on the current end of the file. */
static int fits(unsigned long long start, unsigned long long nbytes,
		unsigned long long size, int at_eof)
{
	// # mutation-anchor: ofd-grow
	if (start > size)
		return 0;
	if (at_eof && start == size)
		return 0;
	if (nbytes > size - start)
		return 0;
	// # mutation-anchor: ofd-grow-end
	return 1;
}

static int write_full(int fd, const unsigned char *buf, size_t n)
{
	size_t off = 0;

	while (off < n) {
		ssize_t w = write(fd, buf + off, n - off);
		if (w < 0) {
			// # mutation-anchor: ofd-eintr
			if (errno == EINTR)
				continue;
			// # mutation-anchor: ofd-eintr-end
			return -1;
		}
		if (w == 0)
			return -1;
		// # mutation-anchor: ofd-short
		off += (size_t)w;
		// # mutation-anchor: ofd-short-end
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
	unsigned long long nbytes = 0;
	unsigned long long size_u = 0;
	int have_count = 0;
	int have_seek = 0;
	int seen_if = 0;
	int seen_of = 0;
	int seen_bs = 0;
	int seen_seek = 0;
	int seen_count = 0;
	int seen_conv = 0;
	int seen_status = 0;
	int seen_oflag = 0;
	int i;
	struct stat st;
	struct stat in_st;
	int ofd = -1;
	int ifd = -1;
	unsigned char *buf = NULL;
	unsigned long long off_u;
	off_t off;
	int rc = 1;

	for (i = 1; i < argc; i++) {
		if (strncmp(argv[i], "if=", 3) == 0) {
			if (claim(&seen_if) != 0)
				goto out;
			in_path = argv[i] + 3;
		} else if (strncmp(argv[i], "of=", 3) == 0) {
			if (claim(&seen_of) != 0)
				goto out;
			out_path = argv[i] + 3;
		} else if (strncmp(argv[i], "bs=", 3) == 0) {
			if (claim(&seen_bs) != 0)
				goto out;
			if (parse_u64(argv[i] + 3, &bs) != 0 || bs == 0 || bs > BS_MAX)
				goto out;
		} else if (strncmp(argv[i], "seek=", 5) == 0) {
			if (claim(&seen_seek) != 0)
				goto out;
			if (parse_u64(argv[i] + 5, &seek_blocks) != 0)
				goto out;
			have_seek = 1;
		} else if (strncmp(argv[i], "count=", 6) == 0) {
			if (claim(&seen_count) != 0)
				goto out;
			if (parse_u64(argv[i] + 6, &count) != 0)
				goto out;
			have_count = 1;
		} else if (strcmp(argv[i], "conv=notrunc") == 0) {
			if (claim(&seen_conv) != 0)
				goto out;
			/* The fd is never opened with O_TRUNC. */
		} else if (strcmp(argv[i], "status=none") == 0) {
			if (claim(&seen_status) != 0)
				goto out;
		} else if (strcmp(argv[i], "oflag=nofollow") == 0) {
			if (claim(&seen_oflag) != 0)
				goto out;
			/* Open is always O_NOFOLLOW. The flag cannot turn that off. */
		} else {
			// # mutation-anchor: ofd-unknown
			fprintf(stderr, "pf-ofd-dd: bad arg\n");
			goto out;
			// # mutation-anchor: ofd-unknown-end
		}
	}
	if (in_path == NULL || in_path[0] == '\0' || out_path == NULL || out_path[0] == '\0')
		goto out;
	if (bs > (unsigned long long)LLONG_MAX)
		goto out;
	if (have_seek) {
		// # mutation-anchor: ofd-seek-overflow
		if (seek_blocks > (unsigned long long)LLONG_MAX / bs)
			goto out;
		// # mutation-anchor: ofd-seek-overflow-end
		off_u = seek_blocks * bs;
	} else {
		off_u = 0;
	}
	off = (off_t)off_u;

	if (lstat(out_path, &st) != 0 || !S_ISREG(st.st_mode))
		goto out;
	// # mutation-anchor: ofd-o-creat
	ofd = open(out_path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
	// # mutation-anchor: ofd-o-creat-end
	if (ofd < 0)
		goto out;
	// # mutation-anchor: ofd-fstat-reg
	if (fstat(ofd, &st) != 0 || !S_ISREG(st.st_mode))
		goto out;
	// # mutation-anchor: ofd-fstat-reg-end
	if (st.st_size < 0)
		goto out;
	size_u = (unsigned long long)st.st_size;
	if (!fits(off_u, 0, size_u, have_seek))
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
		if (count > ULLONG_MAX / bs)
			goto out;
		nbytes = count * bs;
		if (!fits(off_u, nbytes, size_u, 0))
			goto out;
		while (count > 0) {
			size_t got = 0;
			if (read_full(ifd, buf, (size_t)bs, &got) != 0)
				goto out;
			// # mutation-anchor: ofd-short-read
			if (got != (size_t)bs)
				goto out;
			// # mutation-anchor: ofd-short-read-end
			if (write_full(ofd, buf, (size_t)bs) != 0)
				goto out;
			count--;
		}
	} else {
		if (fstat(ifd, &in_st) != 0 || !S_ISREG(in_st.st_mode) ||
		    in_st.st_size < 0)
			goto out;
		nbytes = (unsigned long long)in_st.st_size;
		if (!fits(off_u, nbytes, size_u, 0))
			goto out;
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
