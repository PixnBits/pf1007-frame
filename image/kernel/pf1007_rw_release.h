/* One-way release gate for a pf1007,force-ro MMC host.
 * Plain C. The caller supplies errno values. No libc and no kernel headers.
 * A token is a whole word separated by space, tab, or newline.
 * A standalone "--" ends the scan. key includes the trailing '='.
 */
#ifndef PF1007_RW_RELEASE_H
#define PF1007_RW_RELEASE_H

static inline int pf1007_rw_span(const char *s)
{
	const char *p = s;

	if (!p)
		return 0;
	while (*p)
		p++;
	return (int)(p - s);
}

static inline int pf1007_rw_is_sep(char c)
{
	return c == ' ' || c == '\t' || c == '\n';
}

/* Count tokens that begin with key. *nexact counts those whose value is want. */
static inline void pf1007_rw_token_count(const char *cmdline, const char *key,
		const char *want, int *nkey, int *nexact)
{
	const char *s;
	int klen, wlen, keys = 0, exact = 0;

	if (!nkey || !nexact)
		return;
	*nkey = 0;
	*nexact = 0;
	if (!cmdline || !key || !want)
		return;
	klen = pf1007_rw_span(key);
	wlen = pf1007_rw_span(want);
	if (klen < 1 || key[klen - 1] != '=')
		return;
	s = cmdline;
	while (*s) {
		const char *start;
		int tlen, i, match, ok;

		while (pf1007_rw_is_sep(*s))
			s++;
		if (*s == '\0')
			break;
		start = s;
		while (*s != '\0' && !pf1007_rw_is_sep(*s))
			s++;
		tlen = (int)(s - start);
		/* mutation-anchor: rel-dashdash */
		if (tlen == 2 && start[0] == '-' && start[1] == '-')
			break;
		/* mutation-anchor: rel-dashdash-end */
		if (tlen < klen)
			continue;
		match = 1;
		for (i = 0; i < klen; i++) {
			if (start[i] != key[i]) {
				match = 0;
				break;
			}
		}
		if (!match)
			continue;
		keys++;
		if (tlen != klen + wlen)
			continue;
		ok = 1;
		for (i = 0; i < wlen; i++) {
			if (start[klen + i] != want[i]) {
				ok = 0;
				break;
			}
		}
		if (ok)
			exact++;
	}
	*nkey = keys;
	*nexact = exact;
}

/* 1 when key= occurs once and that one value is want. */
static inline int pf1007_rw_token_once(const char *cmdline, const char *key,
		const char *want)
{
	int nkey = 0, nexact = 0;

	pf1007_rw_token_count(cmdline, key, want, &nkey, &nexact);
	return nkey == 1 && nexact == 1;
}

static inline int pf1007_rw_buf_is_release(const char *buf, unsigned long len)
{
	static const char word[7] = {'r', 'e', 'l', 'e', 'a', 's', 'e'};
	unsigned long i;

	if (!buf || (len != 7 && len != 8))
		return 0;
	for (i = 0; i < 7; i++) {
		if (buf[i] != word[i])
			return 0;
	}
	if (len == 8 && buf[7] != '\n')
		return 0;
	return 1;
}

/* 0 when the store may commit. Otherwise a negative errno. */
static inline int pf1007_rw_release_check(const char *cmdline, int host_force_ro,
		int is_main_area, int already_released, int capable_admin,
		const char *buf, unsigned long len)
{
	/* mutation-anchor: rel-force-ro */
	if (!host_force_ro)
		return -EPERM;
	/* mutation-anchor: rel-force-ro-end */
	/* mutation-anchor: rel-main */
	if (!is_main_area)
		return -EPERM;
	/* mutation-anchor: rel-main-end */
	/* mutation-anchor: rel-capable */
	if (!capable_admin)
		return -EPERM;
	/* mutation-anchor: rel-capable-end */
	/* mutation-anchor: rel-already */
	if (already_released)
		return -EALREADY;
	/* mutation-anchor: rel-already-end */
	/* mutation-anchor: rel-buf */
	if (!pf1007_rw_buf_is_release(buf, len))
		return -EINVAL;
	/* mutation-anchor: rel-buf-end */
	/* mutation-anchor: rel-firstboot */
	if (!pf1007_rw_token_once(cmdline, "pf_firstboot=", "auto"))
		return -EPERM;
	/* mutation-anchor: rel-firstboot-end */
	/* mutation-anchor: rel-bootdev */
	if (!pf1007_rw_token_once(cmdline, "pf_uboot_bootdev=", "0"))
		return -EPERM;
	/* mutation-anchor: rel-bootdev-end */
	/* mutation-anchor: rel-script */
	if (!pf1007_rw_token_once(cmdline, "pf_uboot_script=", "mmc:0"))
		return -EPERM;
	/* mutation-anchor: rel-script-end */
	return 0;
}

#endif
