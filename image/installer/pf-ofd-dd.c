/* Write if= to of= through one O_NOFOLLOW fd bound to the walked parent.
 * A symlink swapped in at open time is not followed.
 * Parent-directory symlinks are not followed either.
 * dd-shaped args: if= of= bs= seek= count= conv=notrunc status=none
 * Caller-supplied dev= and ino= bind the inode the caller already stated.
 * A block of= also needs rdev=MAJ:MIN and is opened with O_EXCL.
 * No O_CREAT and no O_TRUNC. count is in blocks of bs.
 * Numbers are decimal digits. A repeated key is refused.
 * The write must end at or before the current end of of=.
 * A block of= is sized with BLKGETSIZE64, not st_size.
 * Opening a block device here is not an install arm.
 */
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>

#define BS_MAX (16u * 1024u * 1024u)
#define EXT4_MAGIC 0xEF53UL
#define TMPFS_MAGIC 0x01021994UL

/* Bytes write() has accepted. The failure line reports this count. */
static unsigned long long g_bytes;
static const char *g_fail_stage;
static const char *g_fail_reason;
static int g_fail_errno;
/* Set only for reason=type. Other stages leave these empty. */
static int g_type_diag;
static char g_type_kind[8];
static char g_type_rdev[24];
static char g_type_parent[PATH_MAX];
static char g_type_leaf[NAME_MAX + 1];

static void bail_stage(const char *stage)
{
	if (g_fail_stage == NULL) {
		g_fail_stage = stage;
		g_fail_errno = errno;
	}
}

/* One statement, so an unbraced if still guards the goto. */
#define BAIL(st) do { bail_stage(st); goto out; } while (0)
#define BAIL_PATH(rsn) do { \
	if (g_fail_stage == NULL) { \
		g_fail_stage = "path"; \
		g_fail_errno = errno; \
		g_fail_reason = (rsn); \
	} \
	goto out; \
} while (0)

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

