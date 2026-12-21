/* pf1007-snd: raw ALSA ioctls for the PF1007 speaker check. No libasound.
 *
 *   pf1007-snd list
 *   pf1007-snd set NAME V [V2]
 *   pf1007-snd speaker [HPVOL]
 *   pf1007-snd mute
 *   pf1007-snd tone [--raw FILE] [--hardstop] [--keep-route] [HZ [MS [PCT]]]
 *   pf1007-snd silence [--raw FILE] [MS]
 *
 * --raw may sit before, between, or after the numbers. It writes S16_LE
 * stereo PCM and does not open /dev/snd. tone defaults are 1000 Hz, 1000 ms,
 * 10 percent. That is the clean diag tone: 100 ms of zeros, a 10 ms linear
 * attack, a 60 ms linear release that ends on 0, then 100 ms of zeros.
 * --hardstop is the control: the same sine cut at a non-zero sample, with
 * no lead, attack, release, or tail. --keep-route skips the in-stream analog
 * mute so diag can play several tones on one speaker() setup. silence
 * defaults to 3000 ms of zeros (100..10000) through the same open and drain
 * path. Standalone tone and silence mute the analog route while zeros are
 * still being written, then drain.
 * speaker volume defaults to 32 and is refused above 44.
 * tone peak percent is refused above 30. HZ is 50..4000. MS is 50..5000.
 * Refusals exit 2 before any device is opened and before --raw creates FILE.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>

#define RATE 48000
#define LEAD_MS 100
#define ATTACK_MS 10
#define RELEASE_MS 60
#define TAIL_MS 100
#define PERIOD 1024

enum pcm_kind {
	PCM_CLEAN = 0,
	PCM_HARD,
	PCM_SILENCE
};

static void usage(void) {
	fprintf(stderr,
		"usage: pf1007-snd list\n"
		"       pf1007-snd set NAME V [V2]\n"
		"       pf1007-snd speaker [HPVOL]\n"
		"       pf1007-snd mute\n"
		"       pf1007-snd tone [--raw FILE] [--hardstop] [--keep-route] [HZ [MS [PCT]]]\n"
		"       pf1007-snd silence [--raw FILE] [MS]\n"
		"HPVOL default 32, refused above 44.\n"
		"tone defaults 1000 1000 10. PCT max 30. HZ 50..4000. MS 50..5000.\n"
		"Clean tone: %d ms zeros, %d ms linear attack, %d ms linear\n"
		"release ending at 0, %d ms zeros. MS is the sounding part.\n"
		"--hardstop cuts the sine on a non-zero sample (no lead, attack,\n"
		"release, or tail) and prints CONTROL TONE, never ship.\n"
		"--keep-route skips analog mute so a later tone can reuse the route.\n"
		"silence defaults to 3000 ms, bounds 100..10000.\n"
		"--raw writes S16_LE stereo PCM, including lead and tail, and\n"
		"does not open /dev/snd.\n",
		LEAD_MS, ATTACK_MS, RELEASE_MS, TAIL_MS);
}

static int ctl_open(void) {
	int f = open("/dev/snd/controlC0", O_RDWR);
	if (f < 0) {
		perror("controlC0");
		exit(2);
	}
	return f;
}

static void copy_name(struct snd_ctl_elem_id *id, const char *name) {
	size_t n = strlen(name);
	if (n >= sizeof id->name) {
		fprintf(stderr, "control name too long\n");
		exit(1);
	}
	memcpy(id->name, name, n);
	id->name[n] = 0;
}

static const char *ty(unsigned int t) {
	switch (t) {
	case SNDRV_CTL_ELEM_TYPE_BOOLEAN: return "BOOL";
	case SNDRV_CTL_ELEM_TYPE_INTEGER: return "INT";
	case SNDRV_CTL_ELEM_TYPE_ENUMERATED: return "ENUM";
	default: return "OTHER";
	}
}

static int cmd_list(void) {
	int f = ctl_open();
	struct snd_ctl_card_info ci;
	struct snd_ctl_elem_list l;
	struct snd_ctl_elem_id *ids = NULL;
	unsigned int i;

	memset(&ci, 0, sizeof ci);
	if (ioctl(f, SNDRV_CTL_IOCTL_CARD_INFO, &ci) == 0) {
		printf("card id=%s driver=%s name=%s longname=%s\n",
		       ci.id, ci.driver, ci.name, ci.longname);
	}
	memset(&l, 0, sizeof l);
	if (ioctl(f, SNDRV_CTL_IOCTL_ELEM_LIST, &l) != 0) {
		perror("ELEM_LIST");
		close(f);
		return 1;
	}
	if (l.count > 4096) {
		fprintf(stderr, "too many controls (%u)\n", l.count);
		close(f);
		return 1;
	}
	if (l.count > 0) {
		ids = calloc(l.count, sizeof *ids);
		if (!ids) {
			fprintf(stderr, "out of memory\n");
			close(f);
			return 1;
		}
		l.space = l.count;
		l.pids = ids;
		if (ioctl(f, SNDRV_CTL_IOCTL_ELEM_LIST, &l) != 0) {
			perror("ELEM_LIST2");
			free(ids);
			close(f);
			return 1;
		}
	}
	printf("controls %u\n", l.used);
	for (i = 0; i < l.used; i++) {
		struct snd_ctl_elem_info in;
		struct snd_ctl_elem_value v;
		unsigned int c;

		memset(&in, 0, sizeof in);
		in.id = ids[i];
		if (ioctl(f, SNDRV_CTL_IOCTL_ELEM_INFO, &in) != 0) {
			printf("numid=%u info err %d\n", ids[i].numid, errno);
			continue;
		}
		printf("numid=%u '%s' %s x%u", in.id.numid, in.id.name,
		       ty(in.type), in.count);
		if (in.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
			printf(" [%ld..%ld/%ld]", in.value.integer.min,
			       in.value.integer.max, in.value.integer.step);
		}
		memset(&v, 0, sizeof v);
		v.id = in.id;
		if ((in.access & SNDRV_CTL_ELEM_ACCESS_READ) &&
		    ioctl(f, SNDRV_CTL_IOCTL_ELEM_READ, &v) == 0) {
			unsigned int n = in.count;
			if (n > 8)
				n = 8;
			printf(" =");
			for (c = 0; c < n; c++) {
				long shown;
				if (in.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED)
					shown = (long)v.value.enumerated.item[c];
				else
					shown = v.value.integer.value[c];
				printf(" %ld", shown);
			}
		}
		if (in.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED) {
			unsigned int k = in.value.enumerated.items;
			unsigned int e;
			printf(" items:");
			for (e = 0; e < k && e < 32; e++) {
				struct snd_ctl_elem_info ei = in;
				ei.value.enumerated.item = e;
				if (ioctl(f, SNDRV_CTL_IOCTL_ELEM_INFO, &ei) == 0)
					printf(" %u=%s", e, ei.value.enumerated.name);
			}
		}
		printf("\n");
	}
	free(ids);
	close(f);
	return 0;
}

/* Channel 0 gets a. Every other channel gets b. Count must fit the ioctl. */
static int set_named(int f, const char *name, long a, long b) {
	struct snd_ctl_elem_info in;
	struct snd_ctl_elem_value v;
	unsigned int c;

	memset(&in, 0, sizeof in);
	in.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	copy_name(&in.id, name);
	if (ioctl(f, SNDRV_CTL_IOCTL_ELEM_INFO, &in) != 0) {
		fprintf(stderr, "no control '%s' (%d)\n", name, errno);
		return 1;
	}
	if (in.count < 1 || in.count > 128) {
		fprintf(stderr, "control '%s' count %u is not writable\n",
			name, in.count);
		return 1;
	}
	memset(&v, 0, sizeof v);
	v.id = in.id;
	for (c = 0; c < in.count; c++) {
		long x = c ? b : a;
		if (in.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED)
			v.value.enumerated.item[c] = (unsigned int)x;
		else
			v.value.integer.value[c] = x;
	}
	if (ioctl(f, SNDRV_CTL_IOCTL_ELEM_WRITE, &v) != 0) {
		fprintf(stderr, "write '%s' failed (%d)\n", name, errno);
		return 1;
	}
	printf("set '%s' = %ld", name, a);
	if (in.count > 1)
		printf(" ch1=%ld", b);
	printf("\n");
	return 0;
}

