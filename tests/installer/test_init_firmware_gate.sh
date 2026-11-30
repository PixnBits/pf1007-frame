#!/bin/sh
# Installed-system init runs the firmware helper before pf-standalone.sh
# and does not start pf-standalone.sh when that helper fails or is missing.
# Code lines only. Do not execute /init, mount, or reboot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
INIT=$ROOT/image/initramfs/init
LIST=$ROOT/image/initramfs/list.txt.in

fail() {
    printf '%s\n' "test_init_firmware_gate: $*" >&2
    exit 1
}

[ -f "$INIT" ] || fail "missing $INIT"
grep -qx 'file /usr/lib/pf1007/pf-firmware-load.sh image/initramfs/pf-firmware-load.sh 755 0 0' "$LIST" \
    || fail "list.txt.in does not pack pf-firmware-load.sh"

awk '
    {
        line = $0
        sub(/^[ \t]+/, "", line)
        if (line == "" || line ~ /^#/) {
            next
        }
        ncode++
        lines[ncode] = line
        nums[ncode] = NR
        if (branch == 0 && index($0, "elif") > 0 && index($0, "pf_standalone") > 0) {
            branch = ncode
        }
        if (helper == 0 && index($0, "pf-firmware-load.sh") > 0) {
            helper = ncode
        }
        if (index($0, "pf-standalone.sh") > 0) {
            launches++
            if (launch == 0) {
                launch = ncode
            }
        }
        if (index($0, "unset") > 0 && index($0, "PF_FIRMWARE_LOAD_TEST") > 0 \
            && index($0, "PF_FIRMWARE_SRC") > 0 \
            && index($0, "PF_SYSFS") > 0 && index($0, "PF_CMDLINE") > 0 \
            && index($0, "PF_BOOT_MEDIUM_WAIT") > 0 \
            && index($0, "PF_TOUCH_WAIT") > 0 \
            && index($0, "TMPDIR") > 0) {
            unset_fw = ncode
        }
    }
    END {
        if (branch == 0) {
            print "no pf_standalone branch"
            exit 1
        }
        if (helper == 0 || launch == 0) {
            print "helper or standalone launch missing"
            exit 1
        }
        if (helper < branch || launch < helper) {
            print "firmware helper is not before pf-standalone.sh on the standalone branch"
            exit 1
        }
        if (launches != 1) {
            print "pf-standalone.sh is launched more than once"
            exit 1
        }
        if (launch != helper + 1) {
            print "pf-standalone.sh is not the body of the firmware-load if"
            exit 1
        }
        if (index(lines[helper], "-x") == 0 || index(lines[helper], "&&") == 0 \
            || index(lines[helper], "then") == 0) {
            print "missing helper is not fail-closed"
            exit 1
        }
        if (index(lines[launch], "&") == 0) {
            print "pf-standalone.sh is not started in the background"
            exit 1
        }
        if (launch + 1 > ncode || lines[launch + 1] != "fi") {
            print "standalone launch is not closed before other work"
            exit 1
        }
        if (unset_fw == 0 || unset_fw > branch) {
            print "firmware test seams are not unset before standalone"
            exit 1
        }
    }
' "$INIT" || fail "init gate"

# Run the real unset lines and the standalone gate from a temp copy.
# The copy only rewrites helper/standalone paths and the cmdline file.
# It does not execute PID1, mount, reboot, or open /dev.
T=$(mktemp -d)
pf_tmp_register "$T"
trap 'rm -rf "$T"' EXIT
BIN=$T/bin
LIB=$T/lib
mkdir -p "$BIN" "$LIB"
PF_MOUNT_LOG=$T/mount.log
PF_UMOUNT_LOG=$T/umount.log
PF_REBOOT_LOG=$T/reboot.log
PF_HELPER_ENV=$T/helper.env
PF_STANDALONE_LOG=$T/standalone.log
export PF_MOUNT_LOG PF_UMOUNT_LOG PF_REBOOT_LOG PF_HELPER_ENV PF_STANDALONE_LOG
: > "$PF_MOUNT_LOG"
: > "$PF_UMOUNT_LOG"
: > "$PF_REBOOT_LOG"

cat > "$BIN/mount" << 'EOF'
#!/bin/sh
printf '%s\n' "$0 $*" >> "$PF_MOUNT_LOG"
exit 0
EOF
cat > "$BIN/umount" << 'EOF'
#!/bin/sh
printf '%s\n' "$0 $*" >> "$PF_UMOUNT_LOG"
exit 0
EOF
cat > "$BIN/reboot" << 'EOF'
#!/bin/sh
printf '%s\n' "$0 $*" >> "$PF_REBOOT_LOG"
exit 0
EOF
cat > "$BIN/sleep" << 'EOF'
#!/bin/sh
exit 0
EOF
chmod 755 "$BIN/mount" "$BIN/umount" "$BIN/reboot" "$BIN/sleep"

cat > "$LIB/pf-firmware-load.sh" << 'EOF'
#!/bin/sh
env | sort > "$PF_HELPER_ENV"
exit "${PF_HELPER_RC:-0}"
EOF
cat > "$LIB/pf-standalone.sh" << 'EOF'
#!/bin/sh
printf '%s\n' started > "$PF_STANDALONE_LOG"
EOF
chmod 755 "$LIB/pf-firmware-load.sh" "$LIB/pf-standalone.sh"

printf '%s\n' 'pf_standalone pf_stay' > "$T/cmdline"

