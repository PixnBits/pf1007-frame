#!/bin/sh
# After apply, the fake eMMC matches layout B and the boot0 mode.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

emmc_prepare
export PF_UI_REAL="$ROOT/out/bin/pf1007-installer"
export PF_UI_LOG="$T/ui.log"
: > "$PF_UI_LOG"
cat > "$T/uiwrap" << 'EOF'
#!/bin/sh
printf '%s\n' "$*" >> "${PF_UI_LOG:?}"
exec "$PF_UI_REAL" "$@"
EOF
chmod 0755 "$T/uiwrap"
export PF_UI="$T/uiwrap"
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "uboot apply rc $_rc"
fi
if ! grep -q -- '--progress install' "$PF_UI_LOG"; then
    emmc_fail "apply did not paint Installing"
fi
_pre=$(grep -c 'emmc preflight ok' "$PF_LOG" || true)
if [ "$_pre" -ne 2 ]; then
    emmc_fail "clean preflight count $_pre"
fi
emmc_assert_layout uboot
_head=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')

# Reboot with install.done: recovery text, no second write.
: > "$PF_LOG"
emmc_source
if ! command -v pf_emmc_recovery_boot >/dev/null 2>&1; then
    emmc_fail "recovery boot missing"
fi
pf_emmc_recovery_boot || emmc_fail "recovery boot rc"
_post=$(sha256sum "$T/emmc.img" | awk '{ print $1 }')
if [ "$_head" != "$_post" ]; then
    emmc_fail "recovery boot wrote the user area"
fi
if grep -q 'progress install 3 zero' "$PF_LOG"; then
    emmc_fail "recovery boot started a write"
fi
grep -q 'Remove the card to start from internal storage.' "$PF_LOG" \
    || emmc_fail "recovery sentence"

# skip does not call the sim and leaves boot0 as the 0xA5 fill.
emmc_prepare
export PF_EMMC_BOOT0=skip
printf 'PF_EMMC_TARGET=install\nPF_EMMC_BOOT0=skip\nPF_DEV_CONSOLE=0\n' > "$PF_BUILDINFO"
unset PF_EMMC_BOOT0_SIM
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "skip apply rc $_rc"
fi
emmc_assert_layout skip

echo "test_install_layout ok"
