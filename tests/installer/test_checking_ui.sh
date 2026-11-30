#!/bin/sh
# --checking validation, live-check persistence, and the unplug-claim scan.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
installer_build
ui=$ROOT/out/bin/pf1007-installer
T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

fail() {
    printf '%s\n' "test_checking_ui: $*" >&2
    exit 1
}

expect_rc() {
    _want=$1
    shift
    set +e
    "$@" >"$T/out" 2>"$T/err"
    _rc=$?
    set -e
    if [ "$_rc" != "$_want" ]; then
        printf '%s\n' "rc $_rc want $_want: $*" >&2
        cat "$T/err" >&2 || true
        fail "rc"
    fi
}

expect_rc 2 "$ui" --checking
expect_rc 2 "$ui" --checking 1
expect_rc 2 "$ui" --checking 1 0
expect_rc 2 "$ui" --checking 3 0 est:1
expect_rc 2 "$ui" --checking 1 101 est:1
expect_rc 2 "$ui" --checking 1 -1 est:1
expect_rc 2 "$ui" --checking 1 abc est:1
expect_rc 2 "$ui" --checking 1 0 later
expect_rc 2 "$ui" --checking 1 0 est:0
expect_rc 2 "$ui" --checking 1 0 est:1 extra
expect_rc 2 "$ui" --checking done 100 done extra
expect_rc 2 "$ui" --check-status /tmp/x --progress ready
expect_rc 2 "$ui" --consent --check-status /etc/passwd --sha a --size 1 --fw OK --question q --decision notnow
expect_rc 0 "$ui" --checking 1 0 est:12
expect_rc 0 "$ui" --checking-est 15600000000 373200000
if [ "$(cat "$T/out")" != 12 ]; then
    fail "estimate 15.6GB/373MB want 12 got $(cat "$T/out")"
fi
expect_rc 0 "$ui" --checking-est 32000000000 0
if [ "$(cat "$T/out")" != 25 ]; then
    fail "estimate 32GB raw want 25 got $(cat "$T/out")"
fi
expect_rc 0 "$ui" --checking-est 1000 100
if [ "$(cat "$T/out")" != 1 ]; then
    fail "estimate small want 1 got $(cat "$T/out")"
fi

dump=$T/dump.txt
rm -f "$dump"
expect_rc 0 "$ui" --checking 1 0 est:12 --dump "$dump"
grep -q 'PHASE 1' "$dump" || fail "phase 1 dump"
grep -q 'PCT 0' "$dump" || fail "pct 0 dump"
grep -q 'Reading the backup file' "$dump" || fail "phase 1 caption"
grep -q 'Usually about 12 minutes' "$dump" || fail "est hint"
grep -q 'You don’t need to do anything.' "$dump" || fail "panel title"
expect_rc 0 "$ui" --checking 2 100 left:1 --dump "$dump"
grep -q 'PCT 99' "$dump" || fail "pct was not capped at 99"
grep -q 'Checking everything inside it' "$dump" || fail "phase 2 caption"
expect_rc 0 "$ui" --checking done 100 done --dump "$dump"
grep -q 'PHASE done' "$dump" || fail "done phase"
grep -q 'PCT 100' "$dump" || fail "done pct"
grep -q 'Backup checked' "$dump" || fail "done title"
if grep -q 'PANEL' "$dump"; then
    fail "done dump still has a panel"
fi

# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/common.sh"
export PF_INSTALLER_TEST=1
export PF_P4=$T/p4
export PF_TRACE_SPOOL=$T/spool.log
export PF_LOG=$T/log
mkdir -p "$PF_P4"
: > "$PF_LOG"
: > "$PF_TRACE_SPOOL"
: > "$T/persist.log"
: > "$T/ui.mark"
cat > "$T/ui" << 'EOF'
#!/bin/sh
if [ -n "${PF_UI_LOG_PERSIST:-}" ]; then
    printf '%s\n' persist-set >> "$PF_MARK"
fi
if [ -n "${PF_TRACE_SPOOL:-}" ]; then
    printf '%s\n' spool-set >> "$PF_MARK"
fi
printf '%s\n' "$*" >> "$PF_MARK"
exit 0
EOF
chmod 755 "$T/ui"
export PF_UI=$T/ui
export PF_MARK=$T/ui.mark
pf_card_dir_ok() { return 0; }
pf_trace_persist() {
    printf '%s\n' persisted >> "$T/persist.log"
    return 0
}
: > "$T/ui.mark"
: > "$T/persist.log"
pf_ui --checking 1 40 est:12
if grep -q persist-set "$T/ui.mark"; then
    fail "phase 1 set PF_UI_LOG_PERSIST"
fi
if grep -q spool-set "$T/ui.mark"; then
    fail "phase 1 passed PF_TRACE_SPOOL"
fi
if [ -s "$T/persist.log" ]; then
    fail "phase 1 persisted"
fi
if [ -n "$(find "$PF_P4" -type f -print)" ]; then
    fail "phase 1 wrote the card dir"
fi
: > "$T/ui.mark"
: > "$T/persist.log"
pf_ui --checking 2 46 left:6
if [ -s "$T/persist.log" ]; then
    fail "phase 2 persisted"
fi
: > "$T/ui.mark"
: > "$T/persist.log"
pf_ui --checking done 100 done
if ! grep -q persisted "$T/persist.log"; then
    fail "done paint did not persist"
fi

python3 - "$ROOT" "$ui" "$ROOT/out/bin/pf1007-installer-screens" "$dump" << 'PY'
import pathlib, sys
need = "safe if the power"
roots = [pathlib.Path(sys.argv[1])]
bad = []
for root in roots:
    for rel in ("src/installer", "image/installer", "docs"):
        base = root / rel
        if not base.exists():
            continue
        for p in base.rglob("*"):
            if not p.is_file():
                continue
            if p.suffix not in {".c", ".h", ".sh", ".md"}:
                continue
            text = p.read_text(encoding="utf-8", errors="replace")
            norm = text.replace("'", "").replace("\u2019", "").lower()
            if need in norm:
                bad.append(str(p))
for path in sys.argv[2:]:
    data = pathlib.Path(path).read_bytes().decode("latin1", errors="replace")
    norm = data.replace("'", "").replace("\u2019", "").lower()
    if need in norm:
        bad.append(path)
if bad:
    sys.stderr.write("unplug wording found\n")
    sys.exit(1)
PY

echo "test_checking_ui ok"
