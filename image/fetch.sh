#!/bin/sh
# Download image/sources.lock into PF_SRC_CACHE (default: out/src-cache).
# This is the only image-build step that uses the network.
# A cached file whose sha256 does not match is deleted, and the fetch stops.
# PF_SOURCES_LOCK overrides the lock path for tests.
# PF_AIC8800_DIR overrides the aic8800 checkout for tests.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/common.sh"

mkdir -p "$PF_SRC_CACHE"
lock=${PF_SOURCES_LOCK:-$ROOT/image/sources.lock}
while read -r name url sum rest; do
    case "$name" in
        '' | \#*) continue ;;
        # Commit pin and git-archive hash. Not curl targets. See aic8800_fetch.
        aic8800-git | aic8800-tar) continue ;;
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

# Submodule pin plus the uncompressed git archive. The cache file is
# aic8800.tar (the lock name is aic8800-tar). A warm cache, or
# PF_AIC8800_TARBALL, skips the submodule. The compile step does not call this.
aic8800_fetch() {
    pin=$(awk '$1 == "aic8800-git" { print $3; exit }' "$lock")
    tar_sum=$(awk '$1 == "aic8800-tar" { print $3; exit }' "$lock")
    url=$(awk '$1 == "aic8800-git" { print $2; exit }' "$lock")
    if [ -z "$pin" ] || [ -z "$tar_sum" ] || [ -z "$url" ]; then
        echo "sources.lock missing aic8800-git or aic8800-tar" >&2
        exit 1
    fi
    if [ "${#pin}" -ne 40 ] || [ "${#tar_sum}" -ne 64 ]; then
        echo "bad aic8800 pin or tarball sum" >&2
        exit 1
    fi
    dest=$PF_SRC_CACHE/aic8800.tar
    if [ -f "$dest" ]; then
        got=$(sha256sum "$dest" | awk '{print $1}')
        # mutation-anchor: aic8800-cached-sha
        if [ "$got" != "$tar_sum" ]; then
            echo "sha256 mismatch for aic8800.tar" >&2
            echo "got  $got" >&2
            echo "want $tar_sum" >&2
            rm -f "$dest"
            exit 1
        fi
        # mutation-anchor: aic8800-cached-sha-end
        echo "cached aic8800.tar"
        return 0
    fi
    if [ -n "${PF_AIC8800_TARBALL:-}" ]; then
        if [ ! -f "$PF_AIC8800_TARBALL" ]; then
            echo "PF_AIC8800_TARBALL is not a file" >&2
            exit 1
        fi
        got=$(sha256sum "$PF_AIC8800_TARBALL" | awk '{print $1}')
        if [ "$got" != "$tar_sum" ]; then
            echo "sha256 mismatch for PF_AIC8800_TARBALL" >&2
            echo "got  $got" >&2
            echo "want $tar_sum" >&2
            exit 1
        fi
        cp -f "$PF_AIC8800_TARBALL" "$dest"
        echo "ok aic8800.tar"
        return 0
    fi
    aic_dir=${PF_AIC8800_DIR:-$ROOT/third_party/aic8800}
    if [ ! -e "$aic_dir/.git" ]; then
        git -C "$ROOT" submodule update --init --depth 1 third_party/aic8800
    fi
    got=$(git -C "$aic_dir" rev-parse HEAD)
    if [ "$got" != "$pin" ]; then
        echo "aic8800 submodule is $got" >&2
        echo "want $pin" >&2
        exit 1
    fi
    tmp=$dest.partial
    rm -f "$tmp"
    git -C "$aic_dir" archive --format=tar --prefix=aic8800/ "$pin" > "$tmp"
    got=$(sha256sum "$tmp" | awk '{print $1}')
    # mutation-anchor: aic8800-archive-sha
    if [ "$got" != "$tar_sum" ]; then
        echo "sha256 mismatch for aic8800.tar" >&2
        echo "got  $got" >&2
        echo "want $tar_sum" >&2
        rm -f "$tmp"
        exit 1
    fi
    # mutation-anchor: aic8800-archive-sha-end
    mv -f "$tmp" "$dest"
    echo "ok aic8800.tar"
}

aic8800_fetch
