#!/bin/sh
# Behavioural mutations for the update anchors. One object is recompiled
# from a copy; the rest of out/bin/pf1007-test is reused. Shell anchors run
# the copied shell test. A mutation that still exits 0 has survived.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$ROOT"
survived=0
work=
BIN=$ROOT/out/bin/pf1007-test

trap 'if [ -n "$work" ]; then rm -rf "$work"; fi' EXIT

if [ ! -x "$BIN" ]; then
    echo "missing $BIN; build it with: make out/bin/pf1007-test" >&2
    exit 1
fi
if ! grep -a -q PF_TEST_ONLY "$BIN"; then
    echo "pf1007-test has no PF_TEST_ONLY filter; rebuild it" >&2
    exit 1
fi

report() {
    _col=$(printf '%s' "$2" | tr '|' '/')
    printf '%s | %s | %s\n' "$1" "$_col" "$3"
    if [ "$3" != caught ]; then
        survived=1
    fi
}

apply_edit() {
    MUT_FILE="$1" MUT_OLD="$2" MUT_NEW="$3" python3 - << 'PY'
import os, pathlib, sys
p = pathlib.Path(os.environ["MUT_FILE"])
old = os.environ["MUT_OLD"]
new = os.environ["MUT_NEW"]
text = p.read_text()
n = text.count(old)
if n != 1:
    sys.stderr.write("mutation text matched %d times in %s\n" % (n, p))
    sys.exit(2)
p.write_text(text.replace(old, new, 1))
PY
}

note_fail() {
    _out=$1
    _rc=$2
    _script=$3
    _line=$(printf '%s\n' "$_out" | awk '/^FAIL / { print; exit }')
    if [ -z "$_line" ]; then
        _line="$(basename "$_script") exit $_rc"
    fi
    printf '%s' "$_line"
}

run_captured() {
    _name=$1
    _script=$2
    shift 2
    set +e
    _out=$(timeout 180 "$@" "$_script" 2>&1)
    _rc=$?
    set -e
    if [ "$_rc" -ne 0 ]; then
        report "$_name" "$(note_fail "$_out" "$_rc" "$_script")" caught
    else
        report "$_name" "$(basename "$_script")" survived
        printf '%s\n' "$_out" | tail -n 40 >&2
    fi
    rm -rf "$work"
    work=
}

