#!/bin/sh
# out/frame/pf1007-ui has no dev hook. out/frame-dev/pf1007-ui has the socket.
# Missing binaries are built here. Do not call `make frame-hook-check` from
# this script: that target already builds both, then runs this file.
# A binary nm cannot read is a failure.
set -eu
cd "$(dirname "$0")/.."

# The only mention is the PF_TEST alias. accel_poll and write_orient call
# pf_app_set_portrait. A second mention is a production call.
test_set=$(grep -c pf_app_test_set_portrait ui/app.c || true)
if [ "$test_set" != 1 ] || ! grep -q 'void pf_app_test_set_portrait' ui/app.c; then
    echo "pf_app_test_set_portrait is called from ui/app.c"
    exit 1
fi

if make -s print-frame-srcs | grep -E '(^|/)dev_hook.*\.c$|(^|/)dev_input\.c$' >/dev/null; then
    echo "dev hook source is in FRAME_SRCS"
    exit 1
fi

if grep -q frame-dev tools/frame/install.manifest; then
    echo "frame-dev is in tools/frame/install.manifest"
    exit 1
fi

ship=out/frame/pf1007-ui
dev=out/frame-dev/pf1007-ui
if [ ! -f "$ship" ]; then
    make frame
fi
if [ ! -f "$dev" ]; then
    make frame-dev
fi
if [ ! -f "$ship" ] || [ ! -f "$dev" ]; then
    echo "missing $ship or $dev"
    exit 1
fi

mkdir -p out
lacks() {
    bin=$1
    if ! nm -a "$bin" > out/frame-hook-nm.txt 2> out/frame-hook-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-nm.err
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    if grep -q pf_dev_hook out/frame-hook-nm.txt; then
        echo "hook symbol in $bin"
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    if grep -q pf_dev_ out/frame-hook-nm.txt; then
        echo "pf_dev_ symbol in $bin"
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
    if strings "$bin" | grep -q 'dev-hook.sock'; then
        echo "dev-hook.sock in $bin"
        exit 1
    fi
    if strings "$bin" | grep -q pf1007-dev-hook; then
        echo "pf1007-dev-hook in $bin"
        exit 1
    fi
    if strings "$bin" | grep -q pf_dev_; then
        echo "pf_dev_ string in $bin"
        exit 1
    fi
    if nm -a "$bin" 2>/dev/null | grep -q pf_type_bounds_test; then
        echo "pf_type_bounds_test symbol in $bin"
        exit 1
    fi
    if strings "$bin" | grep -q pf_type_bounds_test; then
        echo "pf_type_bounds_test string in $bin"
        exit 1
    fi
    if strings "$bin" | grep -q PF_DEV_SEED; then
        echo "PF_DEV_SEED in $bin"
        exit 1
    fi

    # pf_source_live_test_point is a host-test dial. Callers are pf1007-test,
    # pf1007-asan, and pf1007-flow, all built with PF_TEST. Sim does not link
    # source_live.c. frame-dev and platform/dev_hook*.c do not call it and do
    # not set relay_host, so the guard is PF_TEST, not PF_DEV_HOOK. make frame
    # defines neither. This block checks the shipped binary only. frame-dev is
    # not required to lack the symbol.
    if ! nm -a "$bin" > out/frame-hook-nm.txt 2> out/frame-hook-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-nm.err
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    if grep -q pf_source_live_test_point out/frame-hook-nm.txt; then
        echo "pf_source_live_test_point symbol in $bin"
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
    if strings "$bin" | grep -q pf_source_live_test_point; then
        echo "pf_source_live_test_point string in $bin"
        exit 1
    fi
    # pf_app_test_* is the headless UI hook. Screens, asan, and flow set
    # PF_TEST. Sim and frame-dev set PF_DEV_HOOK. make frame sets neither.
    # This block checks the shipped binary only. frame-dev still links the
    # symbols because platform/dev_input.c calls them.
    if ! nm -a "$bin" > out/frame-hook-app-nm.txt 2> out/frame-hook-app-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-app-nm.err
        rm -f out/frame-hook-app-nm.txt out/frame-hook-app-nm.err
        exit 1
    fi
    if grep -q pf_app_test_ out/frame-hook-app-nm.txt; then
        echo "pf_app_test_ symbol in $bin"
        rm -f out/frame-hook-app-nm.txt out/frame-hook-app-nm.err
        exit 1
    fi
    # accel_poll and write_orient call this. A missing text symbol means
    # the shipping link used the test alias or dropped the setter.
    if ! awk '$NF == "pf_app_set_portrait" && ($(NF-1) == "T" || $(NF-1) == "t") { found = 1 } END { exit found ? 0 : 1 }' \
            out/frame-hook-app-nm.txt; then
        echo "pf_app_set_portrait missing from $bin"
        rm -f out/frame-hook-app-nm.txt out/frame-hook-app-nm.err
        exit 1
    fi
    rm -f out/frame-hook-app-nm.txt out/frame-hook-app-nm.err
    # The PF_TEST DNS hook used by those host tests must not ship either.
    if nm -a "$bin" 2>/dev/null | grep -q pf_dns_test_ || strings "$bin" | grep -q pf_dns_test_; then
        echo "pf_dns_test_ in $bin"
        exit 1
    fi
    # pf_accel_set_root is the PF_TEST sysfs root. make frame does not
    # define PF_TEST. The shipping binary must not have the symbol or
    # the string.
    if ! nm -a "$bin" > out/frame-hook-accel-nm.txt 2> out/frame-hook-accel-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-accel-nm.err
        rm -f out/frame-hook-accel-nm.txt out/frame-hook-accel-nm.err
        exit 1
    fi
    if grep -F -q pf_accel_set_root out/frame-hook-accel-nm.txt; then
        echo "pf_accel_set_root symbol in $bin"
        rm -f out/frame-hook-accel-nm.txt out/frame-hook-accel-nm.err
        exit 1
    fi
    rm -f out/frame-hook-accel-nm.txt out/frame-hook-accel-nm.err
    if strings "$bin" | grep -F -q pf_accel_set_root; then
        echo "pf_accel_set_root string in $bin"
        exit 1
    fi
    # PF_TEST wpa hooks must not ship in out/frame/pf1007-ui.
    # Names: pf_wpa_test_plant_secrets, pf_wpa_test_secrets_clear,
    # pf_wpa_test_set_wipes, pf_wpa_test_applies, and any pf_wpa_test_ symbol
    # or string. This block does not share the nm file above.
    if ! nm -a "$bin" > out/frame-hook-wpa-nm.txt 2> out/frame-hook-wpa-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-wpa-nm.err
        rm -f out/frame-hook-wpa-nm.txt out/frame-hook-wpa-nm.err
        exit 1
    fi
    for name in pf_wpa_test_plant_secrets pf_wpa_test_secrets_clear \
            pf_wpa_test_set_wipes pf_wpa_test_applies pf_wpa_test_; do
        if grep -F -q "$name" out/frame-hook-wpa-nm.txt; then
            echo "$name symbol in $bin"
            rm -f out/frame-hook-wpa-nm.txt out/frame-hook-wpa-nm.err
            exit 1
        fi
    done
    rm -f out/frame-hook-wpa-nm.txt out/frame-hook-wpa-nm.err
    if ! strings "$bin" > out/frame-hook-wpa-strings.txt; then
        echo "strings failed on $bin"
        rm -f out/frame-hook-wpa-strings.txt
        exit 1
    fi
    for name in pf_wpa_test_plant_secrets pf_wpa_test_secrets_clear \
            pf_wpa_test_set_wipes pf_wpa_test_applies pf_wpa_test_; do
        if grep -F -q "$name" out/frame-hook-wpa-strings.txt; then
            echo "$name string in $bin"
            rm -f out/frame-hook-wpa-strings.txt
            exit 1
        fi
    done
    rm -f out/frame-hook-wpa-strings.txt
}