static int cmd_set(const char *name, long a, long b) {
	int f = ctl_open();
	int rc = set_named(f, name, a, b);
	close(f);
	return rc;
}

static int parse_long(const char *s, long *out) {
	char *end = NULL;
	long v;
	if (!s || !s[0])
		return -1;
	errno = 0;
	v = strtol(s, &end, 10);
	if (errno || !end || *end)
		return -1;
	*out = v;
	return 0;
}

/*
 * Same end state the kernel writes at boot when pf1007,speaker-btl and
 * pf1007,speaker-btl-hp-volume are present. Applied again here so a kernel
 * without that preset still reaches the validated route. Writing the same
 * values again is harmless. Left headphone source is Mixer, right is DAC
 * and muted, and the left-to-right negative switch makes the right pin the
 * inverse of the left (BTL across HPOUTL/HPOUTR).
 */
static int cmd_speaker(long hp) {
	int f;
	int rc;

	if (hp < 0 || hp > 44) {
		fprintf(stderr, "speaker: volume %ld refused (max 44)\n", hp);
		return 2;
	}
	f = ctl_open();
	rc = set_named(f, "AIF1 DA0 Playback Volume", 160, 160);
	if (!rc)
		rc = set_named(f, "DAC Playback Volume", 160, 160);
	if (!rc)
		rc = set_named(f, "AIF1 Slot 0 Digital DAC Playback Switch", 1, 1);
	if (!rc)
		rc = set_named(f, "Headphone Playback Volume", hp, hp);
	if (!rc)
		rc = set_named(f, "DAC Playback Switch", 1, 0);
	if (!rc)
		rc = set_named(f, "Headphone Source Playback Route", 1, 0);
	if (!rc)
		rc = set_named(f, "Headphone Playback Switch", 1, 0);
	if (!rc)
		rc = set_named(f, "Headphone L-to-R Negative Playback Switch", 1, 1);
	if (!rc)
		rc = set_named(f, "Headphone R-to-L Negative Playback Switch", 0, 0);
	close(f);
	return rc;
}