static int parse_rdev(const char *s, unsigned long long *out)
{
	const char *colon;
	char majbuf[32];
	unsigned long long maj, min;
	size_t n;

	if (s == NULL)
		return -1;
	colon = strchr(s, ':');
	if (colon == NULL || colon == s || colon[1] == '\0')
		return -1;
	n = (size_t)(colon - s);
	if (n >= sizeof majbuf)
		return -1;
	memcpy(majbuf, s, n);
	majbuf[n] = '\0';
	if (parse_u64(majbuf, &maj) != 0)
		return -1;
	if (parse_u64(colon + 1, &min) != 0)
		return -1;
	if (maj > 0xffffffffULL || min > 0xffffffffULL)
		return -1;
	*out = (unsigned long long)makedev((unsigned int)maj, (unsigned int)min);
	return 0;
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
		g_bytes += (unsigned long long)w;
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

static int is_proc_or_sys(const char *p)
{
	if (p == NULL)
		return 1;
	if (strcmp(p, "/proc") == 0 || strncmp(p, "/proc/", 6) == 0)
		return 1;
	if (strcmp(p, "/sys") == 0 || strncmp(p, "/sys/", 5) == 0)
		return 1;
	return 0;
}

static int fs_magic_ok(unsigned long magic, int is_blk)
{
	if (magic == EXT4_MAGIC)
		return is_blk ? 0 : 1;
	if (magic == TMPFS_MAGIC)
		return 1;
	return 0;
}

/* Absolute path with empty, "." and repeated slashes removed.
 * ".." is refused. Symlinks are not followed. */
static int lexical_abs(const char *in, char *out, size_t outsz)
{
	char raw[PATH_MAX];
	const char *s;
	char *w;
	size_t n;
	size_t in_len;

	if (in == NULL || in[0] == '\0' || outsz < 2) {
		errno = EINVAL;
		return -1;
	}
	if (in[0] == '/') {
		in_len = strlen(in);
		if (in_len + 1 > sizeof raw) {
			errno = ENAMETOOLONG;
			return -1;
		}
		memcpy(raw, in, in_len + 1);
	} else {
		if (getcwd(raw, sizeof raw) == NULL)
			return -1;
		n = strlen(raw);
		in_len = strlen(in);
		if (n + 1 + in_len + 1 > sizeof raw)
			return -1;
		raw[n] = '/';
		memcpy(raw + n + 1, in, in_len + 1);
	}
	w = out;
	*w++ = '/';
	s = raw;
	while (*s == '/')
		s++;
	while (*s != '\0') {
		const char *e = s;
		size_t len;

		while (*e != '\0' && *e != '/')
			e++;
		len = (size_t)(e - s);
		if (len == 1 && s[0] == '.') {
			/* skip */
		} else if (len == 2 && s[0] == '.' && s[1] == '.') {
			errno = EINVAL;
			return -1;
		} else if (len > 0) {
			if (w != out + 1) {
				if ((size_t)(w - out) + 1 >= outsz) {
					errno = ENAMETOOLONG;
					return -1;
				}
				*w++ = '/';
			}
			if ((size_t)(w - out) + len + 1 > outsz) {
				errno = ENAMETOOLONG;
				return -1;
			}
			memcpy(w, s, len);
			w += len;
		}
		s = e;
		while (*s == '/')
			s++;
	}
	*w = '\0';
	return 0;
}

static int parent_of(const char *path, char *out, size_t outsz)
{
	const char *slash = strrchr(path, '/');
	size_t n;

	if (slash == NULL)
		return -1;
	if (slash == path) {
		if (outsz < 2)
			return -1;
		out[0] = '/';
		out[1] = '\0';
		return 0;
	}
	n = (size_t)(slash - path);
	if (n + 1 > outsz)
		return -1;
	memcpy(out, path, n);
	out[n] = '\0';
	return 0;
}

/* Open each ancestor with O_NOFOLLOW. Leave the parent dirfd in *dfd_out.
 * Write the final component into leaf. The parent path must still name
 * that dirfd after the walk. Identity uses the same O_NOFOLLOW open as
 * the walk so a mounted parent is the walked mount, not a cover lstat. */
static int walk_bind(const char *lex, int *dfd_out, char *leaf, size_t leafsz,
		     const char **why)
{
	char parent[PATH_MAX];
	const char *slash;
	const char *s;
	int dfd;
	int pfd = -1;
	struct stat pst;
	struct stat pst_path;
	size_t leaf_len;

	if (why != NULL)
		*why = "walk";
	if (lex == NULL || lex[0] != '/' || dfd_out == NULL || leaf == NULL) {
		errno = EINVAL;
		return -1;
	}
	if (is_proc_or_sys(lex)) {
		errno = EPERM;
		return -1;
	}
	if (parent_of(lex, parent, sizeof parent) != 0) {
		errno = EINVAL;
		return -1;
	}
	if (is_proc_or_sys(parent)) {
		errno = EPERM;
		return -1;
	}
	slash = strrchr(lex, '/');
	if (slash == NULL || slash[1] == '\0') {
		errno = EINVAL;
		return -1;
	}
	leaf_len = strlen(slash + 1);
	if (leaf_len + 1 > leafsz) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(leaf, slash + 1, leaf_len + 1);

	dfd = -1;
#ifdef PF_OFD_TEST
	{
		const char *tr_path = getenv("PF_OFD_TEST_ROOT");

		/* Host tests only. The image build does not define PF_OFD_TEST. */
		if (tr_path != NULL && tr_path[0] == '/')
			dfd = open(tr_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	}
#endif
	if (dfd < 0)
		dfd = open("/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dfd < 0)
		return -1;
	if (parent[1] != '\0') {
		s = parent + 1;
		while (*s != '\0') {
			char comp[NAME_MAX + 1];
			const char *e = s;
			size_t len;
			int nfd;

			while (*e != '\0' && *e != '/')
				e++;
			len = (size_t)(e - s);
			if (len == 0 || len > NAME_MAX) {
				close(dfd);
				errno = EINVAL;
				return -1;
			}
			memcpy(comp, s, len);
			comp[len] = '\0';
			// # mutation-anchor: ofd-walk-nofollow
			nfd = openat(dfd, comp,
				     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			// # mutation-anchor: ofd-walk-nofollow-end
			if (nfd < 0) {
				close(dfd);
				return -1;
			}
			close(dfd);
			dfd = nfd;
			s = e;
			while (*s == '/')
				s++;
		}
	}
	if (fstat(dfd, &pst) != 0 || !S_ISDIR(pst.st_mode)) {
		close(dfd);
		if (errno == 0)
			errno = ENOTDIR;
		return -1;
	}
	if (why != NULL)
		*why = "ident";
	// # mutation-anchor: ofd-parent-ident
#ifdef PF_OFD_TEST
	{
		const char *tr_path = getenv("PF_OFD_TEST_ROOT");
		int tr = -1;

		if (tr_path != NULL && tr_path[0] == '/')
			tr = open(tr_path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (tr >= 0) {
			const char *rel = parent[1] == '\0' ? "." : parent + 1;

			pfd = openat(tr, rel,
				     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			close(tr);
		} else {
			pfd = openat(AT_FDCWD, parent,
				     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		}
	}
#else
	pfd = openat(AT_FDCWD, parent,
		     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
#endif
	if (pfd < 0) {
		close(dfd);
		return -1;
	}
	if (fstat(pfd, &pst_path) != 0) {
		close(pfd);
		close(dfd);
		return -1;
	}
	if (!S_ISDIR(pst_path.st_mode) ||
	    pst.st_dev != pst_path.st_dev || pst.st_ino != pst_path.st_ino) {
		close(pfd);
		close(dfd);
		errno = EXDEV;
		return -1;
	}
	close(pfd);
	// # mutation-anchor: ofd-parent-ident-end
	*dfd_out = dfd;
	return 0;
}

static const char *mode_kind(mode_t mode)
{
	if (S_ISLNK(mode))
		return "lnk";
	if (S_ISDIR(mode))
		return "dir";
	if (S_ISCHR(mode))
		return "chr";
	if (S_ISFIFO(mode))
		return "fifo";
	if (S_ISSOCK(mode))
		return "sock";
	if (S_ISREG(mode))
		return "reg";
	if (S_ISBLK(mode))
		return "blk";
	return "other";
}

/* Printable token: letters, digits, and ._- , plus / when slash is set. */
static int diag_token(const char *s, int slash, size_t cap)
{
	size_t n = 0;

	if (s == NULL || s[0] == '\0')
		return 0;
	for (; s[n] != '\0'; n++) {
		unsigned char c = (unsigned char)s[n];

		if (n >= cap)
			return 0;
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		    (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-')
			continue;
		if (slash && c == '/')
			continue;
		return 0;
	}
	return 1;
}

static void note_type(mode_t mode, dev_t rdev, const char *parent,
		      const char *leaf)
{
	const char *k = mode_kind(mode);

	memcpy(g_type_kind, k, strlen(k) + 1);
	snprintf(g_type_rdev, sizeof g_type_rdev, "%u:%u",
		 (unsigned)major(rdev), (unsigned)minor(rdev));
	if (diag_token(parent, 1, sizeof g_type_parent - 1))
		snprintf(g_type_parent, sizeof g_type_parent, "%s", parent);
	else
		snprintf(g_type_parent, sizeof g_type_parent, "?");
	if (diag_token(leaf, 0, sizeof g_type_leaf - 1))
		snprintf(g_type_leaf, sizeof g_type_leaf, "%s", leaf);
	else
		snprintf(g_type_leaf, sizeof g_type_leaf, "?");
	g_type_diag = 1;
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
	int seen_dev = 0;
	int seen_ino = 0;
	int seen_rdev = 0;
	int have_dev = 0;
	int have_ino = 0;
	int have_rdev = 0;
	unsigned long long exp_dev = 0;
	unsigned long long exp_ino = 0;
	unsigned long long exp_rdev = 0;
	int i;
	struct stat st;
	struct stat lst;
	struct stat in_st;
	char lex[PATH_MAX];
	char leaf[PATH_MAX];
	const char *path_why = NULL;
	int dfd = -1;
	int ofd = -1;
	int ifd = -1;
	int oflags;
	unsigned char *buf = NULL;
	unsigned long long off_u;
	off_t off;
	int rc = 1;

	for (i = 1; i < argc; i++) {
		if (strncmp(argv[i], "if=", 3) == 0) {
			if (claim(&seen_if) != 0)
				BAIL("args");
			in_path = argv[i] + 3;
		} else if (strncmp(argv[i], "of=", 3) == 0) {
			if (claim(&seen_of) != 0)
				BAIL("args");
			out_path = argv[i] + 3;
		} else if (strncmp(argv[i], "bs=", 3) == 0) {
			if (claim(&seen_bs) != 0)
				BAIL("args");
			if (parse_u64(argv[i] + 3, &bs) != 0 || bs == 0 || bs > BS_MAX)
				BAIL("args");
		} else if (strncmp(argv[i], "seek=", 5) == 0) {
			if (claim(&seen_seek) != 0)
				BAIL("args");
			if (parse_u64(argv[i] + 5, &seek_blocks) != 0)
				BAIL("args");
			have_seek = 1;
		} else if (strncmp(argv[i], "count=", 6) == 0) {
			if (claim(&seen_count) != 0)
				BAIL("args");
			if (parse_u64(argv[i] + 6, &count) != 0)
				BAIL("args");
			have_count = 1;
		} else if (strcmp(argv[i], "conv=notrunc") == 0) {
			if (claim(&seen_conv) != 0)
				BAIL("args");
			/* The fd is never opened with O_TRUNC. */
		} else if (strcmp(argv[i], "status=none") == 0) {
			if (claim(&seen_status) != 0)
				BAIL("args");
		} else if (strcmp(argv[i], "oflag=nofollow") == 0) {
			if (claim(&seen_oflag) != 0)
				BAIL("args");
			/* Open is always O_NOFOLLOW. The flag cannot turn that off. */
		} else if (strncmp(argv[i], "dev=", 4) == 0) {
			if (claim(&seen_dev) != 0)
				BAIL("args");
			if (parse_u64(argv[i] + 4, &exp_dev) != 0)
				BAIL("args");
			have_dev = 1;
		} else if (strncmp(argv[i], "ino=", 4) == 0) {
			if (claim(&seen_ino) != 0)
				BAIL("args");
			if (parse_u64(argv[i] + 4, &exp_ino) != 0)
				BAIL("args");
			have_ino = 1;
		} else if (strncmp(argv[i], "rdev=", 5) == 0) {
			if (claim(&seen_rdev) != 0)
				BAIL("args");
			if (parse_rdev(argv[i] + 5, &exp_rdev) != 0)
				BAIL("args");
			have_rdev = 1;
		} else {
			// # mutation-anchor: ofd-unknown
			fprintf(stderr, "pf-ofd-dd: bad arg\n");
			BAIL("args");
			// # mutation-anchor: ofd-unknown-end
		}
	}
	if (in_path == NULL || in_path[0] == '\0' || out_path == NULL || out_path[0] == '\0')
		BAIL("args");
	// # mutation-anchor: ofd-ino-only
	if (!have_dev || !have_ino)
		BAIL("args");
	// # mutation-anchor: ofd-ino-only-end
	if (bs > (unsigned long long)LLONG_MAX)
		BAIL("args");
	if (have_seek) {
		// # mutation-anchor: ofd-seek-overflow
		if (seek_blocks > (unsigned long long)LLONG_MAX / bs)
			BAIL("args");
		// # mutation-anchor: ofd-seek-overflow-end
		off_u = seek_blocks * bs;
	} else {
		off_u = 0;
	}
	off = (off_t)off_u;

	if (lexical_abs(out_path, lex, sizeof lex) != 0) {
		if (errno == 0)
			errno = EINVAL;
		BAIL_PATH("lexical");
	}
	// # mutation-anchor: ofd-follow-parent
	if (walk_bind(lex, &dfd, leaf, sizeof leaf, &path_why) != 0) {
		if (errno == 0)
			errno = EINVAL;
		BAIL_PATH(path_why != NULL ? path_why : "walk");
	}
	// # mutation-anchor: ofd-follow-parent-end
	// # mutation-anchor: ofd-type-nofollow
	if (fstatat(dfd, leaf, &lst, AT_SYMLINK_NOFOLLOW) != 0)
		BAIL_PATH("fstatat");
	// # mutation-anchor: ofd-type-nofollow-end
	if (!S_ISREG(lst.st_mode) && !S_ISBLK(lst.st_mode)) {
		char parent[PATH_MAX];

		errno = EINVAL;
		if (parent_of(lex, parent, sizeof parent) != 0) {
			parent[0] = '?';
			parent[1] = '\0';
		}
		{
			const struct stat *leaf_st = &lst;

			note_type(leaf_st->st_mode, leaf_st->st_rdev, parent, leaf);
		}
		BAIL_PATH("type");
	}
	oflags = O_RDWR | O_NOFOLLOW | O_CLOEXEC;
	// # mutation-anchor: ofd-oexcl
	if (S_ISBLK(lst.st_mode))
		oflags |= O_EXCL;
	// # mutation-anchor: ofd-oexcl-end
	// # mutation-anchor: ofd-o-creat
	ofd = openat(dfd, leaf, oflags);
	// # mutation-anchor: ofd-o-creat-end
	if (ofd < 0)
		BAIL("open");
	close(dfd);
	dfd = -1;
	if (fstat(ofd, &st) != 0)
		BAIL("fstat");
	// # mutation-anchor: ofd-devino
	if (lst.st_dev != st.st_dev || lst.st_ino != st.st_ino)
		BAIL("devino");
	// # mutation-anchor: ofd-skip-dev
	if ((unsigned long long)st.st_dev != exp_dev)
		BAIL("devino");
	// # mutation-anchor: ofd-skip-dev-end
	if ((unsigned long long)st.st_ino != exp_ino)
		BAIL("devino");
	// # mutation-anchor: ofd-devino-end
	// # mutation-anchor: ofd-rdev
	if (S_ISBLK(st.st_mode)) {
		if (!have_rdev)
			BAIL("rdev");
		if ((unsigned long long)st.st_rdev != exp_rdev)
			BAIL("rdev");
	} else if (have_rdev) {
		BAIL("rdev");
	}
	// # mutation-anchor: ofd-rdev-end
	// # mutation-anchor: ofd-allow-proc
	{
		struct statfs ofs;

		if (fstatfs(ofd, &ofs) != 0)
			BAIL("statfs");
		if (!fs_magic_ok((unsigned long)ofs.f_type, S_ISBLK(st.st_mode)))
			BAIL("statfs");
	}
	// # mutation-anchor: ofd-allow-proc-end
	// # mutation-anchor: ofd-blk-size
	if (S_ISBLK(st.st_mode)) {
		unsigned long long blk_sz = 0;
		unsigned long blk_req = _IOR(0x12, 114, size_t);

		/* BLKGETSIZE64. st_size is not the device size. */
		if (ioctl(ofd, blk_req, &blk_sz) != 0)
			BAIL("size");
		size_u = blk_sz;
	} else
	// # mutation-anchor: ofd-blk-size-end
	{
		// # mutation-anchor: ofd-fstat-reg
		if (fstat(ofd, &st) != 0 || !S_ISREG(st.st_mode))
			BAIL("size");
		// # mutation-anchor: ofd-fstat-reg-end
		if (st.st_size < 0)
			BAIL("size");
		size_u = (unsigned long long)st.st_size;
	}
	if (!fits(off_u, 0, size_u, have_seek))
		BAIL("range");
	if (have_seek && lseek(ofd, off, SEEK_SET) == (off_t)-1)
		BAIL("seek");

	/* Input may be /dev/zero. Do not require O_NOFOLLOW on it. */
	ifd = open(in_path, O_RDONLY | O_CLOEXEC);
	if (ifd < 0)
		BAIL("input");
	buf = malloc((size_t)bs);
	if (buf == NULL)
		BAIL("memory");

	if (have_count) {
		if (count > ULLONG_MAX / bs) {
			bail_stage("range"); goto out; }
		nbytes = count * bs;
		if (!fits(off_u, nbytes, size_u, 0)) { bail_stage("range"); goto out; }
		while (count > 0) {
			size_t got = 0;
			if (read_full(ifd, buf, (size_t)bs, &got) != 0)
				BAIL("read");
			// # mutation-anchor: ofd-short-read
			if (got != (size_t)bs)
				BAIL("read");
			// # mutation-anchor: ofd-short-read-end
			if (write_full(ofd, buf, (size_t)bs) != 0)
				BAIL("write");
			count--;
		}
	} else {
		if (fstat(ifd, &in_st) != 0 || !S_ISREG(in_st.st_mode) ||
		    in_st.st_size < 0) { bail_stage("input"); goto out; }
		nbytes = (unsigned long long)in_st.st_size;
		if (!fits(off_u, nbytes, size_u, 0))
			BAIL("range");
		for (;;) {
			size_t got = 0;
			if (read_full(ifd, buf, (size_t)bs, &got) != 0)
				BAIL("read");
			if (got == 0)
				break;
			if (write_full(ofd, buf, got) != 0)
				BAIL("write");
		}
	}
	// # mutation-anchor: ofd-fsync
	if (fsync_full(ofd) != 0)
		BAIL("fsync");
	// # mutation-anchor: ofd-fsync-end
	rc = 0;
out:
	free(buf);
	if (ifd >= 0)
		close(ifd);
	if (dfd >= 0)
		close(dfd);
	if (ofd >= 0) {
		// # mutation-anchor: ofd-close
		if (close(ofd) != 0) {
			if (rc == 0)
				bail_stage("close");
			rc = 1;
		}
		// # mutation-anchor: ofd-close-end
	}
	if (rc != 0) {
		// # mutation-anchor: ofd-fail-detail
		if (g_fail_reason != NULL) {
			// # mutation-anchor: ofd-path-reason
			if (g_type_diag) {
				// # mutation-anchor: ofd-type-diag
				fprintf(stderr,
					"pf-ofd-dd: write failed stage=%s reason=%s errno=%d bytes=%llu kind=%s rdev=%s parent=%s leaf=%s\n",
					g_fail_stage != NULL ? g_fail_stage : "unknown",
					g_fail_reason, g_fail_errno, g_bytes,
					g_type_kind, g_type_rdev, g_type_parent,
					g_type_leaf);
				// # mutation-anchor: ofd-type-diag-end
			} else {
				fprintf(stderr,
					"pf-ofd-dd: write failed stage=%s reason=%s errno=%d bytes=%llu\n",
					g_fail_stage != NULL ? g_fail_stage : "unknown",
					g_fail_reason, g_fail_errno, g_bytes);
			}
			// # mutation-anchor: ofd-path-reason-end
		} else {
			fprintf(stderr,
				"pf-ofd-dd: write failed stage=%s errno=%d bytes=%llu\n",
				g_fail_stage != NULL ? g_fail_stage : "unknown",
				g_fail_errno, g_bytes);
		}
		// # mutation-anchor: ofd-fail-detail-end
	}
	return rc;
}
