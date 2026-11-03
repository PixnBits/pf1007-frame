#!/bin/sh
# Apply the AIC8800 series to a temp extract and check the MAC fallback
# and the RX reassembly length check.
# No Docker and no network. Skip only when the submodule is not checked out.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
pin=55d82dd8c78861cf034a22cc29ebdd21d93b7349
repo=${PF_AIC8800_REPO:-$ROOT/third_party/aic8800}

if ! git -C "$repo" cat-file -e "$pin^{commit}" >/dev/null 2>&1; then
    echo "skip: aic8800 submodule is not checked out"
    exit 0
fi

if ! grep -qx '0014-bound-rx-reassembly-room.patch' "$ROOT/image/patches/aic8800/series"; then
    echo "series is missing 0014-bound-rx-reassembly-room.patch" >&2
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git -C "$repo" archive "$pin" src/SDIO/driver_fw/driver/aic8800 \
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

rx=$src/aic8800_fdrv/rwnx_rx.c
if [ ! -f "$rx" ]; then
    echo "missing $rx" >&2
    exit 1
fi

awk '
    BEGIN { puts = 0; fits_fn = 0; dead = 0; bad = 0 }
    { prev[NR] = $0 }
    $0 ~ /static bool pf_defrag_fits\(u32 room, u32 n\)/ { fits_fn++ }
    $0 ~ /defrag_info->next_fn = PF_DEFRAG_DEAD;/ { dead++ }
    $0 ~ /skb_put\(defrag_info->skb/ {
        puts++
        ok = 0
        start = NR - 12
        if (start < 1) start = 1
        for (i = start; i < NR; i++) {
            if (prev[i] ~ /pf_defrag_fits\(skb_tailroom\(defrag_info->skb\),/)
                ok = 1
        }
        if (!ok) {
            print "skb_put(defrag_info->skb at line " NR " has no pf_defrag_fits tailroom check in the preceding 12 lines" > "/dev/stderr"
            bad = 1
        }
    }
    END {
        if (puts != 3) {
            print "expected 3 skb_put(defrag_info->skb lines, found " puts > "/dev/stderr"
            bad = 1
        }
        if (fits_fn != 1) {
            print "expected one static bool pf_defrag_fits(u32 room, u32 n), found " fits_fn > "/dev/stderr"
            bad = 1
        }
        if (dead < 2) {
            print "expected at least two PF_DEFRAG_DEAD assignments, found " dead > "/dev/stderr"
            bad = 1
        }
        exit bad ? 1 : 0
    }
' "$rx"

awk '
    /\/\* pf1007-defrag-fits-begin \*\// { grab = 1; next }
    /\/\* pf1007-defrag-fits-end \*\// { grab = 0 }
    grab { print }
' "$rx" > "$tmp/pf_defrag_fits_body.c"
if ! grep -q 'pf_defrag_fits' "$tmp/pf_defrag_fits_body.c"; then
    echo "pf_defrag_fits markers missing in rwnx_rx.c" >&2
    exit 1
fi
{
    printf '%s\n' \
        '#include <stdbool.h>' \
        '#include <stdint.h>' \
        '#include <stdio.h>' \
        'typedef uint32_t u32;'
    cat "$tmp/pf_defrag_fits_body.c"
    cat << 'EOF'
int main(void)
{
    int bad = 0;

    if (pf_defrag_fits(2000, 2000) != true)
        bad = 1;
    if (pf_defrag_fits(2000, 2001) != false)
        bad = 1;
    if (pf_defrag_fits(0, 0) != true)
        bad = 1;
    if (pf_defrag_fits(0, 1) != false)
        bad = 1;
    if (pf_defrag_fits(1986, 14) != true)
        bad = 1;
    if (pf_defrag_fits(1986, (u32)-5) != false)
        bad = 1;
    if (pf_defrag_fits(1, 0xffffffff) != false)
        bad = 1;
    if (bad)
        fprintf(stderr, "pf_defrag_fits behaviour check failed\n");
    return bad;
}
EOF
} > "$tmp/pf_defrag_fits.c"

if ! "${CC:-cc}" -std=c99 -Wall -Werror -o "$tmp/pf_defrag_fits" "$tmp/pf_defrag_fits.c"; then
    echo "pf_defrag_fits failed to compile" >&2
    exit 1
fi
if ! "$tmp/pf_defrag_fits"; then
    echo "pf_defrag_fits behaviour check failed" >&2
    exit 1
fi

echo "aic8800 defrag room ok"
echo "aic8800 patches ok"