/* Safe idle: headphone off, negative switches clear, DAC mute, source off. */
static int cmd_mute(void) {
	int f = ctl_open();
	int rc = set_named(f, "Headphone Playback Switch", 0, 0);
	if (!rc)
		rc = set_named(f, "Headphone Playback Volume", 0, 0);
	if (!rc)
		rc = set_named(f, "Headphone L-to-R Negative Playback Switch", 0, 0);
	if (!rc)
		rc = set_named(f, "Headphone R-to-L Negative Playback Switch", 0, 0);
	if (!rc)
		rc = set_named(f, "DAC Playback Switch", 0, 0);
	if (!rc)
		rc = set_named(f, "Headphone Source Playback Route", 0, 0);
	close(f);
	return rc;
}

static long ms_frames(int ms) {
	return (long)ms * RATE / 1000;
}

/* Last index sits on a +1 crest when hz divides the sample rate. */
static long hardstop_frames(int hz, int ms) {
	long n = ms_frames(ms);
	long period;
	long quarter;
	long j;

	if (n < 1)
		return 1;
	if (hz > 0 && (RATE % hz) == 0) {
		period = RATE / hz;
		if (period >= 4) {
			quarter = period / 4;
			if (n - 1 >= quarter) {
				j = ((n - 1 - quarter) / period) * period + quarter;
				return j + 1;
			}
		}
	}
	for (j = n - 1; j >= 0; j--) {
		double s = sin(2.0 * M_PI * (double)hz * (double)j / (double)RATE);
		if (fabs(s) > 0.9)
			return j + 1;
	}
	return 1;
}

static long pcm_frames(int kind, int hz, int ms) {
	if (kind == PCM_SILENCE)
		return ms_frames(ms);
	if (kind == PCM_HARD)
		return hardstop_frames(hz, ms);
	return ms_frames(LEAD_MS) + ms_frames(ms) + ms_frames(TAIL_MS);
}

/* Release replaces the attack when the body is shorter than both windows. */
static double clean_gain(long j, long body) {
	long attack = ms_frames(ATTACK_MS);
	long release = ms_frames(RELEASE_MS);
	double g = 1.0;

	if (j < 0 || j >= body)
		return 0.0;
	if (attack > 0 && j < attack)
		g = (double)j / (double)attack;
	if (release > 1 && body - j <= release)
		g = (double)(body - 1 - j) / (double)(release - 1);
	return g;
}

