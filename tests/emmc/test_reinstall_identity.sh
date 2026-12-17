#!/bin/sh
# Reinstall identity. The fresh path is still a byte-for-byte EXT_CSD match.
# A later install on the same eMMC may differ only in volatile bytes.
# shellcheck shell=sh
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

NFAIL=0
bad() {
    NFAIL=$((NFAIL + 1))
    printf 'FAIL %s\n' "$*" >&2
    if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then
        printf '%s\n' '--- log ---' >&2
        # Failure dumps must not repeat cid, serial, or register values.
        sed -E \
            -e 's/0[xX][0-9A-Fa-f]+/[hex]/g' \
            -e 's/[0-9A-Fa-f]{8,}/[hex]/g' \
            -e 's/(expected=|live=)[0-9A-Fa-f]+/\1[hex]/g' \
            "$PF_LOG" >&2 || true
    fi
}

# Refusal lines name the check and byte offsets. They carry no values.
values_absent() {
    if grep -E -q 'expected=|live_cid=|live_serial=|(^|[^A-Za-z])cid=[0-9A-Fa-f]|(^|[^A-Za-z])serial=' "$PF_LOG"; then
        bad "$1 logged a value"
        return 1
    fi
    return 0
}

pass() {
    printf 'PASS %s\n' "$1"
}

write_ext() {
    _we_path=$1
    shift
    python3 - "$_we_path" "$@" << 'PY'
import sys
path = sys.argv[1]
blob = bytearray(512)
blob[192] = 0x06
blob[194] = 0x02
blob[196] = 0x07
blob[226] = 0x10
sec = 0x00100000
pairs = []
for arg in sys.argv[2:]:
    key, val = arg.split("=", 1)
    if key == "sec":
        sec = int(val, 16)
    else:
        pairs.append((int(key), int(val, 16)))
blob[212:216] = sec.to_bytes(4, "little")
for idx, val in pairs:
    blob[idx] = val
with open(path, "w", encoding="ascii") as fh:
    fh.write("".join("%02x" % b for b in blob) + "\n")
PY
}

sec_slice() {
    awk 'NR == 1 { print substr($0, 425, 8); exit }' "$1"
}

plant_live() {
    _pl_src=$1
    _pl_card=$(basename "$(readlink -f "$T/sys/block/mmcblk2/device")")
    case "$_pl_card" in
        ''|*[!A-Za-z0-9:_-]*) bad "card name [$_pl_card]" ;;
    esac
    mkdir -p "$T/debug/mmc1/$_pl_card"
    cp "$_pl_src" "$T/debug/mmc1/$_pl_card/ext_csd"
    unset PF_EXT_CSD
    PF_DEBUGFS_ROOT=$T/debug
    export PF_DEBUGFS_ROOT
}

refresh_manifest() {
    _rm_sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$T/p3/MANIFEST.txt")
    _rm_bytes=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$T/p3/MANIFEST.txt")
    unset PF_GZ_SHA PF_GZ_BYTES PF_GZ_HASHED_MTIME
    pf_manifest_lines "$_rm_sha" "$_rm_bytes" > "$T/p3/MANIFEST.txt"
    sha256sum "$T/p3/MANIFEST.txt" | awk '{ print $1 }' > "$T/p1/firstboot/backup.done"
}

reset_case() {
    : > "$PF_LOG"
    : > "$PF_SCREEN"
    rm -f "$PF_REPORT" "$T/p1/firstboot/install.identity"
    rm -f "$T/p1/firstboot"/install.step*.started \
        "$T/p1/firstboot"/install.step*.done \
        "$T/p1/firstboot/install.done"
    PF_EMMC_LIVE_OK=
    PF_EMMC_LIVE_EXT=
    unset PF_EMMC_LIVE_OK PF_EMMC_LIVE_EXT
}

write_identity() {
    printf 'ext_csd_sha256=%s\ncid=%s\nserial=%s\n' "$1" "$2" "$3" \
        > "$T/p1/firstboot/install.identity"
}

run_id() {
    set +e
    pf_emmc_identity_ok
    _ri_rc=$?
    set -e
}

# Volatile bytes the reinstall check is allowed to ignore.
write_installed() {
    write_ext "$1" \
        33=01 34=01 179=48 185=01 \
        242=04 246=01 267=01 268=01 269=02 270=0a
}

