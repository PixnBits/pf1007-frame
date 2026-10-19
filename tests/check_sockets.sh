#!/bin/sh
# Production sources may not listen. The only bind is the DNS client's
# ephemeral UDP source port, and that socket is connected immediately.
# The mock server in tests/ is the harness listener and is not scanned.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root"
fail=0
if grep -R -n -E 'listen[[:space:]]*\(' src photo platform ui backend config \
    --include='*.c' --include='*.h'; then
    echo "listen() found in production sources" >&2
    fail=1
fi
binds=$(grep -R -n -E 'bind[[:space:]]*\(' src photo platform ui backend config \
    --include='*.c' --include='*.h' || true)
extra=$(printf '%s\n' "$binds" | grep -v 'src/net/udp_ephemeral.c' | grep -v '^$' || true)
if [ -n "$extra" ]; then
    printf '%s\n' "$extra" >&2
    echo "bind() outside src/net/udp_ephemeral.c" >&2
    fail=1
fi
exit "$fail"