static int16_t pcm_sample(int kind, long i, int hz, int ms, double amp) {
	long lead = ms_frames(LEAD_MS);
	long body = ms_frames(ms);
	long j;
	double s;

	if (kind == PCM_SILENCE)
		return 0;
	if (kind == PCM_HARD) {
		if (i < 0 || i >= hardstop_frames(hz, ms))
			return 0;
		s = sin(2.0 * M_PI * (double)hz * (double)i / (double)RATE);
		return (int16_t)(amp * s);
	}
	if (i < lead)
		return 0;
	j = i - lead;
	if (j >= body)
		return 0;
	s = sin(2.0 * M_PI * (double)hz * (double)j / (double)RATE);
	return (int16_t)(amp * clean_gain(j, body) * s);
}

static void store_frame(unsigned char *b, int16_t x) {
	uint16_t u = (uint16_t)x;
	b[0] = (unsigned char)(u & 0xff);
	b[1] = (unsigned char)((u >> 8) & 0xff);
	b[2] = b[0];
	b[3] = b[1];
}

static int write_raw(const char *path, int kind, int hz, int ms, int pct) {
	long total = pcm_frames(kind, hz, ms);
	double amp = 32767.0 * (double)pct / 100.0;
	FILE *fp;
	long j;

	fp = fopen(path, "wb");
	if (!fp) {
		perror(path);
		return 1;
	}
	for (j = 0; j < total; j++) {
		unsigned char b[4];
		store_frame(b, pcm_sample(kind, j, hz, ms, amp));
		if (fwrite(b, 1, 4, fp) != 4) {
			fprintf(stderr, "short write %s\n", path);
			fclose(fp);
			return 1;
		}
	}
	if (fclose(fp) != 0) {
		perror(path);
		return 1;
	}
	return 0;
}

static void hp_any(struct snd_pcm_hw_params *p) {
	int i;
	memset(p, 0, sizeof *p);
	for (i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK; i++)
		memset(p->masks[i].bits, 0xff, sizeof p->masks[i].bits);
	for (i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) {
		p->intervals[i].min = 0;
		p->intervals[i].max = ~0u;
	}
	p->rmask = ~0u;
	p->cmask = 0;
	p->info = ~0u;
}

static void m_set(struct snd_pcm_hw_params *p, int par, unsigned int v) {
	struct snd_mask *m = &p->masks[par - SNDRV_PCM_HW_PARAM_FIRST_MASK];
	memset(m->bits, 0, sizeof m->bits);
	m->bits[v >> 5] |= 1u << (v & 31);
}

static void i_set(struct snd_pcm_hw_params *p, int par, unsigned int v) {
	struct snd_interval *iv = &p->intervals[par - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
	iv->min = v;
	iv->max = v;
	iv->integer = 1;
	iv->openmin = 0;
	iv->openmax = 0;
}

/* Write one full period. Short WRITEI results are retried; xruns rewrite it. */
static int write_period(int fd, int16_t *frames, unsigned int per, int *retries,
			long at)
{
	unsigned int off = 0;

	while (off < per) {
		struct snd_xferi x;

		memset(&x, 0, sizeof x);
		x.buf = frames + (size_t)off * 2;
		x.frames = per - off;
		if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) != 0) {
			if (errno == EPIPE && *retries < 3) {
				(*retries)++;
				if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE, NULL) != 0) {
					perror("prepare");
					return -1;
				}
				off = 0;
				continue;
			}
			fprintf(stderr, "writei at frame %ld: %s (%d)\n",
				at, strerror(errno), errno);
			return -1;
		}
		if (x.result <= 0 || (unsigned int)x.result > per - off) {
			fprintf(stderr, "writei at frame %ld: result %ld want %u\n",
				at, (long)x.result, per - off);
			return -1;
		}
		*retries = 0;
		off += (unsigned int)x.result;
	}
	return 0;
}