# PF_TEST_ONLY=update is the four-suite bundle. A repeated token is a comma
# list, so "update,update" runs test_update only.
c_one() {
    _name=$1
    _src=$2
    _obj=$3
    _inc=$4
    _only=$5
    _old=$6
    _new=$7
    work=$(mktemp -d "${TMPDIR:-/tmp}/updmut.XXXXXX")
    cp "$ROOT/$_src" "$work/src.c"
    apply_edit "$work/src.c" "$_old" "$_new"
    if cmp -s "$ROOT/$_src" "$work/src.c"; then
        echo "mutation $_name did not change $_src" >&2
        exit 1
    fi
    _dry=$(make -n -W "$_src" "$_obj" out/bin/pf1007-test)
    MUT_DRY="$_dry" MUT_SRC="$_src" MUT_OBJ="$_obj" MUT_INC="$ROOT/$_inc" \
        MUT_NEWSRC="$work/src.c" MUT_NEWOBJ="$work/mut.o" MUT_NEWBIN="$work/pf1007-test" \
        python3 - << 'PY'
import os, sys
src = os.environ["MUT_SRC"]
obj = os.environ["MUT_OBJ"]
inc = os.environ["MUT_INC"]
new_src = os.environ["MUT_NEWSRC"]
new_obj = os.environ["MUT_NEWOBJ"]
new_bin = os.environ["MUT_NEWBIN"]
work = os.path.dirname(new_src)
text = os.environ["MUT_DRY"]
lines = []
buf = ""
for line in text.splitlines():
    if line.endswith("\\"):
        buf += line[:-1] + " "
    else:
        buf += line
        lines.append(buf)
        buf = ""
if buf:
    lines.append(buf)
comp = None
link = None
for line in lines:
    if "docker" in line or "build_mbedtls" in line:
        sys.stderr.write("refusing recipe line: %s\n" % line[:200])
        sys.exit(2)
    stripped = line.strip()
    if stripped.startswith("mkdir"):
        continue
    if " -c " + src in line and " -o " + obj in line:
        comp = line
    if " -o out/bin/pf1007-test" in line:
        link = line
if comp is None or link is None:
    sys.stderr.write("could not find compile or link recipe for %s\n" % src)
    sys.exit(2)
c_needle = "-c " + src
o_needle = "-o " + obj
if comp.count(c_needle) != 1 or comp.count(o_needle) != 1:
    sys.stderr.write("compile recipe is not a single -c/-o for %s\n" % src)
    sys.exit(2)
# -idirafter, not -I: src/update/sched.h would hide <sched.h>.
comp = comp.replace(c_needle, "-idirafter " + inc + " " + c_needle.replace(src, new_src), 1)
comp = comp.replace(o_needle, "-o " + new_obj, 1)
if link.count(obj) != 1 or link.count("-o out/bin/pf1007-test") != 1:
    sys.stderr.write("link recipe object count for %s is %d\n" % (obj, link.count(obj)))
    sys.exit(2)
link = link.replace(obj, new_obj, 1)
link = link.replace("-o out/bin/pf1007-test", "-o " + new_bin, 1)
open(os.path.join(work, "cc.cmd"), "w").write(comp + "\n")
open(os.path.join(work, "ld.cmd"), "w").write(link + "\n")
PY
    if ! sh "$work/cc.cmd" >"$work/cc.log" 2>&1; then
        echo "compile failed for $_name (script bug, not a survived mutation)" >&2
        cat "$work/cc.log" >&2
        exit 1
    fi
    if ! sh "$work/ld.cmd" >"$work/ld.log" 2>&1; then
        echo "link failed for $_name (script bug, not a survived mutation)" >&2
        cat "$work/ld.log" >&2
        exit 1
    fi
    run_captured "$_name" "$work/pf1007-test" env PF_TEST_ONLY="$_only"
}

sh_commit() {
    _name=$1
    _old=$2
    _new=$3
    work=$(mktemp -d "${TMPDIR:-/tmp}/updmut.XXXXXX")
    mkdir -p "$work/tools/frame/tests/update-commit"
    cp "$ROOT/tools/frame/pf-update-commit.sh" "$work/tools/frame/pf-update-commit.sh"
    cp "$ROOT/tools/frame/tests/update-commit/run.sh" \
        "$work/tools/frame/tests/update-commit/run.sh"
    chmod 755 "$work/tools/frame/pf-update-commit.sh" \
        "$work/tools/frame/tests/update-commit/run.sh"
    apply_edit "$work/tools/frame/pf-update-commit.sh" "$_old" "$_new"
    if cmp -s "$ROOT/tools/frame/pf-update-commit.sh" "$work/tools/frame/pf-update-commit.sh"; then
        echo "mutation $_name did not change pf-update-commit.sh" >&2
        exit 1
    fi
    run_captured "$_name" "$work/tools/frame/tests/update-commit/run.sh"
}

sh_apply_prod() {
    _name=$1
    _old=$2
    _new=$3
    work=$(mktemp -d "${TMPDIR:-/tmp}/updmut.XXXXXX")
    cp "$ROOT/tools/update/apply_main.c" "$work/apply_main.c"
    apply_edit "$work/apply_main.c" "$_old" "$_new"
    if cmp -s "$ROOT/tools/update/apply_main.c" "$work/apply_main.c"; then
        echo "mutation $_name did not change apply_main.c" >&2
        exit 1
    fi
    run_captured "$_name" "$ROOT/tests/update/test_apply_prod_flags.sh" \
        env PF_APPLY_MAIN="$work/apply_main.c"
}

