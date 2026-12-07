#!/bin/sh
# Not-now, unavailable, and done paint and return on a non-test UI build.
# out/bin/pf1007-installer is compiled with PF_INSTALLER_TEST and is not this proof.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
cd "$ROOT"

if [ ! -x out/bin/pf1007-installer-screens ]; then
    make -s out/bin/pf1007-installer-screens
fi

UI=$ROOT/out/bin/pf1007-installer-screens

fail() {
    echo "test_ui_return: $*" >&2
    exit 1
}

run_one() {
    set +e
    env -u PF_INSTALLER_TEST -u DISPLAY -u WAYLAND_DISPLAY timeout 5 "$UI" "$@"
    rc=$?
    set -e
    if [ "$rc" -eq 124 ]; then
        fail "hung: $*"
    fi
    if [ "$rc" -ne 0 ]; then
        fail "rc $rc: $*"
    fi
}

run_one --run-notnow
run_one --run-unavailable
run_one --run-done
run_one --run-progress verify
run_one --run-progress install
echo "test_ui_return: ok"
