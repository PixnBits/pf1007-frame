#!/bin/sh
# Stage must notice a short copy and a marker that does not say what was
# written. Either failure stops before step 3. The user image stays.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/tests/installer/lib.sh"
# shellcheck disable=SC1091
. "$ROOT/tests/emmc/lib.sh"
installer_build
trap installer_cleanup EXIT

_saved_path=$PATH

expect_before_write() {
    _name=$1
    _ok=$2
    set +e
    emmc_apply
    _rc=$?
    set -e
    if [ "$_rc" -eq 0 ]; then
        emmc_fail "$_name apply returned 0"
    fi
    if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
        emmc_fail "$_name wrote the user image"
    fi
    if ! grep -E -q "^error=(${_ok})$" "$PF_REPORT"; then
        emmc_fail "$_name report want ${_ok}"
    fi
    if [ -f "$T/p1/firstboot/install.step3.started" ]; then
        emmc_fail "$_name wrote step3.started"
    fi
    if [ -f "$T/p1/firstboot/install.done" ]; then
        emmc_fail "$_name wrote install.done"
    fi
}

# N=0: the first copy whose destination is under p1/install fails ENOSPC.
# Copies into the work tree use /bin/cp.
write_cp_enospace() {
    mkdir -p "$T/bin"
    cat > "$T/bin/cp" << 'EOF'
#!/bin/sh
dest=
for a in "$@"; do
    case $a in
        -*) ;;
        *) dest=$a ;;
    esac
done
case $dest in
    */install|*/install/*)
        printf '%s\n' "cp: $dest: No space left on device" >&2
        exit 1
        ;;
esac
exec /bin/cp "$@"
EOF
    chmod 755 "$T/bin/cp"
}

# Copy succeeds, then only head16m.img is emptied. boot0 stays intact so
# the pin check is not the failure.
write_cp_truncate_head() {
    mkdir -p "$T/bin"
    cat > "$T/bin/cp" << 'EOF'
#!/bin/sh
dest=
for a in "$@"; do
    case $a in
        -*) ;;
        *) dest=$a ;;
    esac
done
/bin/cp "$@"
rc=$?
if [ "$rc" -ne 0 ]; then
    exit "$rc"
fi
case $dest in
    */install/head16m.img)
        : > "$dest"
        ;;
esac
exit 0
EOF
    chmod 755 "$T/bin/cp"
}

emmc_prepare
write_cp_enospace
PATH="$T/bin:$PATH"
export PATH
expect_before_write "enospc" "E-21.05|E-07.01"
PATH=$_saved_path
export PATH

emmc_prepare
write_cp_truncate_head
PATH="$T/bin:$PATH"
export PATH
expect_before_write "silent truncate" "E-21.05"
PATH=$_saved_path
export PATH

# The override has to stick. emmc_apply sources the installer again.
emmc_prepare
emmc_source
pf_marker_write() {
    _mw_name=$1
    _mw_dir=$(pf_marker_dir)
    mkdir -p "$_mw_dir"
    cat >/dev/null
    printf 'nope\n' > "$_mw_dir/$_mw_name"
    return 0
}
set +e
(
    target_apply
) >"$T/apply.out" 2>"$T/apply.err"
_rc=$?
set -e
unset -f pf_marker_write
if [ "$_rc" -eq 0 ]; then
    emmc_fail "marker apply returned 0"
fi
if [ "$(emmc_sha_now)" != "$EMMC_SHA" ]; then
    emmc_fail "marker wrote the user image"
fi
if ! grep -q '^error=E-07.01$' "$PF_REPORT"; then
    emmc_fail "marker report want E-07.01"
fi
if [ -f "$T/p1/firstboot/install.step3.started" ]; then
    emmc_fail "marker wrote step3.started"
fi
_got=$(tr -d ' \n' < "$T/p1/firstboot/install.step2.started" 2>/dev/null || true)
if [ "$_got" != nope ]; then
    emmc_fail "marker step2.started [$_got]"
fi

emmc_prepare
set +e
emmc_apply
_rc=$?
set -e
if [ "$_rc" -ne 0 ]; then
    emmc_fail "stage apply rc $_rc"
fi
_big=$(find "$T/p1/install" -type f -size +17825792c | head -1 || true)
if [ -n "$_big" ]; then
    emmc_fail "p1 install has $_big"
fi
emmc_assert_layout uboot

echo "test_install_stage_space ok"
