#!/bin/sh
# Every hookc the flows-frame harness sends must be
#   su -s /bin/sh pf1007 -c <one script>
# A bare hookc, or a hook argument that splits on quotes / ';' / '$(', fails.
# Removing the wrapper in tools/frame/flows-frame/run.sh fails this test.
# Nothing here is named /tmp/pf1007-*. No device, no secrets.
set -u

: "${TMPDIR:=/tmp}"
H=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd) || exit 1
ROOT=$(CDPATH='' cd -- "$H/../../../.." && pwd) || exit 1
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
RUN=$ROOT/tools/frame/flows-frame/run.sh
[ -f "$RUN" ] || { echo "missing $RUN" >&2; exit 1; }

D=$(mktemp -d "$TMPDIR/flowshook.XXXXXX") || exit 1
pf_tmp_register "$D"
trap 'rm -rf "$D"' EXIT

mkdir -p "$D/bin" "$D/helper" "$D/run" "$D/log" "$D/pf" || exit 1
printf '%s\n' 'PSK=x' > "$D/realap.conf" || exit 1
printf '%s\n' '#!/bin/sh' 'echo "active=activated "' > "$D/realap" || exit 1
chmod 755 "$D/realap" || exit 1
printf '01-welcome\tstart\t10\t20\n' > "$D/helper/targets.tsv" || exit 1
printf '%s\n' '#!/usr/bin/env python3' 'raise SystemExit(1)' > "$D/helper/xy.py" || exit 1

# Socket so the F28 loop's `[ -S sock ] && hookc` arm runs.
python3 -c 'import os, socket, sys
p = sys.argv[1]
os.makedirs(os.path.dirname(p), exist_ok=True)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(p)
s.listen(1)
' "$D/run/dev-hook.sock" || exit 1

cat > "$D/bin/su" << 'EOF' || exit 1
#!/bin/sh
log=$PF_SU_LOG
{
  flock 9 || exit 1
  {
    echo BEGIN
    for a in "$@"; do
      printf '%s' "$a" | base64 -w0
      echo
    done
    echo END
  } >> "$log"
} 9>>"$log.lock"
if [ "$#" -eq 5 ] && [ "$1" = "-s" ] && [ "$2" = "/bin/sh" ] && [ "$3" = "pf1007" ] && [ "$4" = "-c" ]; then
  PF_VIA_SU=1
  export PF_VIA_SU
  /bin/sh -c "$5"
  exit $?
fi
exit 0
EOF

cat > "$D/hookc" << 'EOF' || exit 1
#!/bin/sh
trap '' PIPE
log=$PF_HOOKC_LOG
{
  flock 9 || exit 1
  {
    echo "BEGIN ${PF_VIA_SU:-bare}"
    for a in "$@"; do
      printf '%s' "$a" | base64 -w0
      echo
    done
    echo END
  } >> "$log"
} 9>>"$log.lock"
if [ "${2-}" = "query" ]; then
  printf '%s\n' '{"screen":"01-welcome","key":"up","wifi":[{"i":0,"ssid":"pf-test-net","sec":1}]}' || true
else
  printf '%s\n' ok || true
fi
exit 0
EOF
chmod 755 "$D/bin/su" "$D/hookc" || exit 1

# PFSH_TTY is the marker run.sh requires when the serial path is not ttyACM0.
cat > "$D/pfsh" << 'EOF' || exit 1
#!/usr/bin/env python3
# PFSH_TTY: this stub records the frame script and runs it. It does not open a serial device.
import os, sys, subprocess
data = sys.stdin.read()
with open(os.environ["PF_SENT"], "a", encoding="utf-8") as fh:
    fh.write(data)
    if not data.endswith("\n"):
        fh.write("\n")
    fh.write("\n--PF-END--\n")
prelude = r"""
rm() { return 0; }
cp() { return 0; }
mkdir() { return 0; }
chown() { return 0; }
chmod() { return 0; }
kill() { return 0; }
pidof() { return 1; }
sleep() { return 0; }
stty() { return 0; }
mv() { return 0; }
ip() { return 0; }
wpa_cli() { printf '%s\n' 'wpa_state=COMPLETED' 'ssid=pf1007-lab'; }
"""
env = os.environ.copy()
env.pop("PF_VIA_SU", None)
env["PATH"] = os.environ["PF_FAKEBIN"] + os.pathsep + env.get("PATH", "")
r = subprocess.run(["/bin/sh", "-c", prelude + "\n" + data], env=env)
sys.exit(r.returncode)
EOF

