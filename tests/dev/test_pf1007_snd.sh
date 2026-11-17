#!/bin/sh
# Host checks for tools/dev/pf1007-snd. Never opens a real sound device.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

gcc -std=c11 -Wall -Wextra -Werror -O2 -o "$tmp/pf1007-snd" \
    "$ROOT/tools/dev/pf1007-snd.c" -lm
cat > "$tmp/block.c" << 'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int blocked(const char *path)
{
    if (!path)
        return 0;
    if (strcmp(path, "/dev/snd/controlC0") == 0)
        return 1;
    if (strcmp(path, "/dev/snd/pcmC0D0p") == 0)
        return 1;
    return strncmp(path, "/dev/snd/", 9) == 0;
}

static int call_open(const char *sym, const char *path, int flags, int creat, mode_t mode)
{
    int (*real_open)(const char *, int, ...);
    real_open = dlsym(RTLD_NEXT, sym);
    if (!real_open) {
        errno = ENOSYS;
        return -1;
    }
    if (creat)
        return real_open(path, flags, mode);
    return real_open(path, flags);
}

int open(const char *path, int flags, ...)
{
    mode_t mode = 0;
    int creat = (flags & (O_CREAT | O_TMPFILE)) != 0;
    va_list ap;
    if (creat) {
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    if (blocked(path)) {
        fprintf(stderr, "blocked-snd %s\n", path);
        errno = ENOENT;
        return -1;
    }
    return call_open("open", path, flags, creat, mode);
}

int open64(const char *path, int flags, ...)
{
    mode_t mode = 0;
    int creat = (flags & (O_CREAT | O_TMPFILE)) != 0;
    va_list ap;
    if (creat) {
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    if (blocked(path)) {
        fprintf(stderr, "blocked-snd %s\n", path);
        errno = ENOENT;
        return -1;
    }
    return call_open("open64", path, flags, creat, mode);
}
EOF
gcc -shared -fPIC -std=c11 -Wall -Wextra -Werror -o "$tmp/block.so" "$tmp/block.c" -ldl

run() {
    set +e
    LD_PRELOAD="$tmp/block.so" "$tmp/pf1007-snd" "$@" >"$tmp/out" 2>"$tmp/err"
    rc=$?
    set -e
    printf '%s\n' "$rc" > "$tmp/rc"
}

expect_rc() {
    want=$1
    shift
    run "$@"
    got=$(cat "$tmp/rc")
    if [ "$got" != "$want" ]; then
        echo "rc $got want $want: $*" >&2
        cat "$tmp/err" >&2
        exit 1
    fi
}

expect_refused() {
    expect_rc 2 "$@"
    if ! grep -q 'refused' "$tmp/err"; then
        echo "missing refused message: $*" >&2
        cat "$tmp/err" >&2
        exit 1
    fi
    if grep -q 'blocked-snd' "$tmp/err"; then
        echo "refused command opened a sound device: $*" >&2
        exit 1
    fi
}

check_pcm() {
    python3 - "$1" "$2" "$3" "$4" << 'PY'
import math, struct, sys
RATE = 48000
LEAD, ATTACK, RELEASE, TAIL = 100, 10, 60, 100
ms, hz, pct = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
data = open(sys.argv[4], "rb").read()

def frames(ms_):
    return ms_ * RATE // 1000

lead, body, tail = frames(LEAD), frames(ms), frames(TAIL)
attack, release = frames(ATTACK), frames(RELEASE)
total = lead + body + tail
if len(data) != total * 4:
    raise SystemExit("length %d want %d" % (len(data), total * 4))
samples = struct.unpack("<%dh" % (total * 2), data)
amp = 32767.0 * pct / 100.0

def gain(j):
    g = 1.0
    if j < 0 or j >= body:
        return 0.0
    if attack > 0 and j < attack:
        g = j / float(attack)
    if release > 1 and body - j <= release:
        g = (body - 1 - j) / float(release - 1)
    return g

peak = 0
for i in range(total):
    left, right = samples[2 * i], samples[2 * i + 1]
    if left != right:
        raise SystemExit("L!=R at %d" % i)
    peak = max(peak, abs(left))
    if i < lead or i >= lead + body:
        if left != 0 or right != 0:
            raise SystemExit("lead/tail not zero at %d" % i)
        continue
    j = i - lead
    s = math.sin(2.0 * math.pi * hz * j / float(RATE))
    exp = int(amp * gain(j) * s)
    if abs(left - exp) > 1:
        raise SystemExit("sample %d got %d want %d" % (i, left, exp))
if samples[2 * (lead + body - 1)] != 0:
    raise SystemExit("release did not end on 0")
if pct > 0 and body > attack + release and peak + 1 < amp * 0.9:
    raise SystemExit("peak %d far below %s" % (peak, amp))
if peak > amp + 1:
    raise SystemExit("peak %d above amp" % peak)
PY
}

check_hard() {
    python3 - "$1" "$2" "$3" "$4" << 'PY'
import math, struct, sys
RATE = 48000
ms, hz, pct = int(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3])
data = open(sys.argv[4], "rb").read()

def frames(ms_):
    return ms_ * RATE // 1000

def hard_n(hz_, ms_):
    n = frames(ms_)
    if n < 1:
        return 1
    if hz_ > 0 and RATE % hz_ == 0:
        period = RATE // hz_
        if period >= 4:
            quarter = period // 4
            if n - 1 >= quarter:
                j = ((n - 1 - quarter) // period) * period + quarter
                return j + 1
    for j in range(n - 1, -1, -1):
        if abs(math.sin(2.0 * math.pi * hz_ * j / float(RATE))) > 0.9:
            return j + 1
    return 1

n = hard_n(hz, ms)
if len(data) != n * 4:
    raise SystemExit("hard length %d want %d" % (len(data), n * 4))
# A 100 ms lead plus a 100 ms tail would be longer than the cut sine.
if n >= frames(ms) + frames(100):
    raise SystemExit("hardstop still has a lead or tail")
samples = struct.unpack("<%dh" % (n * 2), data)
amp = 32767.0 * pct / 100.0
for i in range(n):
    left, right = samples[2 * i], samples[2 * i + 1]
    if left != right:
        raise SystemExit("L!=R at %d" % i)
    s = math.sin(2.0 * math.pi * hz * i / float(RATE))
    exp = int(amp * s)
    if abs(left - exp) > 1:
        raise SystemExit("hard sample %d got %d want %d" % (i, left, exp))
if pct > 0 and samples[-2] == 0:
    raise SystemExit("hardstop last sample is zero")
if pct > 0 and abs(samples[-2]) + 1 < amp * 0.9:
    raise SystemExit("hardstop last sample %d is not near a crest" % samples[-2])
PY
}

check_silence() {
    python3 - "$1" "$2" << 'PY'
import sys
ms = int(sys.argv[1])
data = open(sys.argv[2], "rb").read()
want = ms * 48000 // 1000 * 4
if len(data) != want:
    raise SystemExit("silence length %d want %d" % (len(data), want))
if data != b"\x00" * want:
    raise SystemExit("silence is not all zeros")
PY
}

rm -f "$tmp/tone.pcm"
expect_rc 0 tone --raw "$tmp/tone.pcm"
if grep -q 'blocked-snd' "$tmp/err"; then
    echo "default tone --raw opened a sound device" >&2
    exit 1
fi
if grep -q 'CONTROL TONE' "$tmp/err"; then
    echo "clean tone printed the control banner" >&2
    exit 1
fi
check_pcm 1000 1000 10 "$tmp/tone.pcm"

rm -f "$tmp/tone.pcm"
expect_rc 0 tone --keep-route --raw "$tmp/tone.pcm"
check_pcm 1000 1000 10 "$tmp/tone.pcm"
if grep -q 'blocked-snd' "$tmp/err"; then
    echo "--keep-route --raw opened a sound device" >&2
    exit 1
fi

rm -f "$tmp/tone.pcm"
expect_rc 0 tone 440 1000 10 --raw "$tmp/tone.pcm"
check_pcm 1000 440 10 "$tmp/tone.pcm"

rm -f "$tmp/tone.pcm"
expect_rc 0 tone 440 --raw "$tmp/tone.pcm" 50 30
check_pcm 50 440 30 "$tmp/tone.pcm"

rm -f "$tmp/tone.pcm"
expect_rc 0 tone --raw "$tmp/tone.pcm" 50 5000 0
check_pcm 5000 50 0 "$tmp/tone.pcm"

rm -f "$tmp/hard.pcm"
expect_rc 0 tone --hardstop --raw "$tmp/hard.pcm"
if ! grep -q 'CONTROL TONE, never ship' "$tmp/err"; then
    echo "hardstop missing control banner" >&2
    cat "$tmp/err" >&2
    exit 1
fi
if grep -q 'blocked-snd' "$tmp/err"; then
    echo "hardstop --raw opened a sound device" >&2
    exit 1
fi
check_hard 1000 1000 10 "$tmp/hard.pcm"

rm -f "$tmp/hard.pcm"
expect_rc 0 tone 1000 1000 10 --raw "$tmp/hard.pcm" --hardstop
check_hard 1000 1000 10 "$tmp/hard.pcm"

rm -f "$tmp/hard.pcm"
expect_rc 0 tone --raw "$tmp/hard.pcm" 50 50 30 --hardstop
check_hard 50 50 30 "$tmp/hard.pcm"

rm -f "$tmp/sil.pcm"
expect_rc 0 silence --raw "$tmp/sil.pcm"
if grep -q 'blocked-snd' "$tmp/err"; then
    echo "silence --raw opened a sound device" >&2
    exit 1
fi
check_silence 3000 "$tmp/sil.pcm"

rm -f "$tmp/sil.pcm"
expect_rc 0 silence 100 --raw "$tmp/sil.pcm"
check_silence 100 "$tmp/sil.pcm"

rm -f "$tmp/sil.pcm"
expect_rc 0 silence --raw "$tmp/sil.pcm" 10000
check_silence 10000 "$tmp/sil.pcm"

rm -f "$tmp/no.pcm"
expect_refused tone --raw "$tmp/no.pcm" 440 1000 31
if [ -e "$tmp/no.pcm" ]; then
    echo "PCT refusal created the raw file" >&2
    exit 1
fi
expect_refused tone 49 1000 10 --raw "$tmp/no.pcm"
expect_refused tone --raw "$tmp/no.pcm" 4001 1000 10
expect_refused tone 440 49 10
expect_refused tone 440 5001 10
expect_refused tone --hardstop --raw "$tmp/no.pcm" 440 1000 31
if grep -q 'CONTROL TONE' "$tmp/err"; then
    echo "refused hardstop printed the control banner" >&2
    exit 1
fi
expect_refused silence 99
expect_refused silence 10001
expect_refused silence --raw "$tmp/no.pcm" 99
if [ -e "$tmp/no.pcm" ]; then
    echo "clamp refusal created the raw file" >&2
    exit 1
fi

expect_refused speaker 45
expect_rc 2 speaker 44
if ! grep -q 'blocked-snd' "$tmp/err"; then
    echo "speaker 44 did not try to open the mixer" >&2
    cat "$tmp/err" >&2
    exit 1
fi
if grep -q 'refused' "$tmp/err"; then
    echo "speaker 44 was refused" >&2
    exit 1
fi
expect_rc 2 speaker
if ! grep -q 'controlC0' "$tmp/err"; then
    echo "default speaker missing controlC0 message" >&2
    exit 1
fi

expect_rc 2 list
if ! grep -q 'controlC0' "$tmp/err"; then
    echo "list missing controlC0 message" >&2
    cat "$tmp/err" >&2
    exit 1
fi
expect_rc 2 set "Headphone Playback Volume" 0
if ! grep -q 'controlC0' "$tmp/err"; then
    echo "set missing controlC0 message" >&2
    exit 1
fi

python3 - "$ROOT/tools/dev/pf1007-snd.c" << 'PY'
import sys
text = open(sys.argv[1]).read()
if "x.result" not in text:
    raise SystemExit("play_pcm does not check x.result")
if "--keep-route" not in text:
    raise SystemExit("missing --keep-route")
play = text.split("static int play_pcm", 1)
if len(play) != 2:
    raise SystemExit("play_pcm missing")
body = play[1].split("static int run_pcm", 1)[0]
if "cmd_mute(); /* mute while zeros play */" not in body:
    raise SystemExit("play_pcm does not mute while zeros play")
if "if (!keep_route)" not in body:
    raise SystemExit("play_pcm does not skip mute on --keep-route")
raw = text.split("static int write_raw", 1)
if len(raw) != 2:
    raise SystemExit("write_raw missing")
raw_body = raw[1].split("static void hp_any", 1)[0]
if "cmd_mute" in raw_body:
    raise SystemExit("--raw path mutes")
PY

echo "test_pf1007_snd ok"
