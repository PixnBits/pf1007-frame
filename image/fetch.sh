#!/bin/sh
# Download image/sources.lock into PF_SRC_CACHE (default: out/src-cache).
# This is the only image-build step that uses the network.
# A cached file whose sha256 does not match is deleted, and the fetch stops.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

mkdir -p "$PF_SRC_CACHE"
lock=$ROOT/image/sources.lock
while read -r name url sum rest; do
    case "$name" in
        '' | \#*) continue ;;
    esac
    if [ -n "${rest:-}" ] || [ -z "$url" ] || [ -z "$sum" ]; then
        echo "bad sources.lock line: $name" >&2
        exit 1
    fi
    dest=$PF_SRC_CACHE/$name
    if [ -e "$dest" ]; then
        got=$(sha256sum "$dest" | awk '{print $1}')
        if [ "$got" = "$sum" ]; then
            echo "cached $name"
            continue
        fi
        echo "sha256 mismatch for $name" >&2
        echo "got  $got" >&2
        echo "want $sum" >&2
        rm -f "$dest"
        exit 1
    fi
    tmp=$dest.partial
    rm -f "$tmp"
    echo "fetch $name"
    if ! curl -fsSL --retry 3 --retry-delay 2 -o "$tmp" "$url"; then
        rm -f "$tmp"
        echo "download failed: $name" >&2
        exit 1
    fi
    got=$(sha256sum "$tmp" | awk '{print $1}')
    if [ "$got" != "$sum" ]; then
        echo "sha256 mismatch for $name" >&2
        echo "got  $got" >&2
        echo "want $sum" >&2
        rm -f "$tmp" "$dest"
        exit 1
    fi
    mv -f "$tmp" "$dest"
    echo "ok $name"
done < "$lock"