sed \
    -e "s#/usr/lib/pf1007/pf-firmware-load.sh#$LIB/pf-firmware-load.sh#g" \
    -e "s#/usr/lib/pf1007/pf-standalone.sh#$LIB/pf-standalone.sh#g" \
    "$INIT" > "$T/init.paths"

awk -v cmdline="$T/cmdline" -v clib="$ROOT/image/installer/lib/cmdline.sh" '
    function strip(s,   t) {
        t = s
        sub(/^[ \t]+/, "", t)
        return t
    }
    BEGIN { nu = 0; started = 0; seen_end = 0 }
    {
        line = $0
        gsub("/proc/cmdline", cmdline, line)
        raw = strip(line)
        if (!started) {
            if (raw ~ /^unset /) {
                nu++
                unsets[nu] = line
            }
            if (index(raw, "if pf_cmdline_has_firstboot ") == 1) {
                started = 1
                print "#!/bin/sh"
                for (i = 1; i <= nu; i++) print unsets[i]
                print ". \"" clib "\""
                print line
                next
            }
            next
        }
        print line
        if (index(line, "firmware-load-gate-end") > 0) seen_end = 1
        if (seen_end && raw == "fi") {
            print "exit 0"
            exit 0
        }
    }
    END {
        if (!started || !seen_end) {
            print "runner did not find the firmware gate" > "/dev/stderr"
            exit 1
        }
    }
' "$T/init.paths" > "$T/run-init" || fail "could not build the init runner"

if grep -E -q '/dev/fb0|devtmpfs|reboot -f|devmem' "$T/run-init"; then
    fail "init runner still contains a device or reboot line"
fi

seams="PF_SYSFS PF_CMDLINE PF_BOOT_MEDIUM_WAIT PF_TOUCH_WAIT TMPDIR
PF_FIRMWARE_LOAD_TEST PF_FIRMWARE_SRC PF_FIRMWARE_DEST_LIB
PF_FIRMWARE_MOUNTPOINT PF_FIRMWARE_MANIFEST PF_CHECK_FIRMWARE
PF_TOUCH_NODE PF_TOUCH_FAIL PF_SILEAD_KO PF_UI"

run_gate() {
    rm -f "$PF_HELPER_ENV" "$PF_STANDALONE_LOG"
    : > "$PF_MOUNT_LOG"
    : > "$PF_UMOUNT_LOG"
    : > "$PF_REBOOT_LOG"
    # shellcheck disable=SC2086
    env \
        PATH="$BIN:$PATH" \
        PF_HELPER_ENV="$PF_HELPER_ENV" \
        PF_STANDALONE_LOG="$PF_STANDALONE_LOG" \
        PF_HELPER_RC="${1:-0}" \
        PF_SYSFS=leaked \
        PF_CMDLINE=leaked \
        PF_BOOT_MEDIUM_WAIT=leaked \
        PF_TOUCH_WAIT=leaked \
        TMPDIR=leaked \
        PF_FIRMWARE_LOAD_TEST=1 \
        PF_FIRMWARE_SRC=leaked \
        PF_FIRMWARE_DEST_LIB=leaked \
        PF_FIRMWARE_MOUNTPOINT=leaked \
        PF_FIRMWARE_MANIFEST=leaked \
        PF_CHECK_FIRMWARE=leaked \
        PF_TOUCH_NODE=leaked \
        PF_TOUCH_FAIL=1 \
        PF_SILEAD_KO=leaked \
        PF_UI=leaked \
        sh "$T/run-init" >"$T/run.out" 2>"$T/run.err" || true
    if [ -s "$PF_MOUNT_LOG" ] || [ -s "$PF_UMOUNT_LOG" ] || [ -s "$PF_REBOOT_LOG" ]; then
        fail "gate invoked mount, umount, or reboot"
    fi
}

assert_unsets() {
    _v=
    if [ ! -s "$PF_HELPER_ENV" ]; then
        fail "helper did not dump its environment"
    fi
    for _v in $seams; do
        if grep -q "^${_v}=" "$PF_HELPER_ENV"; then
            fail "$_v leaked into the helper"
        fi
    done
}

wait_standalone() {
    _want=$1
    _i=0
    while [ "$_i" -lt 30 ]; do
        if [ -s "$PF_STANDALONE_LOG" ]; then
            if [ "$_want" = no ]; then
                fail "standalone started"
            fi
            return 0
        fi
        sleep 0.05
        _i=$((_i + 1))
    done
    if [ "$_want" = yes ]; then
        fail "standalone did not start"
    fi
}

run_gate 1
assert_unsets
wait_standalone no

chmod 644 "$LIB/pf-firmware-load.sh"
run_gate 0
if [ -s "$PF_HELPER_ENV" ]; then
    fail "non-executable helper ran"
fi
wait_standalone no

rm -f "$LIB/pf-firmware-load.sh"
run_gate 0
if [ -s "$PF_HELPER_ENV" ]; then
    fail "missing helper ran"
fi
wait_standalone no

printf '%s\n' '#!/bin/sh' \
    'env | sort > "$PF_HELPER_ENV"' \
    'exit "${PF_HELPER_RC:-0}"' > "$LIB/pf-firmware-load.sh"
chmod 755 "$LIB/pf-firmware-load.sh"
run_gate 0
assert_unsets
wait_standalone yes

echo "test_init_firmware_gate ok"
