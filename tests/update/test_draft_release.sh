#!/bin/sh
# Draft-release tooling: workflow static gates, unsigned-build refusals,
# argument handling, and verify-draft compare. Does not sign, does not
# open a key, and does not run make image-sd.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
T=$(mktemp -d "${TMPDIR:-/tmp}/draftrel.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT

BUILD=$ROOT/tools/release/build-unsigned.sh
VERIFY=$ROOT/tools/release/verify-draft.sh
WF=$ROOT/.github/workflows/draft-release-build.yml

fail() {
    echo "draft-release: $*" >&2
    exit 1
}

want_fail() {
    _wf_rc=$1
    _wf_log=$2
    _wf_pat=$3
    _wf_why=$4
    if [ "$_wf_rc" -eq 0 ]; then
        echo "$_wf_why" >&2
        cat "$_wf_log" >&2
        exit 1
    fi
    if ! grep -q "$_wf_pat" "$_wf_log"; then
        echo "$_wf_why (no '$_wf_pat')" >&2
        cat "$_wf_log" >&2
        exit 1
    fi
}

# 0 = a run: value contains ${{ inputs.
wf_run_has_inputs_expr() {
    awk '
        BEGIN { found=0; inrun=0; rind=0 }
        {
            raw = $0
            sub(/\r$/, "", raw)
        }
        match(raw, /^[[:space:]]*(-[[:space:]]+)?run:[[:space:]]*/) {
            rest = substr(raw, RSTART + RLENGTH)
            match(raw, /^[[:space:]]*/)
            rind = RLENGTH
            if (rest ~ /^[|>][-+]?[[:space:]]*$/) {
                inrun = 1
                next
            }
            if (rest ~ /\$\{\{[[:space:]]*inputs\./) {
                found = 1
                exit
            }
            inrun = 0
            next
        }
        inrun {
            if (raw ~ /^[[:space:]]*$/) next
            match(raw, /^[[:space:]]*/)
            ind = RLENGTH
            if (ind <= rind) {
                inrun = 0
            } else if (raw ~ /\$\{\{[[:space:]]*inputs\./) {
                found = 1
                exit
            }
        }
        END { exit found ? 0 : 1 }
    ' "$1"
}

# 0 when _wf has a step before the build-unsigned.sh step that drops Docker
# Hub credentials. GITHUB_ENV is read on the next step, so logout in the
# build step itself does not count. No registry mirror.
wf_anon_pull_reason() {
    _wf=$1
    _build=$(awk '/build-unsigned\.sh/ { print NR; exit }' "$_wf")
    if [ -z "$_build" ]; then
        echo "no build-unsigned.sh step"
        return 1
    fi
    _bstep=$(awk -v n="$_build" 'NR<=n && /^      - / { line=NR } END { if (line) print line }' "$_wf")
    if [ -z "$_bstep" ]; then
        echo "build-unsigned.sh is not in a step"
        return 1
    fi
    _logout=$(awk -v b="$_bstep" 'NR < b && /docker logout/ { print NR; exit }' "$_wf")
    if [ -z "$_logout" ]; then
        echo "no docker logout before the build step"
        return 1
    fi
    _lstep=$(awk -v n="$_logout" 'NR<=n && /^      - / { line=NR } END { if (line) print line }' "$_wf")
    if [ -z "$_lstep" ] || [ "$_lstep" -ge "$_bstep" ]; then
        echo "docker logout is not in a step before the build"
        return 1
    fi
    _step=$T/anon-step.txt
    sed -n "${_lstep},$((_bstep - 1))p" "$_wf" > "$_step"
    if ! grep -q 'docker logout || true' "$_step"; then
        echo "docker logout failure is not ignored"
        return 1
    fi
    if ! grep -q 'mktemp -d' "$_step"; then
        echo "DOCKER_CONFIG is not a fresh directory"
        return 1
    fi
    if ! grep -q 'DOCKER_CONFIG=' "$_step"; then
        echo "anonymous-pull step does not set DOCKER_CONFIG"
        return 1
    fi
    if ! grep -q 'GITHUB_ENV' "$_step"; then
        echo "DOCKER_CONFIG is not exported via GITHUB_ENV"
        return 1
    fi
    if ! grep -q 'config.json' "$_step"; then
        echo "anonymous-pull step does not write config.json"
        return 1
    fi
    if ! grep -q "'{}'" "$_step"; then
        echo "docker config is not an empty object"
        return 1
    fi
    if grep -qE 'mirror\.gcr\.io|public\.ecr\.aws|registry-mirrors' "$_wf"; then
        echo "workflow adds a registry mirror"
        return 1
    fi
    return 0
}

[ -f "$WF" ] || fail "missing $WF"
[ -x "$BUILD" ] || fail "missing executable $BUILD"
[ -x "$VERIFY" ] || fail "missing executable $VERIFY"

# --- workflow static checks ---
grep -q 'workflow_dispatch' "$WF" || fail "workflow is not workflow_dispatch"
# Any of these event keys, including pull_request, is rejected.
bad_on='^[[:space:]]*(push|pull_request|pull_request_target|release|schedule|workflow_call|workflow_run|issues|issue_comment|merge_group|repository_dispatch):'
if grep -qE "$bad_on" "$WF"; then
    fail "workflow trigger is not workflow_dispatch only"
fi
# Cheap negative case: the same check rejects a pull_request trigger.
pr_try=$T/wf-pr.yml
printf '%s\n' 'on:' '  workflow_dispatch:' '  pull_request:' '    branches: [main]' > "$pr_try"
grep -qE '^[[:space:]]*pull_request:' "$pr_try" || fail "negative case did not insert pull_request"
if ! grep -qE "$bad_on" "$pr_try"; then
    fail "pull_request trigger was not rejected"
fi
for ev in pull_request_target workflow_run merge_group repository_dispatch; do
    printf '%s\n' 'on:' "  $ev:" > "$T/wf-$ev.yml"
    if ! grep -qE "$bad_on" "$T/wf-$ev.yml"; then
        fail "$ev trigger was not rejected"
    fi
done
if grep -qE 'contents:[[:space:]]*write' "$WF"; then
    fail "workflow has contents: write"
fi
grep -qE 'contents:[[:space:]]*read' "$WF" || fail "workflow lacks contents: read"
if grep -q 'secrets.' "$WF"; then
    fail "workflow references secrets."
fi
if grep -q 'sign.sh' "$WF"; then
    fail "workflow mentions sign.sh"
fi
if grep -qE 'gh[[:space:]]+release|action-gh-release|actions/create-release|softprops/action-gh-release|ncipollo/release-action' "$WF"; then
    fail "workflow creates a release"
fi
grep -q 'build-unsigned.sh' "$WF" || fail "workflow does not run build-unsigned.sh"
if grep -qiE 'cdn\.|jsdelivr|unpkg|cdnjs' "$WF"; then
    fail "workflow references an external CDN"
fi

# Anonymous Docker Hub pulls. The checker is exercised on fixtures first.
cat > "$T/anon-good.yml" << 'EOF'
jobs:
  build-unsigned:
    steps:
      - name: Pull build images anonymously
        run: |
          docker logout || true
          cfg=$(mktemp -d "${RUNNER_TEMP:-/tmp}/docker-config.XXXXXX")
          printf '%s\n' '{}' > "$cfg/config.json"
          printf 'DOCKER_CONFIG=%s\n' "$cfg" >> "$GITHUB_ENV"
      - name: Build unsigned assets
        run: ./tools/release/build-unsigned.sh --version "$PF_V" --build "$PF_B"
EOF
if ! wf_anon_pull_reason "$T/anon-good.yml" >/dev/null; then
    fail "anonymous-pull checker rejected a good step"
fi
cat > "$T/anon-same.yml" << 'EOF'
jobs:
  build-unsigned:
    steps:
      - name: Build unsigned assets
        run: |
          docker logout || true
          cfg=$(mktemp -d "${RUNNER_TEMP:-/tmp}/docker-config.XXXXXX")
          printf '%s\n' '{}' > "$cfg/config.json"
          printf 'DOCKER_CONFIG=%s\n' "$cfg" >> "$GITHUB_ENV"
          ./tools/release/build-unsigned.sh --version "$PF_V" --build "$PF_B"
EOF
if wf_anon_pull_reason "$T/anon-same.yml" >/dev/null; then
    fail "anonymous-pull checker allowed logout in the build step"
fi
cp "$T/anon-good.yml" "$T/anon-mirror.yml"
printf '%s\n' '          mirror.gcr.io' >> "$T/anon-mirror.yml"
if wf_anon_pull_reason "$T/anon-mirror.yml" >/dev/null; then
    fail "anonymous-pull checker allowed a registry mirror"
fi
if ! _anon_why=$(wf_anon_pull_reason "$WF"); then
    fail "anonymous Docker Hub pull: $_anon_why"
fi

uses=$(grep -E '^[[:space:]]*uses:' "$WF" || true)
[ -n "$uses" ] || fail "workflow has no uses:"
printf '%s\n' "$uses" | while IFS= read -r line; do
    case "$line" in
        *uses:[[:space:]]*docker://*)
            fail "workflow uses a docker:// action"
            ;;
    esac
    pin=$(printf '%s\n' "$line" | sed -n 's/.*uses:[[:space:]]*[^@[:space:]]*@\([0-9a-f]*\).*/\1/p')
    n=$(printf '%s' "$pin" | wc -c)
    if [ "$n" -ne 40 ]; then
        echo "unpinned uses: $line" >&2
        exit 1
    fi
    case "$pin" in
        *[!0-9a-f]*)
            echo "uses pin is not lowercase hex: $line" >&2
            exit 1
            ;;
    esac
done || fail "a uses: line is not pinned to a 40-hex SHA"

cat > "$T/wf-run-expr.yml" << 'EOF'
jobs:
  x:
    steps:
      - run: echo "${{ inputs.version }}"
EOF
wf_run_has_inputs_expr "$T/wf-run-expr.yml" || fail "did not detect inputs expression in run:"
cat > "$T/wf-run-block.yml" << 'EOF'
jobs:
  x:
    steps:
      - run: |
          echo "${{ inputs.build }}"
EOF
wf_run_has_inputs_expr "$T/wf-run-block.yml" || fail "did not detect inputs expression in a run: block"
cat > "$T/wf-env-ok.yml" << 'EOF'
jobs:
  x:
    steps:
      - env:
          PF_V: ${{ inputs.version }}
        run: echo "$PF_V"
EOF
if wf_run_has_inputs_expr "$T/wf-env-ok.yml"; then
    fail "env: inputs expression was treated as run:"
fi
if wf_run_has_inputs_expr "$WF"; then
    fail "workflow run: interpolates GitHub inputs"
fi

grep -q 'pipefail' "$BUILD" || fail "build-unsigned.sh lacks pipefail"
grep -q 'pipefail' "$VERIFY" || fail "verify-draft.sh lacks pipefail"
grep -q 'rehearsal only, not for signing' "$VERIFY" || fail "verify-draft lacks rehearsal footer"
grep -q 'gpg.minTrustLevel=fully' "$VERIFY" || fail "verify-draft does not require a trusted tag key"
if grep -q 'tag -v' "$VERIFY"; then
    fail "verify-draft still uses git tag -v"
fi

# --- build-unsigned refusals and args (fake make: never image-sd) ---
mkdir -p "$T/bin"
printf '%s\n' '#!/bin/sh' 'echo MAKE-RAN >&2' 'exit 0' > "$T/bin/make"
chmod +x "$T/bin/make"
PATH="$T/bin:$PATH"
export PATH

run_build() {
    set +e
    env -u PF_DEV_CONSOLE -u PF_DEV_CONSOLE_CONFIRM -u PF_FIRMWARE_DIR \
        -u PF_FIRMWARE_CONFIRM "$BUILD" "$@" >"$T/b.out" 2>"$T/b.err"
    b_rc=$?
    set -e
}

run_build_keepenv() {
    set +e
    "$@" >"$T/b.out" 2>"$T/b.err"
    b_rc=$?
    set -e
}

ran_make() {
    grep -q 'MAKE-RAN' "$T/b.out" "$T/b.err"
}

run_build --dry-run
[ "$b_rc" -eq 0 ] || fail "dry-run defaults failed: $(cat "$T/b.err")"
ran_make && fail "dry-run ran make"
cat "$T/b.out" "$T/b.err" > "$T/b.all"
grep -q '1.0.0' "$T/b.all" || fail "dry-run did not print version 1.0.0"
grep -qE '(^|[[:space:]:=])1($|[[:space:]])' "$T/b.all" || fail "dry-run did not print build 1"
if grep -q 'sign.sh' "$T/b.all"; then
    fail "dry-run mentioned sign.sh"
fi

run_build --dry-run --version 1.2.3 --build 9 --out "$T/out-args"
[ "$b_rc" -eq 0 ] || fail "dry-run with args failed: $(cat "$T/b.err")"
cat "$T/b.out" "$T/b.err" > "$T/b.all"
grep -q '1.2.3' "$T/b.all" || fail "dry-run did not print --version"
grep -q '9' "$T/b.all" || fail "dry-run did not print --build"

PF_SRC_CACHE="$T/src-cache" run_build --dry-run
[ "$b_rc" -eq 0 ] || fail "dry-run with PF_SRC_CACHE failed"
cat "$T/b.out" "$T/b.err" > "$T/b.all"
grep -q "$T/src-cache" "$T/b.all" || fail "dry-run did not honour PF_SRC_CACHE"

run_build --nope
[ "$b_rc" -ne 0 ] || fail "unknown flag was accepted"
run_build --version
[ "$b_rc" -ne 0 ] || fail "missing --version value was accepted"
run_build --dry-run --version '1.0.0x' --build 1
want_fail "$b_rc" "$T/b.err" 'version' 'bad version 1.0.0x'
run_build --dry-run --version 01.0.0 --build 1
want_fail "$b_rc" "$T/b.err" 'version' 'leading-zero version'
run_build --dry-run --version 1.0.0 --build 0
want_fail "$b_rc" "$T/b.err" 'build' 'build 0'
run_build --dry-run --version 1.0.0 --build 4294967295
want_fail "$b_rc" "$T/b.err" 'build' 'build 4294967295'
run_build --dry-run --version 1.0.0 --build 01
want_fail "$b_rc" "$T/b.err" 'build' 'build 01'
run_build --dry-run --version 1.0.0 --build abc
want_fail "$b_rc" "$T/b.err" 'build' 'build abc'

run_build_keepenv env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE PF_DEV_CONSOLE=1 \
    "$BUILD" --dry-run
want_fail "$b_rc" "$T/b.err" 'PF_DEV_CONSOLE' 'PF_DEV_CONSOLE=1'
ran_make && fail "PF_DEV_CONSOLE=1 ran make"

run_build_keepenv env -u PF_FIRMWARE_DIR -u PF_NO_FIRMWARE PF_DEV_CONSOLE=0 \
    "$BUILD" --dry-run
want_fail "$b_rc" "$T/b.err" 'PF_DEV_CONSOLE' 'PF_DEV_CONSOLE=0'
ran_make && fail "PF_DEV_CONSOLE=0 ran make"

run_build_keepenv env -u PF_DEV_CONSOLE PF_FIRMWARE_DIR="$T/fw" \
    "$BUILD" --dry-run
want_fail "$b_rc" "$T/b.err" 'firmware' 'PF_FIRMWARE_DIR'
ran_make && fail "PF_FIRMWARE_DIR ran make"

run_build_keepenv env -u PF_DEV_CONSOLE -u PF_FIRMWARE_DIR PF_NO_FIRMWARE=0 \
    "$BUILD" --dry-run
want_fail "$b_rc" "$T/b.err" 'PF_NO_FIRMWARE' 'PF_NO_FIRMWARE=0'
ran_make && fail "PF_NO_FIRMWARE=0 ran make"

if grep -q 'sign.sh' "$BUILD"; then
    fail "build-unsigned.sh mentions sign.sh"
fi

# --- verify-draft compare ---
write_assets() {
    _d=$1
    mkdir -p "$_d"
    printf '%s\n' "$2" > "$_d/pf1007-sd.img"
    printf '%s\n' "$3" > "$_d/zImage"
    printf '%s\n' "$4" > "$_d/sun8i-a33-pf1007-emmc.dtb"
    printf '%s\n' "$5" > "$_d/uInitrd"
    (cd "$_d" && sha256sum pf1007-sd.img zImage sun8i-a33-pf1007-emmc.dtb uInitrd > SHA256SUMS)
}

write_assets "$T/a" sd-a z-a dtb-a init-a
write_assets "$T/b" sd-a z-a dtb-a init-a

run_verify() {
    set +e
    "$@" >"$T/v.out" 2>"$T/v.err"
    v_rc=$?
    set -e
    cat "$T/v.out" "$T/v.err" > "$T/v.all"
}

run_verify "$VERIFY" --compare-only "$T/a" "$T/b"
[ "$v_rc" -eq 0 ] || fail "identical dirs failed: $(cat "$T/v.all")"
grep -q 'rehearsal only, not for signing' "$T/v.all" || fail "compare-only did not print rehearsal"
if grep -q 'tools/release/sign.sh' "$T/v.all"; then
    fail "compare-only printed sign.sh"
fi

write_assets "$T/changed" sd-a z-a dtb-a init-a
printf 'x' >> "$T/changed/zImage"
(cd "$T/changed" && sha256sum pf1007-sd.img zImage sun8i-a33-pf1007-emmc.dtb uInitrd > SHA256SUMS)
run_verify "$VERIFY" --compare-only "$T/a" "$T/changed"
want_fail "$v_rc" "$T/v.all" 'zImage' 'changed byte'
if grep -q 'tools/release/sign.sh' "$T/v.all"; then
    fail "changed byte printed sign.sh"
fi

write_assets "$T/missing" sd-a z-a dtb-a init-a
rm -f "$T/missing/uInitrd"
(cd "$T/missing" && sha256sum pf1007-sd.img zImage sun8i-a33-pf1007-emmc.dtb > SHA256SUMS)
run_verify "$VERIFY" --compare-only "$T/a" "$T/missing"
want_fail "$v_rc" "$T/v.all" 'uInitrd' 'missing file'
if grep -q 'tools/release/sign.sh' "$T/v.all"; then
    fail "missing file printed sign.sh"
fi

write_assets "$T/extra" sd-a z-a dtb-a init-a
printf 'e\n' > "$T/extra/extra.bin"
run_verify "$VERIFY" --compare-only "$T/a" "$T/extra"
want_fail "$v_rc" "$T/v.all" 'extra.bin' 'extra file'
if grep -q 'tools/release/sign.sh' "$T/v.all"; then
    fail "extra file printed sign.sh"
fi

run_verify "$VERIFY"
[ "$v_rc" -ne 0 ] || fail "verify-draft with no args succeeded"
run_verify "$VERIFY" --compare-only "$T/a"
[ "$v_rc" -ne 0 ] || fail "compare-only with one dir succeeded"

if grep -E '(^|[[:space:]])\$ROOT/tools/release/sign\.sh([[:space:]]|$)' "$VERIFY"; then
    fail "verify-draft.sh invokes sign.sh"
fi

# --- git tag -v via a throwaway clone and GNUPGHOME (never the real repo) ---
if ! command -v gpg >/dev/null 2>&1; then
    echo "skip tag-check tests: gpg missing"
else
    GNUPGHOME=$T/gnupg
    export GNUPGHOME
    mkdir -m 700 "$GNUPGHOME"
    cat > "$GNUPGHOME/key.batch" << 'EOF'
%no-protection
Key-Type: EDDSA
Key-Curve: Ed25519
Subkey-Type: ECDH
Subkey-Curve: Curve25519
Name-Real: SC50 Test
Name-Email: sc50@invalid
Expire-Date: 0
%commit
EOF
    if ! gpg --batch --generate-key "$GNUPGHOME/key.batch" >"$T/gpg.out" 2>"$T/gpg.err"; then
        echo "skip tag-check tests: gpg --generate-key failed"
        cat "$T/gpg.err" >&2
        unset GNUPGHOME
    else
        fpr=$(gpg --list-secret-keys --with-colons | awk -F: '/^fpr:/{print $10; exit}')
        [ -n "$fpr" ] || fail "gpg produced no fingerprint"
        git clone --no-hardlinks --quiet "$ROOT" "$T/clone"
        git -C "$T/clone" config user.email sc50@invalid
        git -C "$T/clone" config user.name 'SC50 Test'
        git -C "$T/clone" config user.signingkey "$fpr"
        git -C "$T/clone" config gpg.program "$(command -v gpg)"
        # The clone is HEAD; copy the working script so this test covers
        # uncommitted verify-draft.sh without tagging the real repo.
        cp -f "$VERIFY" "$T/clone/tools/release/verify-draft.sh"
        chmod +x "$T/clone/tools/release/verify-draft.sh"
        CLONE_HEAD=$(git -C "$T/clone" rev-parse HEAD)
        git -C "$T/clone" tag -s -u "$fpr" -m 'sc50 good' v-sc50-good
        CLONE_VERIFY=$T/clone/tools/release/verify-draft.sh
        [ -x "$CLONE_VERIFY" ] || fail "clone missing verify-draft.sh"

        run_verify env GNUPGHOME="$GNUPGHOME" "$CLONE_VERIFY" \
            --tag v-sc50-good --main HEAD --compare-only "$T/a" "$T/b"
        [ "$v_rc" -eq 0 ] || fail "signed tag + matching assets failed: $(cat "$T/v.all")"
        grep -q 'verified' "$T/v.all" || fail "good tag did not print verified"
        grep -q 'rehearsal only, not for signing' "$T/v.all" || fail "good tag compare-only did not print rehearsal"
        if grep -q 'tools/release/sign.sh' "$T/v.all"; then
            fail "compare-only printed sign.sh"
        fi

        mkdir -m 700 "$T/gnupg-untrusted"
        gpg --batch --export "$fpr" > "$T/pub.gpg"
        GNUPGHOME=$T/gnupg-untrusted gpg --batch --import "$T/pub.gpg" >/dev/null 2>&1
        echo "${fpr}:3:" | GNUPGHOME=$T/gnupg-untrusted gpg --import-ownertrust >/dev/null 2>&1
        run_verify env GNUPGHOME="$T/gnupg-untrusted" "$CLONE_VERIFY" \
            --tag v-sc50-good --main HEAD --compare-only "$T/a" "$T/b"
        [ "$v_rc" -ne 0 ] || fail "untrusted signing key was accepted"
        if grep -q 'tools/release/sign.sh' "$T/v.all"; then
            fail "untrusted key printed sign.sh"
        fi

        run_verify env GNUPGHOME="$GNUPGHOME" "$CLONE_VERIFY" \
            --tag v-sc50-good --main HEAD \
            --signer 0000000000000000000000000000000000000000 \
            --compare-only "$T/a" "$T/b"
        want_fail "$v_rc" "$T/v.all" 'signer' 'wrong --signer'

        fpr_lc=$(printf '%s' "$fpr" | tr 'A-F' 'a-f')
        run_verify env GNUPGHOME="$GNUPGHOME" "$CLONE_VERIFY" \
            --tag v-sc50-good --main HEAD --signer "$fpr_lc" \
            --compare-only "$T/a" "$T/b"
        [ "$v_rc" -eq 0 ] || fail "matching --signer failed: $(cat "$T/v.all")"
        grep -q 'rehearsal only, not for signing' "$T/v.all" || \
            fail "trusted --signer compare-only did not print rehearsal"

        git -C "$T/clone" checkout --quiet -B sc50-wrong
        git -C "$T/clone" -c user.email=sc50@invalid -c user.name='SC50 Test' \
            commit --allow-empty --quiet -m 'wrong'
        git -C "$T/clone" tag -s -u "$fpr" -m 'sc50 wrong' v-sc50-wrong
        git -C "$T/clone" checkout --quiet "$CLONE_HEAD"
        run_verify env GNUPGHOME="$GNUPGHOME" "$CLONE_VERIFY" \
            --tag v-sc50-wrong --main "$CLONE_HEAD" --compare-only "$T/a" "$T/b"
        want_fail "$v_rc" "$T/v.all" 'v-sc50-wrong' 'signed tag on wrong commit'
        if grep -q 'tools/release/sign.sh' "$T/v.all"; then
            fail "wrong-commit tag printed sign.sh"
        fi

        git -C "$T/clone" tag v-sc50-unsigned
        run_verify env GNUPGHOME="$GNUPGHOME" "$CLONE_VERIFY" \
            --tag v-sc50-unsigned --main HEAD --compare-only "$T/a" "$T/b"
        [ "$v_rc" -ne 0 ] || fail "unsigned tag was accepted"
        if grep -q 'tools/release/sign.sh' "$T/v.all"; then
            fail "unsigned tag printed sign.sh"
        fi

        git -C "$ROOT" show-ref --verify --quiet refs/tags/v-sc50-good && \
            fail "test tag leaked into the real repo"
        git -C "$ROOT" show-ref --verify --quiet refs/tags/v-sc50-wrong && \
            fail "wrong test tag leaked into the real repo"
        git -C "$ROOT" show-ref --verify --quiet refs/tags/v-sc50-unsigned && \
            fail "unsigned test tag leaked into the real repo"
        unset GNUPGHOME
    fi
fi

echo "test_draft_release ok"