static int play_pcm(int kind, int hz, int ms, int pct, int keep_route) {
	int f = open("/dev/snd/pcmC0D0p", O_RDWR);
	struct snd_pcm_hw_params p;
	struct snd_pcm_sw_params s;
	unsigned int per;
	unsigned int bufsz;
	int ok = 0;
	int t;
	long total;
	long done;
	double amp;
	int16_t *frames;
	int retries;
	int mute_rc = 0;
	size_t period_bytes;

	if (f < 0) {
		perror("pcmC0D0p");
		return 2;
	}
	for (t = 0; t < 2 && !ok; t++) {
		hp_any(&p);
		m_set(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
		m_set(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
		m_set(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
		i_set(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
		i_set(&p, SNDRV_PCM_HW_PARAM_RATE, RATE);
		if (t == 0) {
			i_set(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD);
			i_set(&p, SNDRV_PCM_HW_PARAM_PERIODS, 4);
		}
		if (ioctl(f, SNDRV_PCM_IOCTL_HW_PARAMS, &p) == 0)
			ok = 1;
		else
			fprintf(stderr, "hw_params try %d failed (%d)\n", t, errno);
	}
	if (!ok) {
		close(f);
		return 3;
	}
	per = p.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
	bufsz = p.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
	if (per < 1 || per > 8192 || bufsz < per) {
		fprintf(stderr, "unexpected period %u buffer %u\n", per, bufsz);
		close(f);
		return 3;
	}
	memset(&s, 0, sizeof s);
	s.tstamp_mode = 0;
	s.period_step = 1;
	s.avail_min = per;
	s.start_threshold = per;
	s.stop_threshold = bufsz;
	s.silence_threshold = 0;
	s.silence_size = 0;
	s.boundary = bufsz;
	while (s.boundary * 2 <= (snd_pcm_uframes_t)~0u / 4)
		s.boundary *= 2;
	if (ioctl(f, SNDRV_PCM_IOCTL_SW_PARAMS, &s) != 0)
		fprintf(stderr, "sw_params failed (%d), using defaults\n", errno);
	if (ioctl(f, SNDRV_PCM_IOCTL_PREPARE, NULL) != 0) {
		perror("prepare");
		close(f);
		return 4;
	}
	total = pcm_frames(kind, hz, ms);
	amp = 32767.0 * (double)pct / 100.0;
	frames = calloc(per, 2 * sizeof *frames);
	if (!frames) {
		fprintf(stderr, "out of memory\n");
		close(f);
		return 1;
	}
	period_bytes = (size_t)per * 2 * sizeof *frames;
	done = 0;
	retries = 0;
	while (done < total) {
		unsigned int n = per;
		unsigned int k;
		if ((long)n > total - done)
			n = (unsigned int)(total - done);
		memset(frames, 0, period_bytes);
		for (k = 0; k < n; k++) {
			int16_t sample = pcm_sample(kind, done + (long)k, hz, ms, amp);
			frames[2 * k] = sample;
			frames[2 * k + 1] = sample;
		}
		if (write_period(f, frames, per, &retries, done) != 0) {
			free(frames);
			close(f);
			return 5;
		}
		done += (long)n;
	}
	/* Extra period of zeros so the last audio period is in flight. */
	memset(frames, 0, period_bytes);
	if (write_period(f, frames, per, &retries, done) != 0) {
		free(frames);
		close(f);
		return 5;
	}
	if (!keep_route) {
		mute_rc = cmd_mute(); /* mute while zeros play */
		memset(frames, 0, period_bytes);
		if (write_period(f, frames, per, &retries, done) != 0) {
			free(frames);
			close(f);
			return 5;
		}
	}
	free(frames);
	if (ioctl(f, SNDRV_PCM_IOCTL_DRAIN, NULL) != 0) {
		perror("drain");
		close(f);
		return 5;
	}
	close(f);
	if (mute_rc != 0)
		return mute_rc;
	if (kind == PCM_SILENCE)
		printf("silence %d ms period %u buffer %u OK\n", ms, per, bufsz);
	else if (kind == PCM_HARD)
		printf("hardstop %d Hz %d ms peak %d%% period %u buffer %u OK\n",
		       hz, ms, pct, per, bufsz);
	else
		printf("tone %d Hz %d ms peak %d%% period %u buffer %u OK\n",
		       hz, ms, pct, per, bufsz);
	return 0;
}

static int run_pcm(int kind, const char *raw, int hz, int ms, int pct,
		   int keep_route) {
	if (kind == PCM_HARD)
		fprintf(stderr, "CONTROL TONE, never ship\n");
	if (raw)
		return write_raw(raw, kind, hz, ms, pct);
	return play_pcm(kind, hz, ms, pct, keep_route);
}

static int cmd_tone(int argc, char **argv) {
	const char *raw = NULL;
	const char *num[3];
	int nn = 0;
	int hard = 0;
	int keep_route = 0;
	int i;
	long hz = 1000;
	long ms = 1000;
	long pct = 10;

	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--raw") == 0) {
			if (raw || i + 1 >= argc) {
				usage();
				return 1;
			}
			raw = argv[++i];
			continue;
		}
		if (strcmp(argv[i], "--hardstop") == 0) {
			hard = 1;
			continue;
		}
		if (strcmp(argv[i], "--keep-route") == 0) {
			keep_route = 1;
			continue;
		}
		if (argv[i][0] == '-') {
			usage();
			return 1;
		}
		if (nn >= 3) {
			usage();
			return 1;
		}
		num[nn++] = argv[i];
	}
	if (nn >= 1 && parse_long(num[0], &hz) != 0) {
		usage();
		return 1;
	}
	if (nn >= 2 && parse_long(num[1], &ms) != 0) {
		usage();
		return 1;
	}
	if (nn >= 3 && parse_long(num[2], &pct) != 0) {
		usage();
		return 1;
	}
	if (hz < 50 || hz > 4000) {
		fprintf(stderr, "tone: HZ %ld refused (50..4000)\n", hz);
		return 2;
	}
	if (ms < 50 || ms > 5000) {
		fprintf(stderr, "tone: MS %ld refused (50..5000)\n", ms);
		return 2;
	}
	if (pct < 0 || pct > 30) {
		fprintf(stderr, "tone: PCT %ld refused (max 30)\n", pct);
		return 2;
	}
	return run_pcm(hard ? PCM_HARD : PCM_CLEAN, raw, (int)hz, (int)ms,
		       (int)pct, keep_route);
}

static int cmd_silence(int argc, char **argv) {
	const char *raw = NULL;
	const char *num = NULL;
	int i;
	long ms = 3000;

	for (i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--raw") == 0) {
			if (raw || i + 1 >= argc) {
				usage();
				return 1;
			}
			raw = argv[++i];
			continue;
		}
		if (argv[i][0] == '-' || num) {
			usage();
			return 1;
		}
		num = argv[i];
	}
	if (num && parse_long(num, &ms) != 0) {
		usage();
		return 1;
	}
	if (ms < 100 || ms > 10000) {
		fprintf(stderr, "silence: MS %ld refused (100..10000)\n", ms);
		return 2;
	}
	return run_pcm(PCM_SILENCE, raw, 0, (int)ms, 0, 0);
}

int main(int argc, char **argv) {
	long a, b, hp;

	if (argc < 2) {
		usage();
		return 1;
	}
	if (strcmp(argv[1], "list") == 0) {
		if (argc != 2) {
			usage();
			return 1;
		}
		return cmd_list();
	}
	if (strcmp(argv[1], "set") == 0) {
		if (argc < 4 || argc > 5 || parse_long(argv[3], &a) != 0) {
			usage();
			return 1;
		}
		b = a;
		if (argc == 5 && parse_long(argv[4], &b) != 0) {
			usage();
			return 1;
		}
		return cmd_set(argv[2], a, b);
	}
	if (strcmp(argv[1], "speaker") == 0) {
		hp = 32;
		if (argc == 3) {
			if (parse_long(argv[2], &hp) != 0) {
				usage();
				return 1;
			}
		} else if (argc != 2) {
			usage();
			return 1;
		}
		return cmd_speaker(hp);
	}
	if (strcmp(argv[1], "mute") == 0) {
		if (argc != 2) {
			usage();
			return 1;
		}
		return cmd_mute();
	}
	if (strcmp(argv[1], "tone") == 0)
		return cmd_tone(argc, argv);
	if (strcmp(argv[1], "silence") == 0)
		return cmd_silence(argc, argv);
	usage();
	return 1;
}
