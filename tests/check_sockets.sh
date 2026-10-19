#!/bin/sh
# Production sources may not listen or bind. UDP clients connect()
# and let the kernel pick the source port. The mock server in tests/
# is the harness listener and is not scanned.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root"
fail=0
if grep -R -n -E 'listen[[:space:]]*\(' src photo platform ui backend config \
    --include='*.c' --include='*.h'; then
    echo "listen() found in production sources" >&2
    fail=1
fi
if grep -R -n -E 'bind[[:space:]]*\(' src photo platform ui backend config \
    --include='*.c' --include='*.h'; then
    echo "bind() found in production sources" >&2
    fail=1
fi
exit "$fail"
