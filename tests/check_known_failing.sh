#!/bin/sh
# Growth check for tests/flows/known-failing.txt.
# A new Fnn versus git merge-base HEAD origin/main fails unless some commit
# in that range contains the exact text: known-failing: approved by Nick
# Shrinking or staying the same is fine. No environment variable skips this.
# Missing git or origin/main prints WARNING SKIP and exits 0.
set -eu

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
    nowids=""
    baseids=""
    cleanup() {
        rm -f "$basefile" "$nowids" "$baseids"
    }
    if ! git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo "WARNING SKIP: git unavailable; known-failing growth check not run" >&2
        return 0
    fi
    if ! git -C "$root" rev-parse --verify origin/main >/dev/null 2>&1; then
        echo "WARNING SKIP: origin/main unavailable; known-failing growth check not run" >&2
        return 0
    fi
    base=$(git -C "$root" merge-base HEAD origin/main) || {
        echo "WARNING SKIP: merge-base failed; known-failing growth check not run" >&2
        return 0
    }
    basefile=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfbase.XXXXXX")
    nowids=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfnow.XXXXXX")
    baseids=$(mktemp "${TMPDIR:-/tmp}/pf1007-kfids.XXXXXX")
    if git -C "$root" cat-file -e "$base:tests/flows/known-failing.txt" 2>/dev/null; then
        git -C "$root" show "$base:tests/flows/known-failing.txt" > "$basefile"
    else
        : > "$basefile"
    fi
    if ! ids_of "$list" | sort -u > "$nowids"; then
        echo "known-failing list is malformed" >&2
        cleanup
        return 1
    fi
    if ! ids_of "$basefile" | sort -u > "$baseids"; then
        echo "base known-failing list is malformed" >&2
        cleanup
        return 1
    fi
    gained=$(comm -13 "$baseids" "$nowids" || true)
    cleanup
    if [ -n "$gained" ]; then
        if ! git -C "$root" log --format=%B "$base"..HEAD | grep -F -q "known-failing: approved by Nick"; then
            echo "known-failing list grew without 'known-failing: approved by Nick':" >&2
            printf '%s\n' "$gained" >&2
            return 1
        fi
    fi
    return 0
}

self_test() {
    d=$(mktemp -d "${TMPDIR:-/tmp}/pf1007-kf-XXXXXX")
    trap 'rm -rf "$d"' EXIT INT TERM
    git -C "$d" init -q -b main
    git -C "$d" config user.email flow@example.com
    git -C "$d" config user.name flow
    mkdir -p "$d/tests/flows"
    printf '# empty\n' > "$d/tests/flows/known-failing.txt"
    git -C "$d" add tests/flows/known-failing.txt
    git -C "$d" -c commit.gpgsign=false commit -q -m "base"
    git -C "$d" update-ref refs/remotes/origin/main HEAD

    printf 'F01  product gap one\n' > "$d/tests/flows/known-failing.txt"
    git -C "$d" add tests/flows/known-failing.txt
    git -C "$d" -c commit.gpgsign=false commit -q -m "add a flow"
    if growth_check "$d"; then
        echo "grow without marker should fail" >&2
        return 1
    fi

    git -C "$d" -c commit.gpgsign=false commit -q --allow-empty -m "known-failing: approved by Nick"
    if ! growth_check "$d"; then
        echo "grow with marker should pass" >&2
        return 1
    fi

    git -C "$d" update-ref refs/remotes/origin/main HEAD
    printf '# none\n' > "$d/tests/flows/known-failing.txt"
    git -C "$d" add tests/flows/known-failing.txt
    git -C "$d" -c commit.gpgsign=false commit -q -m "shrink the list"
    if ! growth_check "$d"; then
        echo "shrink should pass" >&2
        return 1
    fi
    rm -rf "$d"
    trap - EXIT INT TERM
    echo "known-failing growth self-test ok"
}

root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
if [ "${1:-}" = "--self-test" ]; then
    self_test
    exit $?
fi
growth_check "$root"
