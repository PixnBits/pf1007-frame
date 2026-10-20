#!/bin/sh
# clock_settime belongs only to the timeset helper.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root"
hits=$(grep -R -n -E 'clock_settime[[:space:]]*\(' src photo platform ui backend config \
    --include='*.c' --include='*.h' || true)
extra=$(printf '%s\n' "$hits" | grep -v 'src/net/timeset_main.c' | grep -v '^$' || true)
if [ -n "$extra" ]; then
    printf '%s\n' "$extra" >&2
    echo "clock_settime outside src/net/timeset_main.c" >&2
    exit 1
fi
if ! printf '%s\n' "$hits" | grep -q 'src/net/timeset_main.c'; then
    echo "timeset helper does not call clock_settime" >&2
    exit 1
fi
exit 0
