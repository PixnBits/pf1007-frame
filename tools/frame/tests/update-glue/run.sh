#!/bin/sh
# Extract pf_update_boot and run it against a fake sysfs. The eMMC is the
# MMC device under 1c11000.mmc. mmcblk0 is the SD card. mmcblk2 is a decoy.
set -eu
PF_TMP_HELPER=$(CDPATH= cd -- "$(dirname "$0")/../../../.." && pwd)/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
H=$(CDPATH= cd -- "$(dirname "$0")" && pwd)
PROP=$H/../../pf-standalone.proposed.sh
T=$(mktemp -d "${TMPDIR:-/tmp}/update-glue.XXXXXX")
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
RAW=$T/raw.sh
FAKE=$T/fake.sh

awk '
    $0 == "# PF_UPDATE_GLUE_BEGIN" { on = 1; next }
    $0 == "# PF_UPDATE_GLUE_END" { on = 0 }
    on { print }
' "$PROP" > "$RAW"
if ! grep -q pf_update_boot "$RAW"; then
    echo "glue block was not extracted" >&2
    exit 1
fi
if grep -E 'mmcblk0|mmcblk2' "$RAW"; then
    echo "glue names mmcblk0 or mmcblk2" >&2
    exit 1
fi
if ! grep -q 'sync; reboot -f' "$RAW"; then
    echo "apply success does not sync before reboot -f" >&2
    exit 1
fi
busybox ash -n "$RAW"

DATA=$T/data
SYS=$T/sys/block
CTRL=$T/sys/ctrl
PROC=$T/proc/cmdline
RUN=$T/run/pf-p1
DEV=$T/dev
BIN=$T/bin
LOG=$T/log
mkdir -p "$DATA" "$SYS" "$CTRL/1c0f000.mmc" "$CTRL/1c11000.mmc" "$CTRL/other.mmc" \
    "$T/proc" "$T/run" "$DEV" "$BIN"
printf '%s\n' SD > "$CTRL/1c0f000.mmc/type"
printf '%s\n' MMC > "$CTRL/1c11000.mmc/type"
printf '%s\n' MMC > "$CTRL/other.mmc/type"
mkdir -p "$SYS/mmcblk0" "$SYS/mmcblk1" "$SYS/mmcblk2"
ln -s "$CTRL/1c0f000.mmc" "$SYS/mmcblk0/device"
ln -s "$CTRL/1c11000.mmc" "$SYS/mmcblk1/device"
ln -s "$CTRL/other.mmc" "$SYS/mmcblk2/device"

sed \
    -e "s|/proc/cmdline|$PROC|g" \
    -e "s|/sys/block/|$SYS/|g" \
    -e "s|/data/update|$DATA/update|g" \
    -e "s|/run/pf-p1|$RUN|g" \
    -e "s|/usr/sbin/pf1007-apply|$BIN/pf1007-apply|g" \
    -e "s|/usr/lib/pf1007/pf-update-commit.sh|$BIN/pf-update-commit.sh|g" \
    -e "s|/dev/|$DEV/|g" \
    "$RAW" > "$FAKE"

cat > "$BIN/pf1007-apply" << EOF
#!/bin/sh
echo apply >> "$LOG"
exit \${PF_APPLY_RC:-0}
EOF
cat > "$BIN/pf-update-commit.sh" << EOF
#!/bin/sh
echo commit >> "$LOG"
EOF
chmod 755 "$BIN/pf1007-apply" "$BIN/pf-update-commit.sh"

# shellcheck disable=SC1090
. "$FAKE"

mount() {
    printf '%s\n' "mount $*" >> "$LOG"
    return 0
}
umount() {
    printf '%s\n' "umount $*" >> "$LOG"
    return 0
}
reboot() {
    printf '%s\n' "reboot $*" >> "$LOG"
    return 0
}
chown() {
    printf '%s\n' "chown $*" >> "$LOG"
    return 0
}
chmod() {
    printf '%s\n' "chmod $*" >> "$LOG"
    command chmod "$@"
}

reset_case() {
    : > "$LOG"
    rm -rf "$DATA/update" "$RUN"
    mkdir -p "$DATA"
    unset PF_APPLY_RC || true
}

U=pf1007

reset_case
printf '%s\n' "pf_standalone pf_stay" > "$PROC"
pf_update_boot
wait
if [ -s "$LOG" ] || [ -d "$DATA/update" ]; then
    echo "no pf_slot still acted" >&2
    cat "$LOG" >&2
    exit 1
fi

reset_case
mkdir -p "$DATA/update/tmp" "$DATA/update/staged"
printf '%s\n' junk > "$DATA/update/tmp/junk"
printf '%s\n' keep > "$DATA/update/staged/keep"
printf '%s\n' "pf_slot=a pf_stay" > "$PROC"
pf_update_boot
wait
if grep -q '^mount ' "$LOG" || grep -q '^apply$' "$LOG" || grep -q '^reboot ' "$LOG"; then
    echo "slot without INSTALL mounted or applied" >&2
    cat "$LOG" >&2
    exit 1
fi
if ! grep -q '^commit$' "$LOG"; then
    echo "slot without INSTALL did not start commit" >&2
    exit 1
fi
if [ -e "$DATA/update/tmp/junk" ] || [ ! -d "$DATA/update/tmp" ]; then
    echo "tmp was not cleared" >&2
    exit 1
fi
if [ "$(cat "$DATA/update/staged/keep")" != keep ]; then
    echo "staged was removed" >&2
    exit 1
fi

reset_case
mkdir -p "$DATA/update/staged"
ln -s keep "$DATA/update/staged/INSTALL"
printf '%s\n' "pf_slot=a" > "$PROC"
pf_update_boot
wait
if grep -q '^mount ' "$LOG" || grep -q '^apply$' "$LOG"; then
    echo "symlink INSTALL was applied" >&2
    exit 1
fi

reset_case
mkdir -p "$DATA/update/staged"
printf '%s\n' 1 > "$DATA/update/staged/INSTALL"
printf '%s\n' "pf_slot=b pf_try=0" > "$PROC"
export PF_APPLY_RC=0
pf_update_boot
wait
mount_line=$(grep '^mount ' "$LOG")
case "$mount_line" in
    *"mmcblk1p1"*) ;;
    *)
        echo "mount did not use the identified eMMC p1: $mount_line" >&2
        exit 1
        ;;
esac
case "$mount_line" in
    *rw,nosuid,nodev,noexec*) ;;
    *)
        echo "mount options missing: $mount_line" >&2
        exit 1
        ;;
esac
if printf '%s\n' "$mount_line" | grep -E 'mmcblk0|mmcblk2'; then
    echo "mount used the SD card or the decoy" >&2
    exit 1
fi
grep -q '^apply$' "$LOG"
grep -q "^umount $RUN" "$LOG"
grep -q '^reboot -f$' "$LOG"
grep -q '^commit$' "$LOG"
if [ ! -f "$DATA/update/staged/INSTALL" ]; then
    echo "glue removed INSTALL itself" >&2
    exit 1
fi

reset_case
mkdir -p "$DATA/update/staged"
printf '%s\n' 1 > "$DATA/update/staged/INSTALL"
printf '%s\n' "pf_slot=a" > "$PROC"
export PF_APPLY_RC=7
pf_update_boot
wait
grep -q '^apply$' "$LOG"
grep -q "^umount " "$LOG"
if grep -q '^reboot ' "$LOG"; then
    echo "failed apply rebooted" >&2
    exit 1
fi
grep -q '^commit$' "$LOG"

echo "update-glue ok"