sh_boot() {
    _name=$1
    _old=$2
    _new=$3
    work=$(mktemp -d "${TMPDIR:-/tmp}/updmut.XXXXXX")
    mkdir -p "$work/tests/update" "$work/image/boot"
    cp "$ROOT/tests/update/test_boot_emmc.sh" "$work/tests/update/test_boot_emmc.sh"
    cp "$ROOT/image/boot/boot-emmc.cmd" "$work/image/boot/boot-emmc.cmd"
    cp "$ROOT/image/boot/boot.cmd" "$work/image/boot/boot.cmd"
    chmod 755 "$work/tests/update/test_boot_emmc.sh"
    apply_edit "$work/image/boot/boot-emmc.cmd" "$_old" "$_new"
    if cmp -s "$ROOT/image/boot/boot-emmc.cmd" "$work/image/boot/boot-emmc.cmd"; then
        echo "mutation $_name did not change boot-emmc.cmd" >&2
        exit 1
    fi
    run_captured "$_name" "$work/tests/update/test_boot_emmc.sh"
}

printf '%s\n' 'mutation | failing test name(s) | result'

sig_old='    rc = mbedtls_ecdsa_verify(&grp, hash, 32, &Q, &r, &s);'
c_one upd-sig-verify src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' "$sig_old" '    rc = 0;'

c_one upd-file-hash src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    same = nbytes == m->file[index].size && memcmp(digest, m->file[index].sha256, 32) == 0;' \
    '    same = 1;'

c_one upd-build-newer src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (m->build <= dec->running_build) return PF_UPD_OLD;' \
    '    if (m->build > dec->running_build) return PF_UPD_OLD;'

c_one upd-floor src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (m->build <= dec->floor) return PF_UPD_FLOOR;' \
    '    if (m->build > dec->floor) return PF_UPD_FLOOR;'

c_one upd-min-from src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (m->min_from > dec->running_build) return PF_UPD_MINFROM;' \
    '    if (m->min_from <= dec->running_build) return PF_UPD_MINFROM;'

c_one apply-target-not-active tools/update/apply.c out/obj/test/tools/update/apply.o \
    tools/update 'apply,apply' \
    '    if (target == active) {' \
    '    if (target != active) {'

c_one apply-complete-last tools/update/apply.c out/obj/test/tools/update/apply.o \
    tools/update 'apply,apply' \
    '        wr = write_at(dfd, "COMPLETE", line, 65);' \
    '        wr = 0;'

c_one apply-env-flip-last tools/update/apply.c out/obj/test/tools/update/apply.o \
    tools/update 'apply,apply' \
    '        er = cfg->env.set3(cfg->env.ctx, target_txt, "0", "1");' \
    '        er = 0;'

c_one apply-readback tools/update/apply.c out/obj/test/tools/update/apply.o \
    tools/update 'apply,apply' \
    '        if (rb_n != nbytes || memcmp(rb, dig, 32) != 0) bad = 1;' \
    '        if (0) bad = 1;'

http_old=$(cat << 'EOF'
            if (!host_on_list(c->cfg.get_hosts, nhost)) {
                pf_logf("http redirect refused");
                prc = PF_HTTP_REDIRECT;
            }
EOF
)
c_one redirect-allowlist src/net/http.c out/obj/test/src/net/http.o \
    src/net 'redirect,redirect' "$http_old" '            ;'

sh_commit health-commit 'upgrade_available 0' 'upgrade_available 1'
sh_boot boot-slot-select '  setenv pf_try fallback' '  setenv pf_try ${upgrade_available}'
sh_boot boot-rollback '    run altbootcmd' '    :'

sh_commit attempts-reset-on-commit \
    '    pf_update_clear_attempts "$UPDATE_DIR" commit' '    :'