emmc_prepare
emmc_source
write_ext "$T/base-ext"
cp "$T/base-ext" "$T/p3/ext_csd.bin"
refresh_manifest
BAK_HASH=$(sha256sum "$T/p3/ext_csd.bin" | awk '{ print $1 }')
BAK_SEC=$(sec_slice "$T/p3/ext_csd.bin")
LIVE_CID=$(tr -d '\n\r' < "$T/sys/block/mmcblk2/device/cid")
LIVE_SER=$(tr -d '\n\r' < "$T/sys/block/mmcblk2/device/serial" | tr 'ABCDEFX' 'abcdefx')

# 3. Fresh stock path: identical live EXT_CSD, no identity file yet.
reset_case
plant_live "$T/p3/ext_csd.bin"
run_id
if [ "$_ri_rc" -ne 0 ]; then
    bad "fresh identical rc $_ri_rc"
else
    if [ "${PF_EMMC_LIVE_OK:-}" != 1 ] || [ "${PF_EMMC_LIVE_EXT:-}" != "$BAK_HASH" ]; then
        bad "fresh identical did not record the live hash"
    elif grep -q 'identity mismatch' "$PF_LOG"; then
        bad "fresh identical logged a mismatch"
    else
        pass "fresh identical"
    fi
fi

# 1. Installed-state live EXT_CSD differs only in allowlisted bytes.
reset_case
write_installed "$T/live-ok"
plant_live "$T/live-ok"
if cmp -s "$T/live-ok" "$T/p3/ext_csd.bin"; then
    bad "volatile fixture matches the backup byte for byte"
fi
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
cp "$T/p1/firstboot/install.identity" "$T/identity.before"
run_id
if [ "$_ri_rc" -ne 0 ]; then
    bad "volatile reinstall rc $_ri_rc"
elif [ "${PF_EMMC_LIVE_OK:-}" = 1 ]; then
    bad "volatile reinstall set the live-ok flag"
elif ! cmp -s "$T/identity.before" "$T/p1/firstboot/install.identity"; then
    bad "volatile reinstall rewrote install.identity"
elif grep -q 'identity mismatch' "$PF_LOG"; then
    bad "volatile reinstall logged a mismatch"
else
    pass "volatile reinstall"
fi

# Upper case in the tied identity file is the same device.
reset_case
plant_live "$T/live-ok"
_up_cid=$(printf '%s' "$LIVE_CID" | tr 'a-f' 'A-F')
_up_ser=$(printf '%s' "$LIVE_SER" | tr 'a-fx' 'A-FX')
write_identity "$BAK_HASH" "$_up_cid" "$_up_ser"
run_id
if [ "$_ri_rc" -ne 0 ]; then
    bad "identity case rc $_ri_rc"
else
    pass "identity case"
fi

# 2. Different cid, serial, and SEC_COUNT.
reset_case
plant_live "$T/live-ok"
write_identity "$BAK_HASH" "deadbeef" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "wrong cid returned 0"
elif ! grep -q 'identity mismatch check=cid$' "$PF_LOG"; then
    bad "wrong cid log"
elif grep -q 'identity mismatch check=serial' "$PF_LOG"; then
    bad "wrong cid also logged serial"
elif grep -q -F -- 'deadbeef' "$PF_LOG" || grep -q -F -- "$LIVE_CID" "$PF_LOG"; then
    bad "wrong cid logged a value"
elif ! values_absent "wrong cid"; then
    :
else
    pass "wrong cid"
fi

reset_case
plant_live "$T/live-ok"
write_identity "$BAK_HASH" "$LIVE_CID" "0x00000001"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "wrong serial returned 0"
elif ! grep -q 'identity mismatch check=serial$' "$PF_LOG"; then
    bad "wrong serial log"
elif grep -q 'identity mismatch check=cid' "$PF_LOG"; then
    bad "wrong serial also logged cid"
elif grep -q -F -- '0x00000001' "$PF_LOG" || grep -q -F -- "$LIVE_SER" "$PF_LOG"; then
    bad "wrong serial logged a value"
elif ! values_absent "wrong serial"; then
    :
else
    pass "wrong serial"
fi