cat > "$D/cfg" << EOF || exit 1
PF_FLOWS_PF_DIR="$D/pf"
PF_FLOWS_HELPER_DIR="$D/helper"
PF_FLOWS_PFSH="$D/pfsh"
PF_FLOWS_FBSPLIT="$D/fbsplit.py"
PF_FLOWS_SERIAL=/dev/null
PF_FLOWS_LOG_ROOT="$D/log"
TAG="hookuser"
LOG="$D/log"
REPO="$ROOT"
REALAP="1"
PF_FLOWS_LAB_SSID="pf1007-lab"
PF_FLOWS_LAB_CON="pf1007-lab-ap"
PF_FLOWS_REALAP_SH="$D/realap"
PF_FLOWS_REALAP_CONF="$D/realap.conf"
PF_FLOWS_HOME_SSID=""
PF_FLOWS_SYNO_CONF="$D/syno.conf"
PF_FLOWS_FR_RUN="$D/run"
PF_FLOWS_FR_HOOKC="$D/hookc"
PF_FLOWS_FR_UI="$D/ui-dev"
PF_FLOWS_FR_CFG="$D/pfcfg"
PF_FLOWS_FR_DEVLOG="$D/dev.log"
PF_FLOWS_FR_WPA_CTRL="$D/wpa"
PF_FLOWS_FR_IFACE="wlan0"
PF_FLOWS_FR_CONFIG="$D/config"
PF_FLOWS_FR_PHOTOS="$D/photos"
PF_FLOWS_FR_WPAGEN="$D/wpa-gen-lab.sh"
EOF

: > "$D/su.log"
: > "$D/hookc.log"
: > "$D/sent"
nasty='a'"'"'b"c;$(id)'

env -i PATH="$PATH" HOME="$D" LC_ALL=C \
  PF_FLOWS_HOOK_PROBE=1 \
  PF_FLOWS_HOOK_PROBE_ARG="$nasty" \
  PF_SU_LOG="$D/su.log" \
  PF_HOOKC_LOG="$D/hookc.log" \
  PF_SENT="$D/sent" \
  PF_FAKEBIN="$D/bin" \
  "$RUN" --config "$D/cfg" >"$D/out" 2>"$D/err"
rc=$?

PF_CHECK_RC=$rc \
PF_CHECK_RUN=$RUN \
PF_CHECK_NASTY="$nasty" \
PF_CHECK_SOCK="$D/run/dev-hook.sock" \
PF_CHECK_HOOKC="$D/hookc" \
PF_SU_LOG="$D/su.log" \
PF_HOOKC_LOG="$D/hookc.log" \
PF_SENT="$D/sent" \
PF_CHECK_ERR="$D/err" \
python3 - << 'PY'
import base64, os, sys

def die(msg):
    sys.stderr.write("FAIL " + msg + "\n")
    err = os.environ.get("PF_CHECK_ERR", "")
    if err and os.path.isfile(err):
        lines = open(err, encoding="utf-8", errors="replace").read().splitlines()
        tail = lines[-30:]
        if tail:
            sys.stderr.write("--- harness stderr ---\n")
            sys.stderr.write("\n".join(tail) + "\n")
    sys.exit(1)

def records(path):
    out = []
    cur = None
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            line = line.rstrip("\n")
            if line.startswith("BEGIN"):
                cur = [line, []]
            elif line == "END":
                if cur is None:
                    die("log END without BEGIN in " + path)
                out.append(cur)
                cur = None
            elif cur is None:
                if line == "":
                    continue
                die("log junk in " + path)
            else:
                try:
                    raw = base64.b64decode(line, validate=True)
                except Exception as exc:
                    die("bad base64 in " + path + ": " + str(exc))
                cur[1].append(raw.decode("utf-8", "surrogateescape"))
    if cur is not None:
        die("truncated log " + path)
    return out

run = os.environ["PF_CHECK_RUN"]
nasty = os.environ["PF_CHECK_NASTY"]
sock = os.environ["PF_CHECK_SOCK"]
hookc = os.environ["PF_CHECK_HOOKC"]
text = open(run, encoding="utf-8").read().splitlines()