sh_commit attempts-reset-on-rollback \
    '    pf_update_clear_attempts "$UPDATE_DIR" rollback' '    :'
c_one attempts-keyed-by-manifest tools/update/apply.c out/obj/test/tools/update/apply.o \
    tools/update 'apply,apply' \
    '    if (!st.have_attempts_sha || memcmp(st.attempts_sha, man_sha, 32) != 0)
        attempts = 0;
    else
        attempts = st.apply_attempts;' \
    '    attempts = st.apply_attempts;'

zone_old='    if (pf_zone_local(zone[0] ? zone : NULL, wall, &tm, &utc_label) != 0) {'
zone_new='    if (gmtime_r(&wall, &tm) == NULL) {'
c_one window-uses-zone src/update/service.c out/obj/test/src/update/service.o \
    src/update 'svc,svc' "$zone_old" "$zone_new"
c_one touch-blocks-install src/update/sched.c out/obj/test/src/update/sched.o \
    src/update 'update,update' \
    'in->ms_since_input >= (int64_t)PF_UPD_TOUCH_IDLE_MS' '1'

sh_commit giveup-reboot '    "$SYNC"
    "$REBOOT" -f' '    :'
sh_commit giveup-bootcount-bound \
    '    if [ "$_bc" -ge "$BOOTLIMIT" ]; then' '    if false; then'
sh_commit notice-in-root-dir \
    'NOTICE_DIR=/data/var/lib/pf1007' 'NOTICE_DIR=/data/update'

c_one write-atomic-nofollow src/update/state.c out/obj/test/src/update/state.o \
    src/update 'update,update' \
    'O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644' \
    'O_WRONLY | O_CREAT | O_CLOEXEC, 0644'
c_one ack-clears-notice src/update/state.c out/obj/test/src/update/state.o \
    src/update 'update,update' \
    '    if (!in->rollback_notice && in->have_rollback_build) {' \
    '    if (0) {'

pin_old='        if (!ec || mbedtls_pk_get_type(&k->pk) != MBEDTLS_PK_ECKEY ||
            mbedtls_ecp_keypair_get_group_id(ec) != MBEDTLS_ECP_DP_SECP256R1) {'
c_one key-pin-p256 src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' "$pin_old" '        if (!ec) {'

key_old='    code = pf_upd_key_load(cfg->pubkey_path, &key);
    if (code == PF_UPD_NOFILE) return PF_UPF_NOFILE;
    if (code != PF_UPD_OK || !key || !pf_upd_key_usable(key)) {
        pf_upd_key_free(key);
        return PF_UPF_NOKEY;
    }'
c_one key-before-fetch src/update/fetch.c out/obj/test/src/update/fetch.o \
    src/update 'svc,svc' "$key_old" ''

c_one sig-reject-high-s src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (mbedtls_mpi_cmp_mpi(&s, &half) > 0) goto done;' \
    '    if (0) goto done;'
c_one sig-reject-nonminimal-der src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (p[0] < 0x80) return -1;' \
    '    if (0) return -1;'
c_one space-preflight src/update/fetch.c out/obj/test/src/update/fetch.o \
    src/update 'svc,svc' \
    '        if (freeb < need) return PF_UPF_SPACE;' \
    '        if (0) return PF_UPF_SPACE;'

prod_old='        if (strcmp(argv[i], "--pubkey") == 0 || strcmp(argv[i], "--floor") == 0 ||
            strcmp(argv[i], "--p1") == 0 || strcmp(argv[i], "--staged") == 0 ||
            strcmp(argv[i], "--build") == 0)
            return PF_UPA_USAGE;'
sh_apply_prod apply-prod-no-overrides "$prod_old" '        if (0) return PF_UPA_USAGE;'

c_one build-ceiling src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' '4294967294ull' '0xffffffffull'

printf '%s\n' '30 mutations'
if [ "$survived" -ne 0 ]; then
    exit 1
fi
exit 0
