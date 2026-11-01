#!/bin/sh
# pf1007-* names for the make test leftover scan, one directory level.
# When TMPDIR is set and is not /tmp, that directory is the only root.
# Otherwise the root is /tmp.
set -eu
root=/tmp
if [ -n "${TMPDIR-}" ] && [ "$TMPDIR" != /tmp ]; then
    root=$TMPDIR
fi
if [ ! -d "$root" ]; then
    echo "tmp leak scan: not a directory" >&2
    exit 1
fi
find "$root" -maxdepth 1 -name 'pf1007-*' -printf '%p\n' | LC_ALL=C sort