for ch, name in (("'", "quote"), ('"', "dquote"), (";", "semicolon"), ("$(", "dollar")):
    if ch not in nasty:
        die("probe argument missing " + name)

# Source: /tmp/hookc only as the default and the fsh map.
for n, line in enumerate(text, 1):
    if "/tmp/hookc" not in line:
        continue
    if "PF_FLOWS_FR_HOOKC=/tmp/hookc" in line:
        continue
    if "pf_map_add /tmp/hookc" in line:
        continue
    die("bare /tmp/hookc at %s:%d: %s" % (run, n, line.strip()))

start = end = None
for n, line in enumerate(text, 1):
    if line.startswith("pf_hook_sh()"):
        start = n
    elif start is not None and line == "}":
        end = n
        break
if start is None or end is None:
    die("pf_hook_sh missing")
body = "\n".join(text[start - 1:end])
if "printf 'su -s /bin/sh %s -c %s'" not in body:
    die("pf_hook_sh does not emit su -s /bin/sh")
if '"$PF_FLOWS_FR_HOOKC"' not in body or '"$PF_FLOWS_UI_USER"' not in body:
    die("pf_hook_sh does not use the hookc path and UI user")

allowed_hookc_var = (
    "PF_FLOWS_FR_HOOKC=",
    "PF_FLOWS_FR_HOOKC)",
    "printf 'PF_FLOWS_FR_HOOKC=",
    "pf_check_path PF_FLOWS_FR_HOOKC",
    "pf_map_add /tmp/hookc",
)
for n, line in enumerate(text, 1):
    if start <= n <= end:
        continue
    if "PF_FLOWS_FR_HOOKC" not in line:
        continue
    if line.strip() == "PF_FLOWS_FR_HOOKC":
        continue
    if any(tok in line for tok in allowed_hookc_var):
        continue
    die("hookc path outside pf_hook_sh at %s:%d: %s" % (run, n, line.strip()))

if os.environ["PF_CHECK_RC"] != "0":
    die("harness exit " + os.environ["PF_CHECK_RC"])
err = open(os.environ["PF_CHECK_ERR"], encoding="utf-8", errors="replace").read()
if "fsh line too long" in err:
    die("fsh line too long")
if "!!!" in err:
    die("harness error on stderr")

su_recs = records(os.environ["PF_SU_LOG"])
hk_recs = records(os.environ["PF_HOOKC_LOG"])
if not su_recs:
    die("su was never invoked")
if not hk_recs:
    die("hookc was never invoked")

for _tag, args in su_recs:
    if args != ["-s", "/bin/sh", "pf1007", "-c", args[4] if len(args) == 5 else ""]:
        shown = args[:4]
        die("su argv is not -s /bin/sh pf1007 -c <one script>: %r argc=%d" % (shown, len(args)))
    if len(args) != 5 or args[4] == "":
        die("su -c script missing")

need = {
    nasty: False,
    "query": False,
    "fault clear": False,
    "hold 10 20 15": False,
    "release": False,
    "tap 10 20": False,
    "hold2 640 399 700 420 10400": False,
}
for tag, args in hk_recs:
    via = tag.split(" ", 1)[1] if " " in tag else ""
    if via != "1":
        die("bare hookc argv0=%r" % (args[:1],))
    if len(args) != 2:
        die("hookc argc %d for %r" % (len(args), args))
    if args[0] != sock:
        die("hookc socket %r" % (args[0],))
    if args[1] in need:
        need[args[1]] = True
    if args[1] == nasty and len(args) != 2:
        die("nasty argument split")

missing = [k for k, ok in need.items() if not ok]
if missing:
    die("hook commands not seen: " + ", ".join(missing))

sent = open(os.environ["PF_SENT"], encoding="utf-8", errors="replace").read().splitlines()
hook_lines = 0
for line in sent:
    if hookc not in line:
        continue
    hook_lines += 1
    if "su -s /bin/sh" not in line:
        die("sent line runs hookc without su: " + line[:180])
if hook_lines == 0:
    die("no sent script contains hookc")

sys.stdout.write("ok   hook clients run as pf1007 (%d su, %d hookc)\n" % (len(su_recs), len(hk_recs)))
PY
status=$?
if [ "$status" -ne 0 ]; then
  exit "$status"
fi
printf '%s\n' "flows-frame hook user: 1 passed, 0 failed"