has() {
    bin=$1
    if ! nm -a "$bin" > out/frame-hook-nm.txt 2> out/frame-hook-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-nm.err
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    if ! grep -q pf_dev_hook out/frame-hook-nm.txt; then
        echo "hook symbol missing in $bin"
        rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
        exit 1
    fi
    rm -f out/frame-hook-nm.txt out/frame-hook-nm.err
    if ! strings "$bin" | grep -q 'dev-hook.sock'; then
        echo "dev-hook.sock missing in $bin"
        exit 1
    fi
}

# The single-instance lock ships in both binaries. Its PF_TEST hooks must not.
single_lock() {
    bin=$1
    if ! nm -a "$bin" > out/frame-hook-single-nm.txt 2> out/frame-hook-single-nm.err; then
        echo "nm cannot read $bin"
        cat out/frame-hook-single-nm.err
        rm -f out/frame-hook-single-nm.txt out/frame-hook-single-nm.err
        exit 1
    fi
    if ! grep -q pf_single_acquire out/frame-hook-single-nm.txt; then
        echo "pf_single_acquire missing in $bin"
        rm -f out/frame-hook-single-nm.txt out/frame-hook-single-nm.err
        exit 1
    fi
    if grep -q pf_single_test_ out/frame-hook-single-nm.txt; then
        echo "pf_single_test_ symbol in $bin"
        rm -f out/frame-hook-single-nm.txt out/frame-hook-single-nm.err
        exit 1
    fi
    if grep -q pf_fbdev_test_ out/frame-hook-single-nm.txt; then
        echo "pf_fbdev_test_ symbol in $bin"
        rm -f out/frame-hook-single-nm.txt out/frame-hook-single-nm.err
        exit 1
    fi
    rm -f out/frame-hook-single-nm.txt out/frame-hook-single-nm.err
    if strings "$bin" | grep -q pf_single_test_; then
        echo "pf_single_test_ string in $bin"
        exit 1
    fi
    if strings "$bin" | grep -q pf_fbdev_test_; then
        echo "pf_fbdev_test_ string in $bin"
        exit 1
    fi
    if ! strings "$bin" | grep -F -q '/run/pf1007/ui.lock'; then
        echo "fixed lock path missing in $bin"
        exit 1
    fi
}

lacks "$ship"
has "$dev"
single_lock "$ship"
single_lock "$dev"

if [ -d out/obj/frame ]; then
    found=$(find out/obj/frame \( -name 'dev_hook*.o' -o -name 'dev_input.o' \) -print)
    if [ -n "$found" ]; then
        echo "hook object under out/obj/frame"
        printf '%s\n' "$found"
        exit 1
    fi
fi

if [ -d out/frame-dev/obj ] && [ ! -f out/frame-dev/obj/platform/dev_hook.o ]; then
    echo "missing out/frame-dev/obj/platform/dev_hook.o"
    exit 1
fi

echo "frame-hook-check ok"
exit 0
