#!/bin/sh
# Apply the AIC8800 series to a temp extract and check the MAC fallback.
# No Docker and no network. Skip only when the submodule is not checked out.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
pin=55d82dd8c78861cf034a22cc29ebdd21d93b7349

if ! git -C "$ROOT/third_party/aic8800" cat-file -e "$pin^{commit}" >/dev/null 2>&1; then
    echo "skip: aic8800 submodule is not checked out"
    exit 0
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git -C "$ROOT/third_party/aic8800" archive "$pin" src/SDIO/driver_fw/driver/aic8800 \
    | tar -x -C "$tmp"
src=$tmp/src/SDIO/driver_fw/driver/aic8800

apply_one() {
    pf=$1
    log=$(patch -d "$src" -p1 --dry-run -F0 --forward -i "$pf" 2>&1) || {
        printf '%s\n' "$log" >&2
        echo "patch dry-run failed: $pf" >&2
        exit 1
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        echo "patch needs fuzz or offset: $pf" >&2
        exit 1
    fi
    patch -d "$src" -p1 -F0 --forward -i "$pf" >/dev/null
}

while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
        '' | \#*) continue ;;
    esac
    apply_one "$ROOT/image/patches/aic8800/$line"
done < "$ROOT/image/patches/aic8800/series"

cfile=$src/aic8800_fdrv/rwnx_main.c
if [ ! -f "$cfile" ]; then
    echo "missing $cfile" >&2
    exit 1
fi

awk '
    function harden(    i) {
        i = depth
        while (i > 0) {
            if (stack[i]) return 1
            i--
        }
        return 0
    }
    function fail(msg) {
        print msg > "/dev/stderr"
        bad = 1
    }
    /^#if/ {
        depth++
        if ($0 ~ /^#ifdef[[:space:]]+PF1007_HARDEN([[:space:]]|$)/)
            stack[depth] = 1
        else
            stack[depth] = 0
    }
    /^#else/ || /^#elif/ {
        if (depth > 0) stack[depth] = 0
    }
    /^#endif/ {
        if (depth > 0) {
            delete stack[depth]
            depth--
        }
    }
    /0x88, 0x00, 0x33, 0x77/ {
        bytes++
        if ($0 ~ /dflt_mac\[ETH_ALEN\]/) init_line = NR
        else fail("default bytes outside the dflt_mac initializer")
    }
    /init_conf\.mac_addr/ && /0x88, 0x00, 0x33, 0x77/ {
        fail("default bytes copied to init_conf.mac_addr")
    }
    /pf_pick_mac\(dflt_mac\)/ { saw_pick = NR }
    /if \(!pf_mac_set\)/ {
        if (saw_pick && random_n == 0) guard = NR
    }
    /eth_random_addr\(dflt_mac\)/ {
        random_n++
        random_line = NR
        if (!harden()) fail("eth_random_addr outside PF1007_HARDEN")
        if (!(guard && saw_pick && guard > saw_pick && NR > guard))
            fail("eth_random_addr is not guarded by !pf_mac_set after pf_pick_mac")
    }
    /memcpy\(init_conf\.mac_addr, dflt_mac/ {
        copies++
        if (random_line == 0 || NR < random_line) before++
    }
    /memcpy\(init_conf\.mac_addr, mac_addr_efuse/ { efuse = 1 }
    /if \(pf_mac_set\)/ { pinned = 1 }
    END {
        if (bytes != 1 || init_line == 0)
            fail("upstream default initializer missing")
        if (init_line > random_line)
            fail("initializer is after eth_random_addr")
        if (random_n != 1)
            fail("expected one eth_random_addr(dflt_mac)")
        if (copies < 1)
            fail("missing dflt_mac copy into init_conf.mac_addr")
        if (before > 0)
            fail("dflt_mac copied to init_conf.mac_addr before eth_random_addr")
        if (!efuse)
            fail("efuse address is no longer copied")
        if (!pinned)
            fail("pf_mac win path is missing")
        exit bad ? 1 : 0
    }
' "$cfile"

echo "aic8800 patches ok"
