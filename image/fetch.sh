#!/bin/sh
# Download image/sources.lock into PF_SRC_CACHE (default: out/src-cache).
# This is the only image-build step that uses the network.
# A cached file whose sha256 does not match is deleted, and the fetch stops.
# PF_SOURCES_LOCK overrides the lock path for tests.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

mkdir -p "$PF_SRC_CACHE"
lock=${PF_SOURCES_LOCK:-$ROOT/image/sources.lock}
while read -r name url sum rest; do
    case "$name" in
        '' | \#*) continue ;;
    esac
    if [ -n "${rest:-}" ] || [ -z "$url" ] || [ -z "$sum" ]; then
        echo "bad sources.lock line: $name" >&2
        exit 1
    fi
    # mutation-anchor: fetch-https
    case "$url" in
        https://*) ;;
        *)
            echo "refuse non-https url: $name" >&2
            exit 1
            ;;
    esac
    # mutation-anchor: fetch-https-end
    dest=$PF_SRC_CACHE/$name
    if [ -e "$dest" ]; then
        got=$(sha256sum "$dest" | awk '{print $1}')
        # mutation-anchor: fetch-cached-sha
        if [ "$got" != "$sum" ]; then
            echo "sha256 mismatch for $name" >&2
            echo "got  $got" >&2
            echo "want $sum" >&2
            rm -f "$dest"
            exit 1
        fi
        # mutation-anchor: fetch-cached-sha-end
        echo "cached $name"
        continue
    fi
    tmp=$dest.partial
    rm -f "$tmp"
    echo "fetch $name"
    if ! curl -fsSL --proto =https --proto-redir =https --retry 3 --retry-delay 2 -o "$tmp" "$url"; then
        rm -f "$tmp"
        echo "download failed: $name" >&2
        exit 1
    fi
    got=$(sha256sum "$tmp" | awk '{print $1}')
    # mutation-anchor: fetch-download-sha
    if [ "$got" != "$sum" ]; then
        echo "sha256 mismatch for $name" >&2
        echo "got  $got" >&2
        echo "want $sum" >&2
        rm -f "$tmp" "$dest"
        exit 1
    fi
    # mutation-anchor: fetch-download-sha-end
    mv -f "$tmp" "$dest"
    echo "ok $name"
done < "$lock"
