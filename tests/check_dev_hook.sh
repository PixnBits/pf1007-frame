#!/bin/sh
# Shipped-build absence proof for the dev input hook.
# A missing out/frame/pf1007-ui is success (make test does not build the frame).
# A present binary that nm cannot read is a failure.
set -eu
cd "$(dirname "$0")/.."

if make -s print-frame-srcs | grep -E '(^|/)dev_hook.*\.c$|(^|/)dev_input\.c$' >/dev/null; then
    echo "dev hook source is in FRAME_SRCS"
    exit 1
fi

require_dev=0
if [ "${1:-}" = "--require-dev" ]; then
    require_dev=1
fi

devbin=out/bin/pf1007-flow
if [ -f "$devbin" ]; then
    if ! nm -a "$devbin" | grep -q pf_dev_hook; then
        echo "dev binary $devbin has no pf_dev_hook symbol"
        exit 1
    fi
    if ! strings "$devbin" | grep -q pf1007-dev-hook; then
        echo "dev binary $devbin has no pf1007-dev-hook string"
        exit 1
    fi
elif [ "$require_dev" -eq 1 ]; then
    echo "dev binary $devbin is missing"
    exit 1
fi

bin=out/frame/pf1007-ui
if [ ! -f "$bin" ]; then
    exit 0
fi

mkdir -p out
if ! nm -a "$bin" > out/dev-hook-nm.txt 2> out/dev-hook-nm.err; then
    echo "nm cannot read $bin"
    cat out/dev-hook-nm.err
    rm -f out/dev-hook-nm.txt out/dev-hook-nm.err
    exit 1
fi
if grep -q pf_dev_hook out/dev-hook-nm.txt; then
    echo "hook symbol in $bin"
    rm -f out/dev-hook-nm.txt out/dev-hook-nm.err
    exit 1
fi
rm -f out/dev-hook-nm.txt out/dev-hook-nm.err
if strings "$bin" | grep -q pf1007-dev-hook; then
    echo "hook string in $bin"
    exit 1
fi
exit 0
