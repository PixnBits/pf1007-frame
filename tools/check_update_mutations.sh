#!/bin/sh
# Behavioural mutations for the update anchors. One object is recompiled
# from a copy; the rest of out/bin/pf1007-test is reused. Shell anchors run
# the copied shell test. A mutation that still exits 0 has survived.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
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
    mkdir -p "$work/tmp"
    set +e
    _out=$(timeout 180 env TMPDIR="$work/tmp" "$@" "$_script" 2>&1)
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
    pf_tmp_register "$work"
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
    pf_tmp_register "$work"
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
    pf_tmp_register "$work"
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
    pf_tmp_register "$work"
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

# sign.sh computes its repository root as dirname/../.., so the copy has to
# sit two levels under that root. out/ is the build tree.
sh_sign() {
    _name=$1
    _old=$2
    _new=$3
    if [ ! -x "$ROOT/out/bin/pf1007-update-verify" ]; then
        echo "missing out/bin/pf1007-update-verify" >&2
        exit 1
    fi
    mkdir -p "$ROOT/out"
    work=$(mktemp -d "$ROOT/out/updmut-sign.XXXXXX")
    mkdir -p "$work/holder"
    cp "$ROOT/tools/release/sign.sh" "$work/holder/sign.sh"
    chmod 755 "$work/holder/sign.sh"
    apply_edit "$work/holder/sign.sh" "$_old" "$_new"
    if cmp -s "$ROOT/tools/release/sign.sh" "$work/holder/sign.sh"; then
        echo "mutation $_name did not change sign.sh" >&2
        exit 1
    fi
    run_captured "$_name" "$ROOT/tests/update/test_sign_sh.sh" \
        env PF_SIGN_SH="$work/holder/sign.sh"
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

zone_old='    if (pf_zone_local(use, wall, &tm, &utc_label) != 0) {'
zone_new='    if (gmtime_r(&wall, &tm) == NULL) {'
c_one window-uses-zone src/update/service.c out/obj/test/src/update/service.o \
    src/update 'svc,svc' "$zone_old" "$zone_new"
c_one touch-blocks-install src/update/sched.c out/obj/test/src/update/sched.o \
    src/update 'update,update' \
    'in->ms_since_input >= (int64_t)PF_UPD_TOUCH_IDLE_MS' '1'
c_one off-check-now src/update/sched.c out/obj/test/src/update/sched.o \
    src/update 'update,update' \
    'if (!in->check_now) return; /* off-check-now */' \
    'if (1) return; /* off-check-now */'
c_one disabled-keeps-last-check src/update/service.c out/obj/test/src/update/service.o \
    src/update 'svc,svc' \
    'publish(PF_UPD_ST_DISABLED, st.running_build, st.last_check_wall, 0); /* disabled-keeps-last-check */' \
    'publish(PF_UPD_ST_DISABLED, st.running_build, 0, 0); /* disabled-keeps-last-check */'
c_one off-shows-ready src/update/service.c out/obj/test/src/update/service.o \
    src/update 'svc,svc' \
    'if (st.staged_ready) { /* off-shows-ready */' \
    'if (0) { /* off-shows-ready */'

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

key_old='    code = pf_upd_keyset_load_effective(cfg->pubkey_path, cfg->floor_dir, &ks);
    if (code == PF_UPD_NOFILE) return PF_UPF_NOFILE;
    if (code != PF_UPD_OK || !ks || !pf_upd_keyset_usable(ks)) {
        pf_upd_keyset_free(ks);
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

c_one p256-only-all-keys src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (!pinned) return 0;' \
    '    if (0) return 0;'
c_one multikey-either-accepts src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    for (i = 0; i < ks->count; i++) {' \
    '    for (i = 0; i < 1; i++) {'
c_one keyset-backup-only src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    bk = (trust && trust->count > 1) ? trust->key[1] : NULL;' \
    '    bk = (trust && trust->count > 1) ? trust->key[0] : NULL;'
c_one keyset-monotonic src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (parsed->number == 0 || parsed->number <= trust->number) {' \
    '    if (parsed->number == 0 || parsed->number < trust->number) {'
c_one keyset-persist-never-lowers src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (have != 0 && num <= have) return PF_UPD_KEYSET;' \
    '    if (0) return PF_UPD_KEYSET;'
slot_old=$(cat << 'EOF'
    if (mbedtls_sha256_update(&ctx, (const unsigned char *)prefix, sizeof prefix - 1) != 0 ||
        mbedtls_sha256_update(&ctx, (const unsigned char *)slotln, (size_t)sn) != 0)
        goto bad;
EOF
)
c_one slot-in-signed-bytes src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' "$slot_old" '    if (0) goto bad;'
c_one jump-cap src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (m->build > base && m->build - base > (uint32_t)PF_UPD_BUILD_JUMP_MAX) return PF_UPD_JUMP;' \
    '    if (0) return PF_UPD_JUMP;'
c_one issued-at-monotonic src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (dec->issued_at != 0 && m->issued_at < dec->issued_at) return PF_UPD_STALE;' \
    '    if (dec->issued_at != 0 && m->issued_at > dec->issued_at) return PF_UPD_STALE;'
c_one issued-at-no-clock src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (0) pf_upd_time_read();' \
    '    if (1) pf_upd_time_read();'
c_one board-checked src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' \
    '    if (strcmp(m->board, PF_UPD_MODEL) != 0) return PF_UPD_BOARD;' \
    '    if (0) return PF_UPD_BOARD;'

sign_old=$(cat << 'EOF'
if ! pf_sign_selfcheck "$pub" "$msga" "$siga" || ! pf_sign_selfcheck "$pub" "$msgb" "$sigb"; then
    echo "signature did not verify" >&2
    rm -f "$siga" "$sigb" "$pub" "$msga" "$msgb"
    exit 1
fi
EOF
)
sh_sign sign-self-verify-slots "$sign_old" 'true'
sh_commit commit-moves-issued-at \
    '    pf_update_move_issued' '    :'

c_one nonreg-open src/update/state.c out/obj/test/src/update/state.o \
    src/update 'update,update' \
    '    fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);' \
    '    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);'
issued_jump_old=$(cat << 'EOF'
    if (dec->issued_at == 0) {
        if (m->issued_at > PF_UPD_ISSUED_CEILING) return PF_UPD_ISSUED;
    } else if (m->issued_at > dec->issued_at &&
               m->issued_at - dec->issued_at > PF_UPD_ISSUED_JUMP_MAX) {
        return PF_UPD_ISSUED;
    }
EOF
)
c_one issued-jump-cap src/update/manifest.c out/obj/test/src/update/manifest.o \
    src/update 'update,update' "$issued_jump_old" '    if (0) return PF_UPD_ISSUED;'
ui_floor_new=$(cat << 'EOF'
    /* mutation-anchor: ui-no-floor-write */
    n = fmt_num(buf, sizeof buf, in->floor);
    if (n < 0 || write_atomic(p->floor_dir, "update.floor", buf, (size_t)n) != 0) return -1;
    n = fmt_num(buf, sizeof buf, in->bad_build);
    if (n < 0 || write_atomic(p->floor_dir, "bad_build", buf, (size_t)n) != 0) return -1;
EOF
)
c_one ui-no-floor-write src/update/state.c out/obj/test/src/update/state.o \
    src/update 'update,update' \
    '    /* mutation-anchor: ui-no-floor-write */' "$ui_floor_new"
c_one keyset-corrupt-fails-closed src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (any) {
        pf_upd_keyset_free(image);
        return PF_UPD_NOKEY;
    }' \
    '    if (0) {
        pf_upd_keyset_free(image);
        return PF_UPD_NOKEY;
    }'
c_one keyset-two-distinct src/update/pubkey.c out/obj/test/src/update/pubkey.o \
    src/update 'update,update' \
    '    if (!keys_distinct(ks->key[0], ks->key[1])) {' \
    '    if (0) {'
sh_commit commit-ack-clears-notice \
    '        rm -f "$_notice" "$_ack"' '        :'

ack_bound_old=$(cat << 'EOF'
    _sz=$(stat -c %s -- "$_ack" 2>/dev/null) || _sz=
    case "$_sz" in
        ''|*[!0-9]*)
            rm -f "$_ack"
            return 0
            ;;
    esac
    if [ "$_sz" -gt 16 ]; then
        rm -f "$_ack"
        return 0
    fi
    _got=$(timeout 2 head -c 17 -- "$_ack" && printf .) || {
        rm -f "$_ack"
        return 0
    }
    _raw=${_got%.}
    if [ "${#_raw}" -gt 16 ]; then
        rm -f "$_ack"
        return 0
    fi
    _raw=$(printf '%s' "$_raw" | tr -d '\r')
EOF
)
ack_bound_new=$(cat << 'EOF'
    _raw=$(tr -d '\r' < "$_ack")
EOF
)
sh_commit ack-size-bound "$ack_bound_old" "$ack_bound_new"

staged_old=$(cat << 'EOF'
    /* mutation-anchor: staged-not-symlink */
    {
        struct stat staged_st;
        if (lstat(cfg->staged_dir, &staged_st) == 0 && !S_ISDIR(staged_st.st_mode)) {
            rc = PF_UPA_IO;
            goto out;
        }
    }
    /* mutation-anchor: staged-not-symlink-end */
EOF
)
staged_new=$(cat << 'EOF'
    /* mutation-anchor: staged-not-symlink */
    /* mutation-anchor: staged-not-symlink-end */
EOF
)
c_one staged-not-symlink tools/update/apply.c out/obj/test/tools/update/apply.o \
    tools/update 'apply,apply' "$staged_old" "$staged_new"

c_one nonreg-isreg src/update/state.c out/obj/test/src/update/state.o \
    src/update 'update,update' \
    '    /* mutation-anchor: nonreg-isreg */
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {' \
    '    /* mutation-anchor: nonreg-isreg */
    if (fstat(fd, &st) != 0 || st.st_size < 0) {'

printf '%s\n' '51 mutations'
if [ "$survived" -ne 0 ]; then
    exit 1
fi
exit 0
