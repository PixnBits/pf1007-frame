#!/bin/sh
# Growth check for tests/flows/known-failing.txt.
# A new Fnn versus git merge-base HEAD origin/main fails.
# A larger list is approved by CODEOWNERS review, not a commit message.
# Shrinking or staying the same is fine. No environment variable skips this.
# Missing git, a missing origin/main, or a failed merge-base fails the check.
set -eu
PF_TMP_HELPER=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

ids_of() {
    file=$1
    if [ ! -f "$file" ]; then
        return 0
    fi
    awk '
        /^[[:space:]]*(#|$)/ { next }
        /^F[0-9][0-9][[:space:]]+[^[:space:]].*$/ { print substr($0, 1, 3); next }
        { exit 2 }
    ' "$file"
}

growth_check() {
    root=$1
    list=$root/tests/flows/known-failing.txt
    basefile=""
    nowraw=""
    baseraw=""
    nowids=""
    baseids=""
    cleanup() {
        rm -f "$basefile" "$nowraw" "$baseraw" "$nowids" "$baseids"
    }
    if ! command -v git >/dev/null 2>&1; then
        echo "known-failing growth check failed: git unavailable" >&2
        return 1
    fi
    if ! git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo "known-failing growth check failed: git unavailable" >&2
        return 1
    fi
    if ! git -C "$root" rev-parse --verify origin/main >/dev/null 2>&1; then
        echo "known-failing growth check failed: origin/main unavailable" >&2
        return 1
    fi
    base=$(git -C "$root" merge-base HEAD origin/main) || {
        echo "known-failing growth check failed: merge-base failed" >&2
        return 1
    }
    basefile=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfbase.XXXXXX")
    pf_tmp_register "$basefile"
    nowraw=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfnow.XXXXXX")
    pf_tmp_register "$nowraw"
    baseraw=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfraw.XXXXXX")
    pf_tmp_register "$baseraw"
    nowids=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfids.XXXXXX")
    pf_tmp_register "$nowids"
    baseids=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfbaseids.XXXXXX")
    pf_tmp_register "$baseids"
    if git -C "$root" cat-file -e "$base:tests/flows/known-failing.txt" 2>/dev/null; then
        git -C "$root" show "$base:tests/flows/known-failing.txt" > "$basefile"
    else
        : > "$basefile"
    fi
    if ! ids_of "$list" > "$nowraw"; then
        echo "known-failing list is malformed" >&2
        cleanup
        return 1
    fi
    if ! ids_of "$basefile" > "$baseraw"; then
        echo "base known-failing list is malformed" >&2
        cleanup
        return 1
    fi
    sort -u "$nowraw" > "$nowids"
    sort -u "$baseraw" > "$baseids"
    gained=$(comm -13 "$baseids" "$nowids" || true)
    cleanup
    if [ -n "$gained" ]; then
        echo "known-failing list grew; approval is a CODEOWNERS review, not a commit message:" >&2
        printf '%s\n' "$gained" >&2
        return 1
    fi
    return 0
}

repo_id() {
    git -C "$1" config user.email flow@example.com
    git -C "$1" config user.name flow
}

self_test() {
    scratch=$(mktemp -d "${TMPDIR:-/tmp}/pf1007-kf-XXXXXX")
    pf_tmp_register "$scratch"
    trap 'rm -rf "$scratch"' EXIT INT TERM
    err=$scratch/err
    oldpath=$PATH

    mkdir -p "$scratch/nogit"
    PATH=$scratch/nogit
    if growth_check "$scratch" 2>"$err"; then
        PATH=$oldpath
        echo "missing git should fail" >&2
        return 1
    fi
    PATH=$oldpath
    if ! grep -F -q "known-failing growth check failed: git unavailable" "$err"; then
        echo "missing git message" >&2
        return 1
    fi

    nr=$scratch/norepo
    mkdir -p "$nr"
    if growth_check "$nr" 2>"$err"; then
        echo "non-repo should fail" >&2
        return 1
    fi
    if ! grep -F -q "known-failing growth check failed: git unavailable" "$err"; then
        echo "non-repo message" >&2
        return 1
    fi

    bare=$scratch/no-origin
    git -C "$scratch" init -q -b main "$bare"
    repo_id "$bare"
    mkdir -p "$bare/tests/flows"
    printf '# empty\n' > "$bare/tests/flows/known-failing.txt"
    git -C "$bare" add tests/flows/known-failing.txt
    git -C "$bare" -c commit.gpgsign=false commit -q -m "base"
    if growth_check "$bare" 2>"$err"; then
        echo "missing origin/main should fail" >&2
        return 1
    fi
    if ! grep -F -q "known-failing growth check failed: origin/main unavailable" "$err"; then
        echo "origin/main message" >&2
        return 1
    fi

    side=$scratch/unrelated
    git -C "$scratch" init -q -b main "$side"
    repo_id "$side"
    mkdir -p "$side/tests/flows"
    printf '# empty\n' > "$side/tests/flows/known-failing.txt"
    git -C "$side" add tests/flows/known-failing.txt
    git -C "$side" -c commit.gpgsign=false commit -q -m "main root"
    git -C "$side" checkout -q --orphan other
    printf 'other\n' > "$side/other.txt"
    git -C "$side" add other.txt
    git -C "$side" -c commit.gpgsign=false commit -q -m "other root"
    other=$(git -C "$side" rev-parse HEAD)
    git -C "$side" checkout -q main
    git -C "$side" update-ref refs/remotes/origin/main "$other"
    if growth_check "$side" 2>"$err"; then
        echo "unrelated merge-base should fail" >&2
        return 1
    fi
    if ! grep -F -q "known-failing growth check failed: merge-base failed" "$err"; then
        echo "merge-base message" >&2
        return 1
    fi

    bad=$scratch/bad
    git -C "$scratch" init -q -b main "$bad"
    repo_id "$bad"
    mkdir -p "$bad/tests/flows"
    printf 'not-an-id\n' > "$bad/tests/flows/known-failing.txt"
    git -C "$bad" add tests/flows/known-failing.txt
    git -C "$bad" -c commit.gpgsign=false commit -q -m "bad list"
    git -C "$bad" update-ref refs/remotes/origin/main HEAD
    if growth_check "$bad" 2>"$err"; then
        echo "malformed list should fail" >&2
        return 1
    fi
    if ! grep -F -q "known-failing list is malformed" "$err"; then
        echo "malformed message" >&2
        return 1
    fi

    d=$scratch/grow
    git -C "$scratch" init -q -b main "$d"
    repo_id "$d"
    mkdir -p "$d/tests/flows"
    printf '# empty\n' > "$d/tests/flows/known-failing.txt"
    git -C "$d" add tests/flows/known-failing.txt
    git -C "$d" -c commit.gpgsign=false commit -q -m "base"
    git -C "$d" update-ref refs/remotes/origin/main HEAD

    printf 'F01  product gap one\n' > "$d/tests/flows/known-failing.txt"
    git -C "$d" add tests/flows/known-failing.txt
    git -C "$d" -c commit.gpgsign=false commit -q -m "add a flow"
    if growth_check "$d" 2>"$err"; then
        echo "grow without marker should fail" >&2
        return 1
    fi
    if ! grep -F -q "CODEOWNERS review" "$err"; then
        echo "grow message" >&2
        return 1
    fi

    git -C "$d" -c commit.gpgsign=false commit -q --allow-empty -m "known-failing: approved by Nick"
    if growth_check "$d" 2>"$err"; then
        echo "grow with old phrase should fail" >&2
        return 1
    fi

    git -C "$d" update-ref refs/remotes/origin/main HEAD
    if ! growth_check "$d" 2>"$err"; then
        echo "equal should pass" >&2
        cat "$err" >&2
        return 1
    fi

    printf '# none\n' > "$d/tests/flows/known-failing.txt"
    git -C "$d" add tests/flows/known-failing.txt
    git -C "$d" -c commit.gpgsign=false commit -q -m "shrink the list"
    if ! growth_check "$d" 2>"$err"; then
        echo "shrink should pass" >&2
        cat "$err" >&2
        return 1
    fi

    rm -rf "$scratch"
    trap - EXIT INT TERM
    echo "known-failing growth self-test ok"
}

root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
if [ "${1:-}" = "--self-test" ]; then
    self_test
    exit $?
fi
growth_check "$root"
