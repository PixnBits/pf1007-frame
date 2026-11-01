#!/bin/sh
# Production sources may not listen. UDP clients connect() and let the
# kernel pick the source port. The one bind is the wpa control client in
# backend/wpa_ctrl.c: an AF_UNIX SOCK_DGRAM pathname so wpa_supplicant
# can reply, then connect(). That socket is not a listener (SO_ACCEPTCONN
# stays 0). Any other bind() fails this check. The mock server in tests/
# is the harness listener and is not scanned.
# platform/dev_hook.c listens on a unix socket, but only a dev build
# (-DPF_DEV_HOOK) compiles it. make frame does not. tests/check_dev_hook.sh
# checks the frame source list and the frame binary.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
cd "$root"
fail=0
if grep -R -n -E --include='*.c' --include='*.h' --exclude='dev_hook.c' \
    'listen[[:space:]]*\(' src photo platform ui backend config; then
    echo "listen() found in production sources" >&2
    fail=1
fi
binds=$(grep -R -n -E --include='*.c' --include='*.h' --exclude='dev_hook.c' \
    'bind[[:space:]]*\(' src photo platform ui backend config || true)
other=$(printf '%s\n' "$binds" | grep -v '^backend/wpa_ctrl.c:' || true)
if [ -n "$other" ]; then
    printf '%s\n' "$other" >&2
    echo "bind() found in production sources" >&2
    fail=1
fi
nbind=$(grep -c -E 'bind[[:space:]]*\(' backend/wpa_ctrl.c || true)
if [ "$nbind" != 1 ]; then
    echo "backend/wpa_ctrl.c bind() count is $nbind, expected 1" >&2
    fail=1
fi
if ! grep -q 'socket(AF_UNIX, SOCK_DGRAM' backend/wpa_ctrl.c; then
    echo "wpa client socket is not AF_UNIX SOCK_DGRAM" >&2
    fail=1
fi
exit "$fail"
