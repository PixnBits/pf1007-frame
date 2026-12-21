#!/bin/sh
# Shrink check for tests/visual-diff-allow.txt.
# A name that is not in a baseline fails. The pin must equal the name count.
# Baselines are HEAD and the merge-base with origin/main, when that file
# exists there. A missing file at the baseline is the initial list.
# No environment variable skips this. Missing git or origin/main fails.
set -eu
PF_TMP_HELPER=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"

list_rel=tests/visual-diff-allow.txt

parse_list() {
    file=$1
    names=$2
    pinfile=$3
    if [ ! -f "$file" ]; then
        echo "visual allow list missing: $file" >&2
        return 1
    fi
    if ! awk -v pinfile="$pinfile" '
        BEGIN { pin = -1; pins = 0 }
        /^[[:space:]]*(#|$)/ { next }
        /^pin[[:space:]]+[0-9]+[[:space:]]*$/ {
            if (pins++) exit 2
            pin = $2
            next
        }
        /^(night|day)\/(1280x800|800x1280)\/[^[:space:]]+\.png$/ {
            print
            next
        }
        { exit 2 }
        END {
            if (pins != 1) exit 2
            print pin > pinfile
        }
    ' "$file" > "$names"; then
        echo "visual allow list is malformed: $file" >&2
        return 1
    fi
    if [ ! -s "$pinfile" ]; then
        echo "visual allow list is malformed: $file" >&2
        return 1
    fi
    return 0
}

well_formed() {
    names=$1
    pin=$2
    sorted=$(mktemp "${TMPDIR:-/tmp}/pf1007-vdsort.XXXXXX")
    pf_tmp_register "$sorted"
    uniq=$(mktemp "${TMPDIR:-/tmp}/pf1007-vduniq.XXXXXX")
    pf_tmp_register "$uniq"
    LC_ALL=C sort "$names" > "$sorted"
    LC_ALL=C sort -u "$names" > "$uniq"
    count=$(wc -l < "$names" | tr -d ' ')
    if ! cmp -s "$names" "$sorted"; then
        echo "visual allow list is not sorted" >&2
        rm -f "$sorted" "$uniq"
        return 1
    fi
    if ! cmp -s "$sorted" "$uniq"; then
        echo "visual allow list has a duplicate name" >&2
        rm -f "$sorted" "$uniq"
        return 1
    fi
    rm -f "$sorted" "$uniq"
    if [ "$pin" != "$count" ]; then
        echo "visual allow pin $pin does not match count $count" >&2
        return 1
    fi
    return 0
}

subset_of() {
    now=$1
    base=$2
    now_pin=$3
    base_pin=$4
    label=$5
    gained=$(LC_ALL=C comm -13 "$base" "$now" || true)
    if [ -n "$gained" ]; then
        echo "visual allow list grew versus $label:" >&2
        printf '%s\n' "$gained" >&2
        return 1
    fi
    if [ "$now_pin" -gt "$base_pin" ]; then
        echo "visual allow pin grew versus $label ($base_pin -> $now_pin)" >&2
        return 1
    fi
    return 0
}

compare_blob() {
    root=$1
    rev=$2
    label=$3
    now_names=$4
    now_pin=$5
    if ! git -C "$root" cat-file -e "$rev:$list_rel" 2>/dev/null; then
        return 0
    fi
    base_names=$(mktemp "${TMPDIR:-/tmp}/pf1007-vdbase.XXXXXX")
    pf_tmp_register "$base_names"
    base_pinfile=$(mktemp "${TMPDIR:-/tmp}/pf1007-vdpin.XXXXXX")
    pf_tmp_register "$base_pinfile"
    blob=$(mktemp "${TMPDIR:-/tmp}/pf1007-vdblob.XXXXXX")
    pf_tmp_register "$blob"
    git -C "$root" show "$rev:$list_rel" > "$blob"
    if ! parse_list "$blob" "$base_names" "$base_pinfile"; then
        echo "visual allow baseline $label is malformed" >&2
        rm -f "$base_names" "$base_pinfile" "$blob"
        return 1
    fi
    base_pin=$(cat "$base_pinfile")
    if ! well_formed "$base_names" "$base_pin"; then
        rm -f "$base_names" "$base_pinfile" "$blob"
        return 1
    fi
    if ! subset_of "$now_names" "$base_names" "$now_pin" "$base_pin" "$label"; then
        rm -f "$base_names" "$base_pinfile" "$blob"
        return 1
    fi
    rm -f "$base_names" "$base_pinfile" "$blob"
    return 0
}

growth_check() {
    root=$1
    list=$root/$list_rel
    now_names=$(mktemp "${TMPDIR:-/tmp}/pf1007-vdnow.XXXXXX")
    pf_tmp_register "$now_names"
    now_pinfile=$(mktemp "${TMPDIR:-/tmp}/pf1007-vdpinnow.XXXXXX")
    pf_tmp_register "$now_pinfile"
    cleanup() {
        rm -f "$now_names" "$now_pinfile"
    }
    if ! command -v git >/dev/null 2>&1; then
        echo "visual allow growth check failed: git unavailable" >&2
        cleanup
        return 1
    fi
    if ! git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
        echo "visual allow growth check failed: git unavailable" >&2
        cleanup
        return 1
    fi
    if ! git -C "$root" rev-parse --verify origin/main >/dev/null 2>&1; then
        echo "visual allow growth check failed: origin/main unavailable" >&2
        cleanup
        return 1
    fi
    if ! parse_list "$list" "$now_names" "$now_pinfile"; then
        cleanup
        return 1
    fi
    now_pin=$(cat "$now_pinfile")
    if ! well_formed "$now_names" "$now_pin"; then
        cleanup
        return 1
    fi
    if git -C "$root" rev-parse --verify HEAD >/dev/null 2>&1; then
        if ! compare_blob "$root" HEAD "$list_rel at HEAD" "$now_names" "$now_pin"; then
            cleanup
            return 1
        fi
    fi
    base=$(git -C "$root" merge-base HEAD origin/main) || {
        echo "visual allow growth check failed: merge-base failed" >&2
        cleanup
        return 1
    }
    if ! compare_blob "$root" "$base" "merge-base origin/main" "$now_names" "$now_pin"; then
        cleanup
        return 1
    fi
    cleanup
    return 0
}

repo_id() {
    git -C "$1" config user.email flow@example.com
    git -C "$1" config user.name flow
}

write_allow() {
    dest=$1
    pin=$2
    shift 2
    {
        echo "# Known visual misses. This list may only shrink."
        echo "pin $pin"
        for name in "$@"; do
            printf '%s\n' "$name"
        done
    } > "$dest"
}

self_test() {
    scratch=$(mktemp -d "${TMPDIR:-/tmp}/pf1007-vdallow-XXXXXX")
    pf_tmp_register "$scratch"
    trap 'rm -rf "$scratch"' EXIT INT TERM
    err=$scratch/err
    repo=$scratch/repo
    a=night/1280x800/01-welcome.png
    b=day/1280x800/01-welcome.png
    c=night/800x1280/02-wifi-list.png

    git init -q -b main "$repo"
    repo_id "$repo"
    mkdir -p "$repo/tests"
    printf '# empty\n' > "$repo/tests/keep.txt"
    git -C "$repo" add tests/keep.txt
    git -C "$repo" -c commit.gpgsign=false commit -q -m "baseline"
    git -C "$repo" update-ref refs/remotes/origin/main HEAD

    write_allow "$repo/$list_rel" 2 "$b" "$a"
    if ! growth_check "$repo" 2>"$err"; then
        echo "initial list should pass" >&2
        cat "$err" >&2
        return 1
    fi

    git -C "$repo" add "$list_rel"
    git -C "$repo" -c commit.gpgsign=false commit -q -m "allow baseline"
    write_allow "$repo/$list_rel" 3 "$b" "$a" "$c"
    if growth_check "$repo" 2>"$err"; then
        echo "grown list should fail" >&2
        return 1
    fi
    if ! grep -F -q "visual allow list grew versus" "$err"; then
        echo "grown list message" >&2
        cat "$err" >&2
        return 1
    fi

    write_allow "$repo/$list_rel" 1 "$b"
    if ! growth_check "$repo" 2>"$err"; then
        echo "shrunk list should pass" >&2
        cat "$err" >&2
        return 1
    fi

    write_allow "$repo/$list_rel" 2 "$a" "$b"
    if growth_check "$repo" 2>"$err"; then
        echo "unsorted list should fail" >&2
        return 1
    fi

    write_allow "$repo/$list_rel" 3 "$b"
    if growth_check "$repo" 2>"$err"; then
        echo "pin mismatch should fail" >&2
        return 1
    fi

    printf 'night/1280x800/not a sheet\n' > "$repo/$list_rel"
    if growth_check "$repo" 2>"$err"; then
        echo "malformed list should fail" >&2
        return 1
    fi

    rm -rf "$scratch"
    trap - EXIT INT TERM
    echo "visual allow growth self-test ok"
}

root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
if [ "${1:-}" = "--self-test" ]; then
    self_test
    exit $?
fi
growth_check "$root"