reset_case
write_ext "$T/live-cap" sec=00200000
plant_live "$T/live-cap"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
_cap_live=$(sec_slice "$T/live-cap")
_cap_offs=$(awk '
    NR == FNR { bak = $0; next }
    {
        live = $0
        out = ""
        for (i = 212; i <= 215; i++) {
            if (substr(bak, i * 2 + 1, 2) != substr(live, i * 2 + 1, 2))
                out = (out == "" ? i : out "," i)
        }
        print out
    }
' "$T/p3/ext_csd.bin" "$T/live-cap")
run_id
if [ -z "$_cap_offs" ]; then
    bad "capacity fixture did not differ"
elif [ "$_ri_rc" -eq 0 ]; then
    bad "wrong SEC_COUNT returned 0"
elif ! grep -q "identity mismatch check=capacity offsets=${_cap_offs}$" "$PF_LOG"; then
    bad "wrong SEC_COUNT log"
elif grep -q -F -- "$BAK_SEC" "$PF_LOG" || grep -q -F -- "$_cap_live" "$PF_LOG"; then
    bad "wrong SEC_COUNT logged a value"
elif ! values_absent "wrong SEC_COUNT"; then
    :
else
    pass "wrong SEC_COUNT"
fi

# Identity tied to this backup cannot excuse a stable byte.
reset_case
write_installed "$T/live-rev"
python3 - "$T/live-rev" << 'PY'
import sys
path = sys.argv[1]
text = open(path, encoding="ascii").read().strip()
# EXT_CSD_REV is byte 192.
chars = list(text)
chars[192 * 2:192 * 2 + 2] = list("07")
open(path, "w", encoding="ascii").write("".join(chars) + "\n")
PY
plant_live "$T/live-rev"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "stable EXT_CSD_REV returned 0"
elif ! grep -q 'identity mismatch check=ext_csd field=EXT_CSD_REV offsets=192$' "$PF_LOG"; then
    bad "stable EXT_CSD_REV log"
elif grep -q -E 'expected=|live=07|live=06' "$PF_LOG"; then
    bad "stable EXT_CSD_REV logged a value"
elif ! values_absent "stable EXT_CSD_REV"; then
    :
else
    pass "stable EXT_CSD_REV"
fi

# Vendor-specific bytes are not on the allowlist.
reset_case
write_installed "$T/live-vendor"
python3 - "$T/live-vendor" << 'PY'
import sys
path = sys.argv[1]
text = open(path, encoding="ascii").read().strip()
chars = list(text)
chars[64 * 2:64 * 2 + 2] = list("0a")
open(path, "w", encoding="ascii").write("".join(chars) + "\n")
PY
plant_live "$T/live-vendor"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "vendor byte returned 0"
elif ! grep -q 'identity mismatch check=ext_csd field=EXT_CSD\[64\] offsets=64$' "$PF_LOG"; then
    bad "vendor byte log"
elif grep -q -E 'expected=|live=0a|live=00' "$PF_LOG"; then
    bad "vendor byte logged a value"
elif ! values_absent "vendor byte"; then
    :
else
    pass "vendor byte"
fi

# Installed identity. The live EXT_CSD differs from this backup only at
# vendor-specific bytes 110 and 111.
reset_case
write_ext "$T/live-v110" 110=0a 111=0b
plant_live "$T/live-v110"
if cmp -s "$T/live-v110" "$T/p3/ext_csd.bin"; then
    bad "vendor 110/111 fixture matches the backup byte for byte"
fi
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
cp "$T/p1/firstboot/install.identity" "$T/identity.before"
run_id
if [ "$_ri_rc" -ne 0 ]; then
    bad "vendor 110/111 rc $_ri_rc"
elif [ "${PF_EMMC_LIVE_OK:-}" = 1 ]; then
    bad "vendor 110/111 set the live-ok flag"
elif ! cmp -s "$T/identity.before" "$T/p1/firstboot/install.identity"; then
    bad "vendor 110/111 rewrote install.identity"
elif grep -q 'identity mismatch' "$PF_LOG"; then
    bad "vendor 110/111 logged a mismatch"
elif grep -q 'EXT_CSD\[110\]' "$PF_LOG" || grep -q 'EXT_CSD\[111\]' "$PF_LOG"; then
    bad "vendor 110/111 named an allowed offset"
else
    pass "vendor bytes 110 and 111"
fi

# Byte 109 stays part of the identity.
reset_case
write_ext "$T/live-109" 109=0a
plant_live "$T/live-109"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "vendor byte 109 returned 0"
elif ! grep -q 'identity mismatch check=ext_csd field=EXT_CSD\[109\] offsets=109$' "$PF_LOG"; then
    bad "vendor byte 109 log"
elif grep -q -E 'expected=|live=0a|live=00' "$PF_LOG"; then
    bad "vendor byte 109 logged a value"
elif ! values_absent "vendor byte 109"; then
    :
else
    pass "vendor byte 109"
fi

# Byte 112 stays part of the identity.
reset_case
write_ext "$T/live-112" 112=0c
plant_live "$T/live-112"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "vendor byte 112 returned 0"
elif ! grep -q 'identity mismatch check=ext_csd field=EXT_CSD\[112\] offsets=112$' "$PF_LOG"; then
    bad "vendor byte 112 log"
elif grep -q -E 'expected=|live=0c|live=00' "$PF_LOG"; then
    bad "vendor byte 112 logged a value"
elif ! values_absent "vendor byte 112"; then
    :
else
    pass "vendor byte 112"
fi

# A wrong backup hash in the identity file does not tie it to this backup.
reset_case
plant_live "$T/live-ok"
write_identity "0000000000000000000000000000000000000000000000000000000000000000" \
    "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "untied identity returned 0"
elif ! grep -q 'identity mismatch check=identity-file reason=untied$' "$PF_LOG"; then
    bad "untied identity log"
elif grep -q -F -- "$BAK_HASH" "$PF_LOG" \
    || grep -q '0000000000000000000000000000000000000000000000000000000000000000' "$PF_LOG"; then
    bad "untied identity logged a value"
elif ! values_absent "untied identity"; then
    :
else
    pass "untied identity"
fi

# A step marker without install.identity is not this device.
reset_case
plant_live "$T/live-ok"
printf '1\n' > "$T/p1/firstboot/install.step3.started"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "stale step3 returned 0"
else
    pass "stale step3"
fi
rm -f "$T/p1/firstboot/install.step3.started"

# 4. Missing, short, and unparseable.
reset_case
plant_live "$T/live-ok"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "missing identity returned 0"
elif ! grep -q 'identity mismatch check=identity-file reason=missing$' "$PF_LOG"; then
    bad "missing identity log"
else
    pass "missing identity"
fi

reset_case
printf '00\n' > "$T/live-short"
plant_live "$T/live-short"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "short ext_csd returned 0"
elif ! grep -q 'identity mismatch check=ext_csd reason=short$' "$PF_LOG"; then
    bad "short ext_csd log"
else
    pass "short ext_csd"
fi

reset_case
python3 - "$T/live-long" << 'PY'
import sys
open(sys.argv[1], "w", encoding="ascii").write("00" * 513 + "\n")
PY
plant_live "$T/live-long"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "long ext_csd returned 0"
elif ! grep -q 'identity mismatch check=ext_csd reason=long$' "$PF_LOG"; then
    bad "long ext_csd log"
else
    pass "long ext_csd"
fi

reset_case
python3 - "$T/live-bad" << 'PY'
import sys
open(sys.argv[1], "w", encoding="ascii").write("zz" * 512 + "\n")
PY
plant_live "$T/live-bad"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "nonhex ext_csd returned 0"
elif ! grep -q 'identity mismatch check=ext_csd reason=unparseable$' "$PF_LOG"; then
    bad "nonhex ext_csd log"
else
    pass "nonhex ext_csd"
fi

reset_case
plant_live "$T/live-ok"
printf 'ext_csd_sha256=%s\nserial=%s\n' "$BAK_HASH" "$LIVE_SER" \
    > "$T/p1/firstboot/install.identity"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "missing cid returned 0"
elif ! grep -q 'identity mismatch check=cid reason=missing$' "$PF_LOG"; then
    bad "missing cid log"
else
    pass "missing cid"
fi

reset_case
plant_live "$T/live-ok"
printf 'ext_csd_sha256=%s\ncid=%s\nserial=zz\n' "$BAK_HASH" "$LIVE_CID" \
    > "$T/p1/firstboot/install.identity"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "bad serial returned 0"
elif ! grep -q 'identity mismatch check=serial reason=unparseable$' "$PF_LOG"; then
    bad "bad serial log"
elif grep -q -F -- 'serial=zz' "$PF_LOG" || grep -q -F -- 'zz' "$PF_LOG"; then
    bad "bad serial logged a value"
else
    pass "bad serial"
fi

reset_case
write_ext "$T/live-zero" sec=0 33=01
cp "$T/live-zero" "$T/p3/ext_csd.bin"
# The backup SEC_COUNT is also zero. One allowlisted byte differs.
python3 - "$T/p3/ext_csd.bin" << 'PY'
import sys
path = sys.argv[1]
text = open(path, encoding="ascii").read().strip()
chars = list(text)
chars[33 * 2:33 * 2 + 2] = list("00")
open(path, "w", encoding="ascii").write("".join(chars) + "\n")
PY
refresh_manifest
_zero_hash=$(sha256sum "$T/p3/ext_csd.bin" | awk '{ print $1 }')
plant_live "$T/live-zero"
write_identity "$_zero_hash" "$LIVE_CID" "$LIVE_SER"
run_id
if [ "$_ri_rc" -eq 0 ]; then
    bad "zero SEC_COUNT returned 0"
elif ! grep -q 'identity mismatch check=capacity reason=zero offsets=212,213,214,215$' "$PF_LOG"; then
    bad "zero SEC_COUNT log"
elif grep -q '00000000' "$PF_LOG"; then
    bad "zero SEC_COUNT logged a value"
else
    pass "zero SEC_COUNT"
fi

# Restore the stock-shaped backup before the full install.
cp "$T/base-ext" "$T/p3/ext_csd.bin"
refresh_manifest
BAK_HASH=$(sha256sum "$T/p3/ext_csd.bin" | awk '{ print $1 }')

# The write path accepts the volatile reinstall and keeps the backup hash.
reset_case
plant_live "$T/live-ok"
write_identity "$BAK_HASH" "$LIVE_CID" "$LIVE_SER"
set +e
emmc_apply
_ap_rc=$?
set -e
if [ "$_ap_rc" -ne 0 ]; then
    bad "volatile apply rc $_ap_rc"
elif ! emmc_assert_layout uboot; then
    bad "volatile apply layout"
else
    _id_hash=$(awk -F= '$1=="ext_csd_sha256" { print $2; exit }' \
        "$T/p1/firstboot/install.identity")
    if [ "$_id_hash" != "$BAK_HASH" ]; then
        bad "volatile apply stored the live hash"
    else
        pass "volatile apply"
    fi
fi

# Desktop mawk treats a used-up "-f -" stdin as EOF. BusyBox awk closes
# that fd and returns "Bad file descriptor" when BEGIN does not exit.
# These two cases run the real compare under the target awk.
if ! command -v busybox >/dev/null 2>&1; then
    bad "busybox awk missing"
else
    _bb_dir=$T/bb-awk-bin
    mkdir -p "$_bb_dir"
    ln -s "$(command -v busybox)" "$_bb_dir/awk"
    if ! "$_bb_dir/awk" 'BEGIN { exit 0 }' >/dev/null 2>&1; then
        bad "busybox awk missing"
    else
        _bb_saved=$PATH
        PATH="$_bb_dir:$PATH"
        export PATH
        _bb_got=$(command -v awk)
        if [ "$_bb_got" != "$_bb_dir/awk" ]; then
            bad "busybox awk was not selected"
        else
            reset_case
            set +e
            pf_emmc_ext_csd_diff "$T/base-ext" "$T/base-ext"
            _bb_rc=$?
            set -e
            if [ "$_bb_rc" -ne 0 ]; then
                bad "busybox awk identical ext_csd rc $_bb_rc"
            elif grep -q 'identity mismatch' "$PF_LOG"; then
                bad "busybox awk identical ext_csd logged a mismatch"
            else
                pass "busybox awk identical ext_csd"
            fi

            reset_case
            write_ext "$T/live-bb-rev" 192=07
            set +e
            pf_emmc_ext_csd_diff "$T/base-ext" "$T/live-bb-rev"
            _bb_rc=$?
            set -e
            if [ "$_bb_rc" -eq 0 ]; then
                bad "busybox awk EXT_CSD_REV returned 0"
            elif ! grep -q 'identity mismatch check=ext_csd field=EXT_CSD_REV offsets=192$' "$PF_LOG"; then
                bad "busybox awk EXT_CSD_REV log"
            elif grep -q 'reason=unparseable' "$PF_LOG"; then
                bad "busybox awk EXT_CSD_REV logged unparseable"
            else
                pass "busybox awk EXT_CSD_REV"
            fi
        fi
        PATH="$_bb_saved"
        export PATH
    fi
fi

if [ "$NFAIL" -ne 0 ]; then
    printf '%s\n' "test_reinstall_identity: $NFAIL failed" >&2
    exit 1
fi
echo "test_reinstall_identity ok"
