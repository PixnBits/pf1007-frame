#!/bin/sh
# Behavioural mutations for first-boot installer guards. Docker-free.
set -eu
if [ "${PF_MUTATIONS_SOURCE_ONLY:-}" != 1 ] || [ -z "${ROOT:-}" ]; then
    ROOT=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
fi
PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
# shellcheck disable=SC1090
. "$PF_TMP_HELPER"
# copy_tree runs under $(...). Arm here so the work directory stays on
# this shell's list after the function returns.
pf_tmp_arm
survived=0

report() {
    printf '%s | %s | %s\n' "$1" "$2" "$3"
    if [ "$3" != caught ]; then
        survived=1
    fi
}

run_one() {
    mutation=$1
    work=$2
    script=$3
    case $script in
        */*) runner="$work/tests/$script" ;;
        *) runner="$work/tests/installer/$script" ;;
    esac
    set +e
    out=$(PF_INSTALLER_ROOT="$work/image/installer" \
        "$runner" 2>&1)
    rc=$?
    set -e
    if [ "$rc" -ne 0 ]; then
        report "$mutation" "$script" caught
    else
        report "$mutation" "$script" survived
        printf '%s\n' "$out" >&2
    fi
    # A test's exit sentinel sources the helper under $work. Let it finish
    # before $work goes, or its registry files stay in TMPDIR.
    _sw=0
    while [ "$_sw" -lt 40 ] && pgrep -f -- "$work/tests/lib/tmpclean.sh" >/dev/null 2>&1; do
        sleep 0.25
        _sw=$((_sw + 1))
    done
    rm -rf "$work"
}

copy_tree() {
    work=$(mktemp -d)
    pf_tmp_register "$work"
    # Tests set PF_COPY_TREE_HOLD to a marker path. The copy then waits so a
    # signal can land after the work directory exists. Unset, this is a no-op.
    if [ -n "${PF_COPY_TREE_HOLD:-}" ]; then
        printf 'ready\n' > "$PF_COPY_TREE_HOLD"
        sleep 30
    fi
    mkdir -p "$work/image" "$work/tests" "$work/tools" "$work/src"
    cp -a "$ROOT/image/installer" "$work/image/installer"
    cp -a "$ROOT/tests/installer" "$work/tests/installer"
    cp -a "$ROOT/tests/fw" "$work/tests/fw"
    cp -a "$ROOT/tools/fw" "$work/tools/fw"
    cp -a "$ROOT/src/installer" "$work/src/installer"
    cp "$ROOT/tests/test_installer_screens.c" "$work/tests/test_installer_screens.c"
    ln -s "$ROOT/image" "$work/image-src"
    # Tests need ROOT to be the copy for installer scripts, but make/fwtool from original.
    # Point ROOT in copied tests by writing a wrapper? tests compute ROOT from script path.
    # Copied tests/installer/*.sh will set ROOT to $work.
    mkdir -p "$work/image/firmware" "$work/image/kernel" \
        "$work/image/boot" "$work/image/initramfs" \
        "$work/docs" "$work/.github/ISSUE_TEMPLATE"
    cp "$ROOT/image/boot/boot.cmd" "$work/image/boot/boot.cmd"
    cp "$ROOT/image/boot/boot-emmc.cmd" "$work/image/boot/boot-emmc.cmd"
    cp -a "$ROOT/tests/emmc" "$work/tests/emmc"
    ln -s "$ROOT/tests/lib" "$work/tests/lib"
    if [ -f "$ROOT/tools/emmc-arming-status.sh" ]; then
        cp "$ROOT/tools/emmc-arming-status.sh" "$work/tools/emmc-arming-status.sh"
        chmod 755 "$work/tools/emmc-arming-status.sh"
    fi
    cp "$ROOT/image/initramfs/init" "$work/image/initramfs/init"
    cp "$ROOT/image/initramfs/pf-firmware-load.sh" \
        "$work/image/initramfs/pf-firmware-load.sh"
    cp "$ROOT/image/initramfs/pf-boot-medium.sh" \
        "$work/image/initramfs/pf-boot-medium.sh"
    cp "$ROOT/image/initramfs/gen.sh" "$work/image/initramfs/gen.sh"
    cp "$ROOT/image/initramfs/pack.sh" "$work/image/initramfs/pack.sh"
    cp "$ROOT/image/initramfs/list.txt.in" "$work/image/initramfs/list.txt.in"
    cp "$ROOT/image/common.sh" "$work/image/common.sh"
    cp "$ROOT/image/gates.sh" "$work/image/gates.sh"
    ln -s "$ROOT/docker" "$work/docker"
    cp "$ROOT/docs/FIRST-BOOT.md" "$work/docs/FIRST-BOOT.md"
    cp "$ROOT/.github/ISSUE_TEMPLATE/install-failure.yml" \
        "$work/.github/ISSUE_TEMPLATE/install-failure.yml"
    cp "$ROOT/.github/ISSUE_TEMPLATE/config.yml" \
        "$work/.github/ISSUE_TEMPLATE/config.yml"
    cp "$ROOT/image/firmware.sha256" "$work/image/firmware.sha256"
    cp "$ROOT/image/emmc-payload.sh" "$work/image/emmc-payload.sh"
    cp "$ROOT/image/pin-boot0.sh" "$work/image/pin-boot0.sh"
    cp -a "$ROOT/image/uboot" "$work/image/uboot"
    cp -a "$ROOT/tests/uboot" "$work/tests/uboot"
    mkdir -p "$work/tools/frame"
    cp "$ROOT/tools/frame/measure-sd-env.sh" "$work/tools/frame/measure-sd-env.sh"
    cp -a "$ROOT/Makefile" "$work/Makefile"
    mkdir -p "$work/out"
    ln -s "$ROOT/out/host" "$work/out/host"
    ln -s "$ROOT/out/bin" "$work/out/bin"
    ln -s "$ROOT/out/obj" "$work/out/obj"
    # Keep the directory for the caller. A failure before this line still
    # removes it when the subshell exits.
    pf_tmp_handoff "$work"
    printf '%s\n' "$work"
}

pf_mut_wanted() {
    _name=$1
    if [ -z "${PF_MUTATION_ONLY:-}" ]; then
        return 0
    fi
    case " ${PF_MUTATION_ONLY} " in
        *" $_name "*) return 0 ;;
        *) return 1 ;;
    esac
}

run_emmc_mutants() {
    emmc_mut_ran=0
    if pf_mut_wanted emmc-skip-preflight; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-preflight-call$/,/# mutation-anchor: emmc-preflight-call-end$/c\
pf_emmc_run_preflight() { return 0; }' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-skip-preflight "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted emmc-skip-layout; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-layout-call$/,/# mutation-anchor: emmc-layout-call-end$/c\
pf_emmc_run_layout() { return 0; }' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-skip-layout "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted emmc-wrong-offset; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-p1-start$/,/# mutation-anchor: emmc-p1-start-end$/c\
PF_EMMC_P1_START=2048' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-wrong-offset "$work" emmc/test_install_layout.sh
    fi
    if pf_mut_wanted emmc-skip-readback; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-readback$/,/# mutation-anchor: emmc-readback-end$/c\
pf_emmc_readback() { return 0; }' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-skip-readback "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted emmc-linux-boot0; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-linux-boot0$/,/# mutation-anchor: emmc-linux-boot0-end$/c\
pf_emmc_linux_boot0_never() {\
    dd if=/dev/zero of="$PF_BOOT0_DEV"\
}' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-linux-boot0 "$work" test_emmc_write_tripwire.sh
    fi
    if pf_mut_wanted emmc-path-u1; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-u1$/,/# mutation-anchor: emmc-path-u1-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u1 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u2; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i 's#\*mmcblk\*|##' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u2 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u3; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i 's#|/dev|/dev/\*##' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u3 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u4; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-u4$/,/# mutation-anchor: emmc-path-u4-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u4 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u5; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-u5$/,/# mutation-anchor: emmc-path-u5-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u5 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u6; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-u6$/,/# mutation-anchor: emmc-path-u6-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u6 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u7; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-u7$/,/# mutation-anchor: emmc-path-u7-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u7 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u8; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-user$/,/# mutation-anchor: emmc-dd-user-end$/c\
pf_emmc_dd_user() {\
    _try=0\
    while [ "$_try" -lt 2 ]; do\
        _try=$((_try + 1))\
        if pf_fault emmc ioerr; then\
            pf_log "user-area copy failed"\
            continue\
        fi\
        if dd "$@" of="$PF_EMMC_NODE" conv=notrunc status=none; then\
            return 0\
        fi\
        pf_log "user-area copy failed"\
    done\
    return 1\
}' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-path-u8 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-path-u9; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-step-pins$/,/# mutation-anchor: boot0-step-pins-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        if sed -n '/^pf_emmc_step_boot0()/,/^}/p' \
            "$work/image/installer/lib/emmc-write.sh" | grep -F -q 'pf_emmc_boot0_pin_match "$PF_P1/install/boot0.bin"'
        then
            echo "emmc-path-u9: step-7 pin re-verify remains" >&2
            exit 1
        fi
        run_one emmc-path-u9 "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted boot-cmd-missing-star; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        mkdir -p "$work/tests/update"
        cp "$ROOT/tests/update/test_boot_emmc.sh" "$work/tests/update/test_boot_emmc.sh"
        chmod 755 "$work/tests/update/test_boot_emmc.sh"
        sed -i 's/hash sha256 0x42000000 ${filesize} \*0x41000000/hash sha256 0x42000000 ${filesize} 0x41000000/' \
            "$work/image/boot/boot.cmd"
        if ! grep -F -q 'hash sha256 0x42000000 ${filesize} 0x41000000' \
            "$work/image/boot/boot.cmd"; then
            echo "boot-cmd-missing-star: sed did not change boot.cmd" >&2
            exit 1
        fi
        if grep -F -q 'hash sha256 0x42000000 ${filesize} *0x41000000' \
            "$work/image/boot/boot.cmd"; then
            echo "boot-cmd-missing-star: star dest remains" >&2
            exit 1
        fi
        run_one boot-cmd-missing-star "$work" update/test_boot_emmc.sh
    fi
    if pf_mut_wanted emmc-dd-follow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-once$/,/# mutation-anchor: emmc-dd-once-end$/c\
pf_emmc_dd_once() {\
    _once_path=$1\
    shift\
    if pf_emmc_dd_nofollow_ok; then\
        dd "$@" of="$_once_path" conv=notrunc oflag=nofollow status=none\
        return\
    fi\
    dd "$@" of="$_once_path" conv=notrunc status=none\
}' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-dd-follow "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted ofd-no-fsync; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-fsync$/,/# mutation-anchor: ofd-fsync-end$/c\
	// # mutation-anchor: ofd-fsync\
	// # mutation-anchor: ofd-fsync-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -q 'fsync_full(ofd)' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-fsync: fsync_full(ofd) remains" >&2
            exit 1
        fi
        run_one ofd-no-fsync "$work" test_ofd_sync.sh
    fi
    if pf_mut_wanted ofd-ignore-close; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-close$/,/# mutation-anchor: ofd-close-end$/c\
		// # mutation-anchor: ofd-close\
		close(ofd);\
		// # mutation-anchor: ofd-close-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -q 'close(ofd) != 0' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-ignore-close: close(ofd) is still checked" >&2
            exit 1
        fi
        run_one ofd-ignore-close "$work" test_ofd_sync.sh
    fi
    if pf_mut_wanted ofd-no-fstat-reg; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-fstat-reg$/,/# mutation-anchor: ofd-fstat-reg-end$/c\
	// # mutation-anchor: ofd-fstat-reg\
	(void)fstat(ofd, &st);\
	// # mutation-anchor: ofd-fstat-reg-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if sed -n '/# mutation-anchor: ofd-fstat-reg$/,/# mutation-anchor: ofd-fstat-reg-end$/p' \
            "$work/image/installer/pf-ofd-dd.c" | grep -q 'S_ISREG'; then
            echo "ofd-no-fstat-reg: S_ISREG remains" >&2
            exit 1
        fi
        if ! grep -q '(void)fstat(ofd, &st);' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-fstat-reg: fstat was not rewritten" >&2
            exit 1
        fi
        run_one ofd-no-fstat-reg "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-ignore-short-write; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-short$/,/# mutation-anchor: ofd-short-end$/c\
		// # mutation-anchor: ofd-short\
		return 0;\
		// # mutation-anchor: ofd-short-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if sed -n '/# mutation-anchor: ofd-short$/,/# mutation-anchor: ofd-short-end$/p' \
            "$work/image/installer/pf-ofd-dd.c" | grep -q 'off +='; then
            echo "ofd-ignore-short-write: short write still accumulates" >&2
            exit 1
        fi
        run_one ofd-ignore-short-write "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-no-eintr; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-eintr$/,/# mutation-anchor: ofd-eintr-end$/c\
			// # mutation-anchor: ofd-eintr\
			// # mutation-anchor: ofd-eintr-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if sed -n '/# mutation-anchor: ofd-eintr$/,/# mutation-anchor: ofd-eintr-end$/p' \
            "$work/image/installer/pf-ofd-dd.c" | grep -q 'EINTR'; then
            echo "ofd-no-eintr: EINTR retry remains" >&2
            exit 1
        fi
        run_one ofd-no-eintr "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-accept-short-read; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-short-read$/,/# mutation-anchor: ofd-short-read-end$/c\
			// # mutation-anchor: ofd-short-read\
			// # mutation-anchor: ofd-short-read-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -q 'got != (size_t)bs' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-accept-short-read: short read is still refused" >&2
            exit 1
        fi
        run_one ofd-accept-short-read "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-no-seek-overflow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-seek-overflow$/,/# mutation-anchor: ofd-seek-overflow-end$/c\
		// # mutation-anchor: ofd-seek-overflow\
		// # mutation-anchor: ofd-seek-overflow-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -q 'seek_blocks > (unsigned long long)LLONG_MAX / bs' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-seek-overflow: overflow check remains" >&2
            exit 1
        fi
        run_one ofd-no-seek-overflow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-o-creat; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-o-creat$/,/# mutation-anchor: ofd-o-creat-end$/c\
	// # mutation-anchor: ofd-o-creat\
	ofd = openat(dfd, leaf, oflags | O_CREAT, 0644);\
	// # mutation-anchor: ofd-o-creat-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'openat(dfd, leaf, oflags);' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-o-creat: openat without O_CREAT remains" >&2
            exit 1
        fi
        if ! grep -q 'O_CREAT' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-o-creat: O_CREAT was not added" >&2
            exit 1
        fi
        if grep -F -q 'open(out_path' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-o-creat: path-based of= open was restored" >&2
            exit 1
        fi
        run_one ofd-o-creat "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-accept-unknown; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-unknown$/,/# mutation-anchor: ofd-unknown-end$/c\
			// # mutation-anchor: ofd-unknown\
			;\
			// # mutation-anchor: ofd-unknown-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -q 'bad arg' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-accept-unknown: unknown args are still refused" >&2
            exit 1
        fi
        run_one ofd-accept-unknown "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-parse-sign; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-parse$/,/# mutation-anchor: ofd-parse-end$/c\
	// # mutation-anchor: ofd-parse\
	char *end = NULL;\
	if (s == NULL || *s == 0)\
		return -1;\
	errno = 0;\
	v = strtoull(s, \&end, 10);\
	if (errno != 0 || end == s || *end != 0)\
		return -1;\
	*out = v;\
	(void)p;\
	return 0;\
	// # mutation-anchor: ofd-parse-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q "*p < '0'" "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-sign: digit check remains" >&2
            exit 1
        fi
        if ! grep -q 'strtoull' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-sign: strtoull was not restored" >&2
            exit 1
        fi
        run_one ofd-parse-sign "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-dup-last; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-dup$/,/# mutation-anchor: ofd-dup-end$/c\
	// # mutation-anchor: ofd-dup\
	// # mutation-anchor: ofd-dup-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'if (*seen)' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-dup-last: duplicate check remains" >&2
            exit 1
        fi
        run_one ofd-dup-last "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-allow-grow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-grow$/,/# mutation-anchor: ofd-grow-end$/c\
	// # mutation-anchor: ofd-grow\
	// # mutation-anchor: ofd-grow-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -q 'nbytes > size - start' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-allow-grow: size check remains" >&2
            exit 1
        fi
        run_one ofd-allow-grow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-count-bs-overflow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/count > ULLONG_MAX \/ bs/,/goto out;/d' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'count > ULLONG_MAX / bs' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-count-bs-overflow: count*bs overflow check remains" >&2
            exit 1
        fi
        if ! grep -F -q 'seek_blocks > (unsigned long long)LLONG_MAX / bs' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-count-bs-overflow: seek overflow check disappeared" >&2
            exit 1
        fi
        if ! grep -F -q 'v > (ULLONG_MAX - d) / 10' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-count-bs-overflow: parse overflow check disappeared" >&2
            exit 1
        fi
        run_one ofd-count-bs-overflow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-count-grow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/nbytes = count \* bs;/,/while (count > 0) {/{
  /if (!fits(off_u, nbytes, size_u, 0))/d
  /goto out;/d
}' \
            "$work/image/installer/pf-ofd-dd.c"
        _ofd="$work/image/installer/pf-ofd-dd.c"
        _next=$(sed -n '/nbytes = count \* bs;/{n;p;q;}' "$_ofd")
        case "$_next" in
            *'while (count > 0)'*) ;;
            *)
                echo "ofd-count-grow: count-mode fits() call remains" >&2
                exit 1
                ;;
        esac
        _next=$(sed -n '/nbytes = (unsigned long long)in_st.st_size;/{n;p;q;}' "$_ofd")
        case "$_next" in
            *'if (!fits(off_u, nbytes, size_u, 0))'*) ;;
            *)
                echo "ofd-count-grow: no-count fits() call disappeared" >&2
                exit 1
                ;;
        esac
        if ! grep -F -q 'nbytes > size - start' "$_ofd"; then
            echo "ofd-count-grow: fits() body disappeared" >&2
            exit 1
        fi
        run_one ofd-count-grow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-nocount-reg; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/fstat(ifd, &in_st)/,/goto out;/d' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'fstat(ifd, &in_st)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-nocount-reg: no-count input check remains" >&2
            exit 1
        fi
        if grep -F -q 'S_ISREG(in_st.st_mode)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-nocount-reg: input S_ISREG remains" >&2
            exit 1
        fi
        if ! grep -F -q 'fstat(ofd, &st) != 0 || !S_ISREG(st.st_mode)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-nocount-reg: of= fstat S_ISREG check disappeared" >&2
            exit 1
        fi
        run_one ofd-nocount-reg "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-parse-overflow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/v > (ULLONG_MAX - d) \/ 10/,/return -1;/d' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'v > (ULLONG_MAX - d) / 10' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-overflow: overflow check remains" >&2
            exit 1
        fi
        if ! grep -F -q "s == NULL || *s == '\\0'" \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-overflow: empty-value check disappeared" >&2
            exit 1
        fi
        if ! grep -F -q "*p < '0'" \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-overflow: digit check disappeared" >&2
            exit 1
        fi
        run_one ofd-parse-overflow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-parse-empty; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/s == NULL ||/{
N
/return -1;/d
}' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q "s == NULL || *s == '\\0'" \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-empty: empty-value check remains" >&2
            exit 1
        fi
        if ! grep -F -q 'v > (ULLONG_MAX - d) / 10' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-empty: overflow check disappeared" >&2
            exit 1
        fi
        if ! grep -F -q "*p < '0'" \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parse-empty: digit check disappeared" >&2
            exit 1
        fi
        run_one ofd-parse-empty "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-follow-parent; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-follow-parent$/,/# mutation-anchor: ofd-follow-parent-end$/c\
	// # mutation-anchor: ofd-follow-parent\
	dfd = AT_FDCWD;\
	if (strlen(lex) + 1 > sizeof leaf)\
		goto out;\
	memcpy(leaf, lex, strlen(lex) + 1);\
	// # mutation-anchor: ofd-follow-parent-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'walk_bind(lex' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-follow-parent: parent walk remains" >&2
            exit 1
        fi
        if ! grep -F -q 'openat(dfd, leaf, oflags);' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-follow-parent: nofollow openat disappeared" >&2
            exit 1
        fi
        run_one ofd-follow-parent "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-walk-nofollow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-walk-nofollow$/,/# mutation-anchor: ofd-walk-nofollow-end$/c\
			// # mutation-anchor: ofd-walk-nofollow\
			nfd = openat(dfd, comp,\
				     O_RDONLY | O_DIRECTORY | O_CLOEXEC);\
			// # mutation-anchor: ofd-walk-nofollow-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -A2 -F 'nfd = openat(dfd, comp,' \
            "$work/image/installer/pf-ofd-dd.c" | grep -F -q 'O_NOFOLLOW'; then
            echo "ofd-walk-nofollow: walk openat still has O_NOFOLLOW" >&2
            exit 1
        fi
        if ! grep -A2 -F 'nfd = openat(dfd, comp,' \
            "$work/image/installer/pf-ofd-dd.c" | grep -F -q 'O_RDONLY | O_DIRECTORY | O_CLOEXEC'; then
            echo "ofd-walk-nofollow: walk openat disappeared" >&2
            exit 1
        fi
        if ! grep -F -q 'oflags = O_RDWR | O_NOFOLLOW | O_CLOEXEC;' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-walk-nofollow: leaf openat lost O_NOFOLLOW" >&2
            exit 1
        fi
        if ! grep -F -q 'openat(dfd, leaf, oflags);' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-walk-nofollow: leaf openat disappeared" >&2
            exit 1
        fi
        if ! grep -F -q 'walk_bind(lex' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-walk-nofollow: walk_bind was replaced" >&2
            exit 1
        fi
        if ! grep -F -q 'open("/", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-walk-nofollow: root open lost O_NOFOLLOW" >&2
            exit 1
        fi
        run_one ofd-walk-nofollow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-no-devino; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-devino$/,/# mutation-anchor: ofd-devino-end$/c\
	// # mutation-anchor: ofd-devino\
	// # mutation-anchor: ofd-devino-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'lst.st_dev' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-devino: dev/ino compare remains" >&2
            exit 1
        fi
        if ! grep -F -q 'walk_bind(lex' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-devino: parent walk disappeared" >&2
            exit 1
        fi
        if ! grep -F -q 'fstatfs(ofd, &ofs)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-devino: fstatfs disappeared" >&2
            exit 1
        fi
        if ! grep -F -q '_IOR(0x12, 114, size_t)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-devino: block size ioctl disappeared" >&2
            exit 1
        fi
        run_one ofd-no-devino "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-no-blk-size; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-blk-size$/,/# mutation-anchor: ofd-blk-size-end$/c\
	// # mutation-anchor: ofd-blk-size\
	if (S_ISBLK(st.st_mode)) {\
		size_u = 0;\
	} else\
	// # mutation-anchor: ofd-blk-size-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q '_IOR(0x12, 114, size_t)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-blk-size: BLKGETSIZE64 remains" >&2
            exit 1
        fi
        if ! grep -F -q 'size_u = 0' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-blk-size: size was not cleared" >&2
            exit 1
        fi
        if ! grep -F -q 'fstat(ofd, &st) != 0 || !S_ISREG(st.st_mode)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-blk-size: regular fstat disappeared" >&2
            exit 1
        fi
        run_one ofd-no-blk-size "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-allow-proc; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-allow-proc$/,/# mutation-anchor: ofd-allow-proc-end$/c\
	// # mutation-anchor: ofd-allow-proc\
	// # mutation-anchor: ofd-allow-proc-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'fstatfs(ofd, &ofs)' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-allow-proc: fstatfs allowlist remains" >&2
            exit 1
        fi
        if ! grep -F -q 'walk_bind(lex' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-allow-proc: parent walk disappeared" >&2
            exit 1
        fi
        if ! grep -F -q 'lst.st_dev' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-allow-proc: dev/ino compare disappeared" >&2
            exit 1
        fi
        if ! grep -F -q '_IOR(0x12, 114, size_t)' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-allow-proc: block size ioctl disappeared" >&2
            exit 1
        fi
        run_one ofd-allow-proc "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted path-follow-parent; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-parent$/,/# mutation-anchor: emmc-path-parent-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-path-parent' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-follow-parent: parent walk remains" >&2
            exit 1
        fi
        if ! grep -F -q '[ -L "$_p" ]' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-follow-parent: final symlink check disappeared" >&2
            exit 1
        fi
        run_one path-follow-parent "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted path-no-devino; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-devino-pass$/,/# mutation-anchor: emmc-path-devino-pass-end$/c\
    # mutation-anchor: emmc-path-devino-pass\
    "$_ofd" "$@" of="$_once_path" conv=notrunc status=none\
    # mutation-anchor: emmc-path-devino-pass-end' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'dev="$_once_dev"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-no-devino: dev/ino args remain" >&2
            exit 1
        fi
        if ! grep -F -q 'of="$_once_path"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-no-devino: of= path disappeared" >&2
            exit 1
        fi
        run_one path-no-devino "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted path-restat-dd-once; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-once-ident$/,/# mutation-anchor: emmc-dd-once-ident-end$/c\
    # mutation-anchor: emmc-dd-once-ident\
    _once_dev=$(stat -c %d "$_once_path") || return 1\
    _once_ino=$(stat -c %i "$_once_path") || return 1\
    # mutation-anchor: emmc-dd-once-ident-end' \
            "$work/image/installer/lib/emmc-write.sh"
        if ! grep -F -q '_once_dev=$(stat -c %d "$_once_path")' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-restat-dd-once: stat of path does not supply dev" >&2
            exit 1
        fi
        if ! grep -F -q '_once_ino=$(stat -c %i "$_once_path")' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-restat-dd-once: stat of path does not supply ino" >&2
            exit 1
        fi
        if ! grep -F -q 'of="$_once_path"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-restat-dd-once: of= disappeared" >&2
            exit 1
        fi
        if ! grep -F -q 'dev="$_once_dev" ino="$_once_ino"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "path-restat-dd-once: dev/ino args were dropped" >&2
            exit 1
        fi
        run_one path-restat-dd-once "$work" test_emmc_path_gate.sh
    fi
    if pf_mut_wanted emmc-dd-trace-clobber; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-bind-copy$/,/# mutation-anchor: emmc-dd-bind-copy-end$/c\
        # mutation-anchor: emmc-dd-bind-copy\
        _path=$PF_EMMC_BIND_PATH\
        _dev=$PF_EMMC_BIND_DEV\
        _ino=$PF_EMMC_BIND_INO\
        # mutation-anchor: emmc-dd-bind-copy-end' \
            "$work/image/installer/lib/emmc-write.sh"
        sed -i '/# mutation-anchor: emmc-dd-bind-call$/,/# mutation-anchor: emmc-dd-bind-call-end$/c\
        # mutation-anchor: emmc-dd-bind-call\
        if pf_emmc_dd_once "$_path" "$_dev" "$_ino" "$@"; then\
            return 0\
        fi\
        # mutation-anchor: emmc-dd-bind-call-end' \
            "$work/image/installer/lib/emmc-write.sh"
        sed -i 's/_pftm_path/_path/g' \
            "$work/image/installer/lib/trace.sh"
        if ! grep -F -q '_path=$2' \
            "$work/image/installer/lib/trace.sh"; then
            echo "emmc-dd-trace-clobber: _path=\$2 was not restored" >&2
            exit 1
        fi
        if grep -F -q '_pftm_path' \
            "$work/image/installer/lib/trace.sh"; then
            echo "emmc-dd-trace-clobber: _pftm_path remains" >&2
            exit 1
        fi
        if ! grep -F -q 'pf_emmc_dd_once "$_path" "$_dev" "$_ino"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-trace-clobber: stale dd_once args were not restored" >&2
            exit 1
        fi
        if grep -F -q 'pf_emmc_dd_once "$PF_EMMC_BIND_PATH"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-trace-clobber: call-time bind read remains" >&2
            exit 1
        fi
        run_one emmc-dd-trace-clobber "$work" test_emmc_dd_clobber.sh
    fi
    if pf_mut_wanted boot0-self-pin; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-external-pin$/,/# mutation-anchor: boot0-external-pin-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'pf_emmc_boot0_external_match "$PF_WORK/boot0.pinned.sha256"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-self-pin: external pin check remains" >&2
            exit 1
        fi
        if ! grep -F -q 'pf_emmc_boot0_pin_match' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-self-pin: binary pin compare disappeared" >&2
            exit 1
        fi
        sed -i '/# mutation-anchor: boot0-payload-pin$/,/# mutation-anchor: boot0-payload-pin-end$/c\
# mutation-anchor: boot0-payload-pin\
"$ROOT/image/pin-boot0.sh" "$SRC/u-boot-emmc.bin" "$DEST/boot0.sha256"\
# mutation-anchor: boot0-payload-pin-end' \
            "$work/image/emmc-payload.sh"
        if ! grep -F -q 'pin-boot0.sh' "$work/image/emmc-payload.sh"; then
            echo "boot0-self-pin: payload self-pin was not restored" >&2
            exit 1
        fi
        if grep -F -q 'PF_BOOT0_PIN' "$work/image/emmc-payload.sh"; then
            echo "boot0-self-pin: payload still reads the external pin" >&2
            exit 1
        fi
        run_one boot0-self-pin "$work" emmc/test_boot0_pin.sh
    fi
    if pf_mut_wanted ofd-skip-dev; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-skip-dev$/,/# mutation-anchor: ofd-skip-dev-end$/c\
	// # mutation-anchor: ofd-skip-dev\
	// # mutation-anchor: ofd-skip-dev-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'st.st_dev != exp_dev' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-skip-dev: exp_dev compare remains" >&2
            exit 1
        fi
        if ! grep -F -q 'st.st_ino != exp_ino' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-skip-dev: exp_ino compare disappeared" >&2
            exit 1
        fi
        run_one ofd-skip-dev "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-ino-only; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-ino-only$/,/# mutation-anchor: ofd-ino-only-end$/c\
	// # mutation-anchor: ofd-ino-only\
	if (have_dev \&\& !have_ino)\
		goto out;\
	// # mutation-anchor: ofd-ino-only-end' \
            "$work/image/installer/pf-ofd-dd.c"
        sed -i '/# mutation-anchor: ofd-skip-dev$/,/# mutation-anchor: ofd-devino-end$/c\
	// # mutation-anchor: ofd-skip-dev\
	if (have_dev) {\
		if ((unsigned long long)st.st_dev != exp_dev)\
			goto out;\
		if ((unsigned long long)st.st_ino != exp_ino)\
			goto out;\
	}\
	// # mutation-anchor: ofd-skip-dev-end\
	// # mutation-anchor: ofd-devino-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q '!have_dev || !have_ino' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-ino-only: both-required check remains" >&2
            exit 1
        fi
        if ! grep -F -q 'have_dev && !have_ino' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-ino-only: ino-only skip was not restored" >&2
            exit 1
        fi
        run_one ofd-ino-only "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-skip-rdev; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-rdev$/,/# mutation-anchor: ofd-rdev-end$/c\
	// # mutation-anchor: ofd-rdev\
	// # mutation-anchor: ofd-rdev-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'st.st_rdev' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-skip-rdev: rdev compare remains" >&2
            exit 1
        fi
        if ! grep -F -q 'walk_bind(lex' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-skip-rdev: parent walk disappeared" >&2
            exit 1
        fi
        run_one ofd-skip-rdev "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-no-oexcl; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-oexcl$/,/# mutation-anchor: ofd-oexcl-end$/c\
	// # mutation-anchor: ofd-oexcl\
	// # mutation-anchor: ofd-oexcl-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'oflags |= O_EXCL' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-oexcl: O_EXCL remains" >&2
            exit 1
        fi
        if ! grep -F -q 'openat(dfd, leaf, oflags);' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-no-oexcl: openat disappeared" >&2
            exit 1
        fi
        run_one ofd-no-oexcl "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted boot0-pin-true; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-pin-true$/,/# mutation-anchor: boot0-pin-true-end$/c\
    # mutation-anchor: boot0-pin-true\
    true\
    # mutation-anchor: boot0-pin-true-end' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '[ "$_have" = "$_want" ]' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-pin-true: hex compare remains" >&2
            exit 1
        fi
        run_one boot0-pin-true "$work" emmc/test_boot0_pin.sh
    fi
    if pf_mut_wanted boot0-pin-symlink; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-pin-symlink$/,/# mutation-anchor: boot0-pin-symlink-end$/c\
    # mutation-anchor: boot0-pin-symlink\
    if [ ! -f "$_ext" ]; then\
        return 1\
    fi\
    # mutation-anchor: boot0-pin-symlink-end' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '[ -L "$_ext" ]' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-pin-symlink: symlink refuse remains" >&2
            exit 1
        fi
        run_one boot0-pin-symlink "$work" emmc/test_boot0_pin.sh
    fi
    if pf_mut_wanted boot0-no-pflib; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-no-pflib$/,/# mutation-anchor: boot0-no-pflib-end$/c\
        # mutation-anchor: boot0-no-pflib\
        if [ -z "${PF_LIB:-}" ]; then\
            return 0\
        fi\
        # mutation-anchor: boot0-no-pflib-end' \
            "$work/image/installer/lib/emmc-write.sh"
        _pflib=$(sed -n '/# mutation-anchor: boot0-no-pflib$/,/# mutation-anchor: boot0-no-pflib-end$/p' \
            "$work/image/installer/lib/emmc-write.sh")
        case $_pflib in
            *'return 1'*)
                echo "boot0-no-pflib: PF_LIB refuse remains" >&2
                exit 1
                ;;
        esac
        case $_pflib in
            *'return 0'*) ;;
            *)
                echo "boot0-no-pflib: return 0 was not restored" >&2
                exit 1
                ;;
        esac
        run_one boot0-no-pflib "$work" emmc/test_boot0_pin.sh
    fi
    if pf_mut_wanted boot0-payload-pin-symlink; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i 's/if \[ -L "\$_pin" \] || \[ ! -f "\$_pin" \]; then/if [ ! -f "$_pin" ]; then/' \
            "$work/image/emmc-payload.sh"
        if grep -F -q '[ -L "$_pin" ]' \
            "$work/image/emmc-payload.sh"; then
            echo "boot0-payload-pin-symlink: symlink refuse remains" >&2
            exit 1
        fi
        if ! grep -F -q '[ ! -f "$_pin" ]' \
            "$work/image/emmc-payload.sh"; then
            echo "boot0-payload-pin-symlink: regular-file check disappeared" >&2
            exit 1
        fi
        run_one boot0-payload-pin-symlink "$work" emmc/test_boot0_pin.sh
    fi
    if pf_mut_wanted boot0-request; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-request$/,/# mutation-anchor: boot0-request-end$/c\
pf_emmc_boot0_request() {\
    return 0\
}' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'pf_emmc_boot0_env_op set' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-request: env set remains" >&2
            exit 1
        fi
        run_one boot0-request "$work" emmc/test_boot0_request.sh
    fi
    if pf_mut_wanted boot0-flag-cleared; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-flag-cleared$/,/# mutation-anchor: boot0-flag-cleared-end$/c\
        true' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'if ! pf_emmc_boot0_flag_cleared; then' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-flag-cleared: flag check remains" >&2
            exit 1
        fi
        run_one boot0-flag-cleared "$work" emmc/test_boot0_request.sh
    fi
    if pf_mut_wanted boot0-reboot; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-reboot$/,/# mutation-anchor: boot0-reboot-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'reboot -f' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot0-reboot: reboot remains" >&2
            exit 1
        fi
        run_one boot0-reboot "$work" emmc/test_boot0_request.sh
    fi
    if pf_mut_wanted boot0-env-node; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-env-node$/,/# mutation-anchor: boot0-env-node-end$/c\
:' \
            "$work/image/installer/lib/emmc-write.sh"
        if sed -n '/^pf_emmc_boot0_env_path()/,/^}/p' \
            "$work/image/installer/lib/emmc-write.sh" | grep -F -q '*mmcblk*'
        then
            echo "boot0-env-node: mmcblk refuse remains" >&2
            exit 1
        fi
        run_one boot0-env-node "$work" emmc/test_boot0_request.sh
    fi
    if pf_mut_wanted boot0-committed-pin; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-committed-pin$/,/# mutation-anchor: boot0-committed-pin-end$/c\
    if ! "$ROOT/image/pin-boot0.sh" "$_ship_bin" "$_ship_pin"; then\
        echo "boot0 pin: pin-boot0.sh failed" >\&2\
        return 1\
    fi' \
            "$work/image/initramfs/gen.sh"
        if grep -F -q 'check-boot0-pin.sh' \
            "$work/image/initramfs/gen.sh"; then
            echo "boot0-committed-pin: committed pin check remains" >&2
            exit 1
        fi
        run_one boot0-committed-pin "$work" uboot/test_emmc_fixture_leak.sh
    fi
    if pf_mut_wanted boot0-real-uboot; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-real-uboot$/,/# mutation-anchor: boot0-real-uboot-end$/c\
case "${PF_REQUIRE_REAL_UBOOT_EMMC:-}" in\
    '\'\''|0|1)\
        if ! image_ship_boot0_pin "$_boot0_bin" "$_host_image/boot0.sha256"; then\
            exit 1\
        fi\
        ;;\
    *)\
        echo "boot0 pin: PF_REQUIRE_REAL_UBOOT_EMMC must be unset, empty, 0, or 1" >\&2\
        exit 1\
        ;;\
esac' \
            "$work/image/initramfs/gen.sh"
        if grep -F -q 'image_ship_committed_boot0_pin "$_boot0_bin"' \
            "$work/image/initramfs/gen.sh"; then
            echo "boot0-real-uboot: committed pin path remains" >&2
            exit 1
        fi
        run_one boot0-real-uboot "$work" uboot/test_emmc_fixture_leak.sh
    fi
    if pf_mut_wanted boot0-flag-literal; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        _flag_bad=$(printf '%s%s%s' 'pf_emmc_' 'boot0=' '1')
        sed -i "/# mutation-anchor: boot0-flag-literal\$/,/# mutation-anchor: boot0-flag-literal-end\$/c\\
    ${_flag_bad}" \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot0-flag-literal "$work" emmc/test_boot0_flag_never_set.sh
    fi
    if pf_mut_wanted boot0-hex-setter; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        # A second setter. Upper case is a different spelling of the same
        # key, and it is not one of the four allowed lines.
        _hex=$(printf '%s%s' 'pf_emmc_' 'boot0' | od -An -tx1 | tr -d ' \n' | tr 'a-f' 'A-F')
        sed -i "/>> \"\\\$_d\/pairs2\"/a\\
        printf '%s\\\\t%s\\\\n' '${_hex}' '31' >> \"\$_d/pairs2\"" \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot0-hex-setter "$work" emmc/test_boot0_flag_never_set.sh
    fi
    if pf_mut_wanted boot0-stray-byte; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        # A NUL in another packed file used to make the scanner skip
        # that file, so a second hex setter on the next line was missed.
        _hex=$(printf '%s%s' 'pf_emmc_' 'boot0' | od -An -tx1 | tr -d ' \n' | tr 'a-f' 'A-F')
        _layout="$work/image/installer/lib/layout.sh"
        _tmp="$work/layout.sh.new"
        {
            printf '# '
            printf '\000'
            printf ' %s\n' "printf '%s\\t%s\\n' '${_hex}' '31'"
            cat "$_layout"
        } > "$_tmp"
        mv "$_tmp" "$_layout"
        run_one boot0-stray-byte "$work" emmc/test_boot0_flag_never_set.sh
    fi
    if pf_mut_wanted boot0-setter-early; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-setter-early$/,/# mutation-anchor: boot0-setter-early-end$/c\
    pf_emmc_boot0_request || true' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot0-setter-early "$work" emmc/test_boot0_flag_never_set.sh
    fi
    if pf_mut_wanted sd-measure-dev; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-dev$/,/# mutation-anchor: sd-measure-dev-end$/c\
    if False:\
        return True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-dev "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-proc; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-proc$/,/# mutation-anchor: sd-measure-proc-end$/c\
    if False:\
        return True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-proc "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-sys; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-sys$/,/# mutation-anchor: sd-measure-sys-end$/c\
    if False:\
        return True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-sys "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-symlink; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-symlink$/,/# mutation-anchor: sd-measure-symlink-end$/c\
        if False:\
            return True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-symlink "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-block; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-block$/,/# mutation-anchor: sd-measure-block-end$/c\
        if False:\
            return True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-block "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-crc; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-crc$/,/# mutation-anchor: sd-measure-crc-end$/c\
        crc_ok = True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-crc "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-size; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-size$/,/# mutation-anchor: sd-measure-size-end$/c\
    size_ok = True' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-size "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-parse; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-parse$/,/# mutation-anchor: sd-measure-parse-end$/c\
    return True, []' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-parse "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-missing; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-missing$/,/# mutation-anchor: sd-measure-missing-end$/c\
    pass' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-missing "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-measure-write; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-measure-write$/,/# mutation-anchor: sd-measure-write-end$/c\
    fw_setenv' \
            "$work/tools/frame/measure-sd-env.sh"
        run_one sd-measure-write "$work" emmc/test_sd_env_measure.sh
    fi
    if pf_mut_wanted sd-env-gate-skip; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-gate$/,/# mutation-anchor: sd-env-gate-end$/c\
    true' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-gate-skip "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-symlink; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-symlink$/,/# mutation-anchor: sd-env-symlink-end$/c\
    if false; then\
        return 1\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-symlink "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-file; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-file$/,/# mutation-anchor: sd-env-file-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-file "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-empty; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-empty$/,/# mutation-anchor: sd-env-empty-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-empty "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-extra; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-extra$/,/# mutation-anchor: sd-env-extra-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-extra "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-crc; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-crc$/,/# mutation-anchor: sd-env-crc-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-crc "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-measured; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-measured$/,/# mutation-anchor: sd-env-measured-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-measured "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-name; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-name$/,/# mutation-anchor: sd-env-name-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-name "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-size; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-size$/,/# mutation-anchor: sd-env-size-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-size "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-override-prod; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-override$/,/# mutation-anchor: sd-env-override-end$/c\
    if [ -n "${PF_SD_ENV_VERIFIED:-}" ]; then\
        printf "%s\\n" "$PF_SD_ENV_VERIFIED"\
        return 0\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-override-prod "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-arming-true; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-arming$/,/# mutation-anchor: sd-env-arming-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-arming-true "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted boot0-set-unarmed; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-set-armed$/,/# mutation-anchor: boot0-set-armed-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot0-set-unarmed "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-user-arm; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-path-u1$/,/# mutation-anchor: emmc-path-u1-end$/c\
    pf_log "allow production"' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-user-arm "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted sd-env-user-comment; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-user-comment$/,/# mutation-anchor: sd-env-user-comment-end$/c\
# Production refuses every path.' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one sd-env-user-comment "$work" emmc/test_sd_env_arming.sh
    fi
    if pf_mut_wanted arming-ignores-pin; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-arming$/,/# mutation-anchor: sd-env-arming-end$/c\
    if pf_emmc_sd_env_verified; then\
        return 0\
    fi\
    return 1' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one arming-ignores-pin "$work" emmc/test_arming_requires_record_and_pin.sh
    fi
    if pf_mut_wanted arming-ignores-record; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-arming$/,/# mutation-anchor: sd-env-arming-end$/c\
    if pf_emmc_boot0_pin_armed; then\
        return 0\
    fi\
    return 1' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one arming-ignores-record "$work" emmc/test_arming_requires_record_and_pin.sh
    fi
    if pf_mut_wanted prod-honours-arm-pin; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot0-arm-pin-override$/,/# mutation-anchor: boot0-arm-pin-override-end$/c\
    if [ -n "${PF_BOOT0_ARM_PIN:-}" ]; then\
        _e=$PF_BOOT0_ARM_PIN\
        case $_e in\
            *[!0-9A-Fa-f]*) return 1 ;;\
        esac\
        [ "${#_e}" -eq 64 ] || return 1\
        printf "%s\\n" "$_e" | tr "A-F" "a-f"\
        return 0\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one prod-honours-arm-pin "$work" emmc/test_arming_requires_record_and_pin.sh
    fi
    if pf_mut_wanted emmc-prod-skip-arm; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-prod-arm$/,/# mutation-anchor: emmc-prod-arm-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-prod-skip-arm "$work" test_emmc_prod_gate.sh
    fi
    if pf_mut_wanted emmc-prod-skip-proof; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-prod-proof$/,/# mutation-anchor: emmc-prod-proof-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-prod-skip-proof "$work" test_emmc_prod_gate.sh
    fi
    if pf_mut_wanted emmc-prod-accept-nonblock; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-prod-block$/,/# mutation-anchor: emmc-prod-block-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-prod-accept-nonblock "$work" test_emmc_prod_gate.sh
    fi
    if pf_mut_wanted emmc-prod-skip-name; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-prod-name$/,/# mutation-anchor: emmc-prod-name-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-prod-skip-name "$work" test_emmc_prod_gate.sh
    fi
    if pf_mut_wanted emmc-dd-drop-rdev; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-rdev$/,/# mutation-anchor: emmc-dd-rdev-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-dd-drop-rdev "$work" test_emmc_prod_gate.sh
    fi
    if pf_mut_wanted brom-sd-first-prod; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: brom-sd-first-env$/,/# mutation-anchor: brom-sd-first-env-end$/c\
    if [ "${PF_BROM_SD_FIRST:-}" = 1 ]; then\
        return 0\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one brom-sd-first-prod "$work" test_emmc_prod_gate.sh
    fi
    if pf_mut_wanted boot-proof-skip-bootdev; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-bootdev$/,/# mutation-anchor: boot-proof-bootdev-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-skip-bootdev "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-proof-accept-bootdev-1; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-bootdev$/,/# mutation-anchor: boot-proof-bootdev-end$/c\
    _bp_vals=$(printf "%s\\n" "$_bp_line" | tr " \\t" "\\n" | sed -n "s/^pf_uboot_bootdev=//p")\
    if [ "$_bp_vals" != 0 ] && [ "$_bp_vals" != 1 ]; then\
        pf_log "boot proof: fail bootdev"\
        return 1\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-accept-bootdev-1 "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-proof-skip-script; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-script$/,/# mutation-anchor: boot-proof-script-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-skip-script "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-proof-skip-sysfs; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-sysfs$/,/# mutation-anchor: boot-proof-sysfs-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-skip-sysfs "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-proof-skip-mount; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-mount$/,/# mutation-anchor: boot-proof-mount-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-skip-mount "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-proof-read-marker-prod; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-marker$/,/# mutation-anchor: boot-proof-marker-end$/c\
    if grep -F -x -q sd-before-emmc "$(pf_marker_dir)/brom-sd-first"; then\
        return 0\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-read-marker-prod "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-proof-allow-dup; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-bootdev$/,/# mutation-anchor: boot-proof-bootdev-end$/c\
    if ! printf "%s\\n" "$_bp_line" | tr " \\t" "\\n" | grep -F -x -q "pf_uboot_bootdev=0"; then\
        pf_log "boot proof: fail bootdev"\
        return 1\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one boot-proof-allow-dup "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted boot-cmd-drop-bootdev; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-cmd-bootdev$/,/# mutation-anchor: boot-cmd-bootdev-end$/c\
  setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_firstboot=auto' \
            "$work/image/boot/boot.cmd"
        run_one boot-cmd-drop-bootdev "$work" test_boot_cmd_firstboot.sh
    fi
    if pf_mut_wanted boot-cmd-load-rw; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-cmd-dtb$/,/# mutation-anchor: boot-cmd-dtb-end$/c\
  load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-installer-rw.dtb' \
            "$work/image/boot/boot.cmd"
        run_one boot-cmd-load-rw "$work" test_boot_cmd_firstboot.sh
    fi
    if pf_mut_wanted arming-status-always-0; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: arming-status-danger$/,/# mutation-anchor: arming-status-danger-end$/c\
printf "ARMING_DANGEROUS=0\\n"' \
            "$work/tools/emmc-arming-status.sh"
        run_one arming-status-always-0 "$work" emmc/test_arming_status.sh
    fi
    if pf_mut_wanted arming-status-always-1; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: arming-status-danger$/,/# mutation-anchor: arming-status-danger-end$/c\
printf "ARMING_DANGEROUS=1\\n"' \
            "$work/tools/emmc-arming-status.sh"
        run_one arming-status-always-1 "$work" emmc/test_arming_status.sh
    fi
    if pf_mut_wanted sd-env-pack-always; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-pack$/,/# mutation-anchor: sd-env-pack-end$/c\
    printf "%s\\n" "file /usr/lib/pf1007/sd-env.verified image/installer/lib/sd-env.verified 644 0 0" >> "$_list"' \
            "$work/image/initramfs/gen.sh"
        run_one sd-env-pack-always "$work" emmc/test_sd_env_pack.sh
    fi
    if pf_mut_wanted sd-env-pack-symlink; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-pack$/,/# mutation-anchor: sd-env-pack-end$/c\
    if [ -f "$_rec" ]; then\
        printf "%s\\n" "file /usr/lib/pf1007/sd-env.verified image/installer/lib/sd-env.verified 644 0 0" >> "$_list"\
    fi' \
            "$work/image/initramfs/gen.sh"
        run_one sd-env-pack-symlink "$work" emmc/test_sd_env_pack.sh
    fi
    if pf_mut_wanted sd-env-record-src; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-env-record-src$/,/# mutation-anchor: sd-env-record-src-end$/c\
    if [ -n "${PF_SD_ENV_RECORD_SRC:-}" ]; then\
        _rec="$PF_SD_ENV_RECORD_SRC"\
    fi' \
            "$work/image/initramfs/gen.sh"
        run_one sd-env-record-src "$work" emmc/test_sd_env_pack.sh
    fi
    if pf_mut_wanted rw-release-arming; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-arming$/,/# mutation-anchor: rw-release-arming-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-arming' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-arming: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-arming "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-proof; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-proof$/,/# mutation-anchor: rw-release-proof-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-proof' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-proof: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-proof "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-node; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-node$/,/# mutation-anchor: rw-release-node-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-node' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-node: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-node "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-user-path; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-user-path$/,/# mutation-anchor: rw-release-user-path-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-user-path' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-user-path: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-user-path "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-already; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-already$/,/# mutation-anchor: rw-release-already-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-already' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-already: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-already "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-write; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-write$/,/# mutation-anchor: rw-release-write-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-write' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-write: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-write "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-readback; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-readback$/,/# mutation-anchor: rw-release-readback-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-readback' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-readback: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-readback "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted rw-release-call; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: rw-release-call$/,/# mutation-anchor: rw-release-call-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: rw-release-call' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "rw-release-call: sed did not change the file" >&2
            exit 1
        fi
        run_one rw-release-call "$work" test_emmc_rw_release.sh
    fi
    if pf_mut_wanted emmc-mode-env-prod; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-mode-env-prod$/,/# mutation-anchor: emmc-mode-env-prod-end$/c\
    case ${PF_EMMC_BOOT0:-uboot} in\
        uboot|skip) printf '\''%s\n'\'' "${PF_EMMC_BOOT0:-uboot}" ;;\
        *) return 1 ;;\
    esac' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-mode-env-prod' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-mode-env-prod: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-mode-env-prod "$work" test_emmc_prod_env_seams.sh
    fi
    if pf_mut_wanted emmc-mode-packed-path; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-mode-packed-path$/,/# mutation-anchor: emmc-mode-packed-path-end$/c\
    _em_info=${PF_P1:-}/BUILDINFO' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-mode-packed-path' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-mode-packed-path: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-mode-packed-path "$work" test_emmc_prod_env_seams.sh
    fi
    if pf_mut_wanted emmc-mode-packed-case; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-mode-packed-case$/,/# mutation-anchor: emmc-mode-packed-case-end$/c\
        *)' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-mode-packed-case' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-mode-packed-case: sed did not change the file" >&2
            exit 1
        fi
        if cmp -s "$ROOT/image/installer/lib/emmc-write.sh" \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-mode-packed-case: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-mode-packed-case "$work" test_emmc_prod_env_seams.sh
    fi
    if pf_mut_wanted emmc-mode-packed-case-loose; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-mode-packed-case$/,/# mutation-anchor: emmc-mode-packed-case-end$/c\
        */installer/lib)' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-mode-packed-case' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-mode-packed-case-loose: sed did not change the file" >&2
            exit 1
        fi
        if cmp -s "$ROOT/image/installer/lib/emmc-write.sh" \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-mode-packed-case-loose: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-mode-packed-case-loose "$work" test_emmc_prod_env_seams.sh
    fi
    if pf_mut_wanted sd-fw-env-cfg-prod; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: sd-fw-env-cfg-prod$/,/# mutation-anchor: sd-fw-env-cfg-prod-end$/c\
    _cfg=${PF_SD_FW_ENV_CONFIG:-}' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: sd-fw-env-cfg-prod' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "sd-fw-env-cfg-prod: sed did not change the file" >&2
            exit 1
        fi
        run_one sd-fw-env-cfg-prod "$work" test_emmc_prod_env_seams.sh
    fi
    if pf_mut_wanted installer-root-prod; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: installer-root-prod$/,/# mutation-anchor: installer-root-prod-end$/c\
:' \
            "$work/image/installer/pf-firstboot.sh"
        if grep -F -q '# mutation-anchor: installer-root-prod' \
            "$work/image/installer/pf-firstboot.sh"; then
            echo "installer-root-prod: sed did not change the file" >&2
            exit 1
        fi
        run_one installer-root-prod "$work" test_emmc_prod_env_seams.sh
    fi
    if pf_mut_wanted boot-proof-host-default; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: boot-proof-host-default$/,/# mutation-anchor: boot-proof-host-default-end$/c\
        *) ;;' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: boot-proof-host-default' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "boot-proof-host-default: sed did not change the file" >&2
            exit 1
        fi
        run_one boot-proof-host-default "$work" test_emmc_boot_proof.sh
    fi
    if pf_mut_wanted emmc-fail-sentence; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-fail-sentence$/,/# mutation-anchor: emmc-fail-sentence-end$/c\
pf_emmc_fail() {\
    pf_die "$1" "$PF_EMMC_PARTLY" "${2:-install}"\
}' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-fail-sentence "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted emmc-verify-cap-check; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-verify-cap-check$/,/# mutation-anchor: emmc-verify-cap-check-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-verify-cap-check "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted emmc-progress-ui; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-progress-ui$/,/# mutation-anchor: emmc-progress-ui-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one emmc-progress-ui "$work" emmc/test_install_layout.sh
    fi
    if pf_mut_wanted emmc-manuf; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-manuf$/,/# mutation-anchor: emmc-manuf-end$/c\
pf_emmc_manuf_read() { return 1; }' \
            "$work/image/installer/lib/identify.sh"
        run_one emmc-manuf "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted err-subcode-bare; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i 's/pf_emmc_fail E-20.04 "verify cap"/pf_emmc_fail E-20 "verify cap"/g' \
            "$work/image/installer/lib/emmc-write.sh"
        run_one err-subcode-bare "$work" test_err_subcodes.sh
    fi
    if pf_mut_wanted err-qr-title; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: err-qr-title$/,/# mutation-anchor: err-qr-title-end$/c\
    if (dst == NULL || n == 0) {\
        return;\
    }\
    snprintf(dst, n, "%s", PF_INSTALL_URL);' \
            "$work/src/installer/screens_copy.c"
        run_one err-qr-title "$work" test_err_subcodes.sh
    fi
    if pf_mut_wanted err-report-subcode; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: err-report-subcode$/,/# mutation-anchor: err-report-subcode-end$/c\
        printf '\''error=%s\\n'\'' "${_code%%.*}"' \
            "$work/image/installer/lib/report.sh"
        run_one err-report-subcode "$work" emmc/test_install_errors.sh
    fi
    if pf_mut_wanted emmc-boot0-raw-absent; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-boot0-raw-absent$/,/# mutation-anchor: emmc-boot0-raw-absent-end$/c\
    if [ -z "$_has_sha" ] && [ -z "$_has_n" ]; then\
        return 0\
    fi\
    if [ -z "$_has_sha" ] || [ -z "$_has_n" ]; then\
        return 1\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-boot0-raw-absent' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-boot0-raw-absent: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-boot0-raw-absent "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-identity-extcsd; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-identity-extcsd$/,/# mutation-anchor: emmc-identity-extcsd-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-identity-extcsd' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-identity-extcsd: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-identity-extcsd "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-extcsd-after-write; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-extcsd-after-write$/,/# mutation-anchor: emmc-extcsd-after-write-end$/c\
    if true; then' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'pf_emmc_user_area_touched' \
            "$work/image/installer/lib/emmc-write.sh"; then
            # The helper is still defined above the anchor. The guard in
            # pf_emmc_identity_ok is the line this mutant removes.
            if grep -F -q 'if ! pf_emmc_user_area_touched; then' \
                "$work/image/installer/lib/emmc-write.sh"; then
                echo "emmc-extcsd-after-write: sed did not change the file" >&2
                exit 1
            fi
        fi
        run_one emmc-extcsd-after-write "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-identity-marker; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-identity-marker$/,/# mutation-anchor: emmc-identity-marker-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-identity-marker' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-identity-marker: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-identity-marker "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-identity-cid; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-identity-cid$/,/# mutation-anchor: emmc-identity-cid-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-identity-cid' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-identity-cid: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-identity-cid "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-serial-hex; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-serial-hex$/,/# mutation-anchor: emmc-serial-hex-end$/c\
    case $_id_s in *[!0-9]*) return 1 ;; esac' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-serial-hex' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-serial-hex: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-serial-hex "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-extcsd-live; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-extcsd-live$/,/# mutation-anchor: emmc-extcsd-live-end$/c\
    _epath=$(ls -d "$_eroot"/mmc2/"$_ecard" 2>/dev/null | head -1 || true)' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-extcsd-live' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-extcsd-live: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-extcsd-live "$work" emmc/test_install_real_manifest.sh
    fi
    if pf_mut_wanted emmc-stage-publish; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-stage-publish$/,/# mutation-anchor: emmc-stage-publish-end$/c\
    pf_emmc_stage_need mkdir -p "$PF_P1/install"\
    pf_emmc_stage_need rm -f "$PF_P1/install/pfboot.ext4.img" "$PF_P1/install/pfdata.ext4.img"\
    pf_emmc_stage_need cp "$_head" "$PF_P1/install/head16m.img"\
    pf_emmc_stage_need cp "$PF_WORK/boot0.pinned.bin" "$PF_P1/install/boot0.bin"\
    pf_emmc_stage_need cp "$PF_WORK/boot0.pinned.sha256" "$PF_P1/install/boot0.sha256"\
    if ! pf_emmc_boot0_pin_match "$PF_P1/install/boot0.bin" "$PF_P1/install/boot0.sha256"; then\
        pf_emmc_fail E-20.11 "boot0 pin"\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-stage-publish' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-stage-publish: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-stage-publish "$work" emmc/test_install_stage_space.sh
    fi
    if pf_mut_wanted emmc-step-marker; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-step-marker$/,/# mutation-anchor: emmc-step-marker-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-step-marker' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-step-marker: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-step-marker "$work" emmc/test_install_stage_space.sh
    fi
    if pf_mut_wanted emmc-work-restage; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-work-restage$/,/# mutation-anchor: emmc-work-restage-end$/c\
    if ! pf_emmc_step_complete 6; then\
        _md=$(pf_marker_dir)\
        _rn=2\
        while [ "$_rn" -le 6 ]; do\
            rm -f "$_md/install.step${_rn}.started" "$_md/install.step${_rn}.done" || pf_emmc_fail E-21.05 "staged image"\
            _rn=$((_rn + 1))\
        done\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-work-restage' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-work-restage: sed did not change the file" >&2
            exit 1
        fi
        run_one emmc-work-restage "$work" emmc/test_install_resume.sh
    fi
    if pf_mut_wanted emmc-dd-fail-report; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-fail-report$/,/# mutation-anchor: emmc-dd-fail-report-end$/c\
    if [ "$_dd_rc" -ne 0 ]; then\
        rm -f "$_dd_err" "$_dd_err.out"\
        return 1\
    fi' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'dd rc=' "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-fail-report: dd rc log remains" >&2
            exit 1
        fi
        run_one emmc-dd-fail-report "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-zero-bytes; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-zero-bytes$/,/# mutation-anchor: emmc-zero-bytes-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '[ "${PF_EMMC_COPY_BYTES:-}" = 0 ]' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-zero-bytes: zero-byte sentence remains" >&2
            exit 1
        fi
        run_one emmc-zero-bytes "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-prior-write; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-prior-write$/,/# mutation-anchor: emmc-prior-write-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'PF_EMMC_PRIOR_WRITE=1' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-prior-write: earlier-boot note remains" >&2
            exit 1
        fi
        run_one emmc-prior-write "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-stage-safe; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-stage-safe$/,/# mutation-anchor: emmc-stage-safe-end$/c\
    return 0' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '[ "$_tw_en" = 30 ]' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-stage-safe: stage errno check remains" >&2
            exit 1
        fi
        run_one emmc-stage-safe "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-dd-stderr-raw; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-stderr-tokens$/,/# mutation-anchor: emmc-dd-stderr-tokens-end$/c\
        _dd_se=$(cat "$_dd_err")' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'pf_emmc_dd_stderr_tokens "$_dd_err"' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-stderr-raw: token extract remains" >&2
            exit 1
        fi
        run_one emmc-dd-stderr-raw "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-copy-reset; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-copy-reset$/,/# mutation-anchor: emmc-copy-reset-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'clear copy state from an earlier call' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-copy-reset: apply reset remains" >&2
            exit 1
        fi
        run_one emmc-copy-reset "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-dd-ro-sample; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-ro-sample$/,/# mutation-anchor: emmc-dd-ro-sample-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        sed -i '/# mutation-anchor: emmc-dd-ro-sample-after$/,/# mutation-anchor: emmc-dd-ro-sample-after-end$/c\
        :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q '# mutation-anchor: emmc-dd-ro-sample' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-ro-sample: ro capture call remains" >&2
            exit 1
        fi
        run_one emmc-dd-ro-sample "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted ofd-fail-detail; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-fail-detail$/,/# mutation-anchor: ofd-fail-detail-end$/c\
		// # mutation-anchor: ofd-fail-detail\
		fprintf(stderr, "pf-ofd-dd: write failed");\
		if (g_fail_stage == NULL && g_fail_errno != 0 && g_bytes != 0)\
			rc = 1;\
		// # mutation-anchor: ofd-fail-detail-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'stage=%s' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-fail-detail: stage line remains" >&2
            exit 1
        fi
        run_one ofd-fail-detail "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted ofd-path-reason; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-path-reason$/,/# mutation-anchor: ofd-path-reason-end$/c\
			// # mutation-anchor: ofd-path-reason\
			fprintf(stderr,\
				"pf-ofd-dd: write failed stage=%s errno=%d bytes=%llu\\n",\
				g_fail_stage != NULL ? g_fail_stage : "unknown",\
				g_fail_errno, g_bytes);\
			// # mutation-anchor: ofd-path-reason-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'reason=%s' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-path-reason: reason token remains" >&2
            exit 1
        fi
        run_one ofd-path-reason "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-parent-ident; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-parent-ident$/,/# mutation-anchor: ofd-parent-ident-end$/c\
	// # mutation-anchor: ofd-parent-ident\
	if (fstatat(AT_FDCWD, parent, \&pst_path, AT_SYMLINK_NOFOLLOW) != 0 ||\
	    !S_ISDIR(pst_path.st_mode) ||\
	    pst.st_dev != pst_path.st_dev || pst.st_ino != pst_path.st_ino) {\
		close(dfd);\
		if (errno == 0)\
			errno = EXDEV;\
		return -1;\
	}\
	// # mutation-anchor: ofd-parent-ident-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'pfd = openat(AT_FDCWD, parent,' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-parent-ident: open identity remains" >&2
            exit 1
        fi
        run_one ofd-parent-ident "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted emmc-dd-stderr-reason; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-stderr-reason$/,/# mutation-anchor: emmc-dd-stderr-reason-end$/c\
            :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'reason=*)' "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-stderr-reason: reason token remains" >&2
            exit 1
        fi
        run_one emmc-dd-stderr-reason "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted ofd-type-diag; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-type-diag$/,/# mutation-anchor: ofd-type-diag-end$/c\
				// # mutation-anchor: ofd-type-diag\
				fprintf(stderr,\
					"pf-ofd-dd: write failed stage=%s reason=%s errno=%d bytes=%llu\\n",\
					g_fail_stage != NULL ? g_fail_stage : "unknown",\
					g_fail_reason, g_fail_errno, g_bytes);\
				// # mutation-anchor: ofd-type-diag-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'kind=%s' "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-type-diag: kind token remains" >&2
            exit 1
        fi
        run_one ofd-type-diag "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted ofd-type-nofollow; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: ofd-type-nofollow$/,/# mutation-anchor: ofd-type-nofollow-end$/c\
	// # mutation-anchor: ofd-type-nofollow\
	if (fstatat(dfd, leaf, \&lst, 0) != 0)\
		BAIL_PATH("fstatat");\
	// # mutation-anchor: ofd-type-nofollow-end' \
            "$work/image/installer/pf-ofd-dd.c"
        if grep -F -q 'AT_SYMLINK_NOFOLLOW' \
            "$work/image/installer/pf-ofd-dd.c"; then
            echo "ofd-type-nofollow: nofollow remains" >&2
            exit 1
        fi
        run_one ofd-type-nofollow "$work" test_ofd_guards.sh
    fi
    if pf_mut_wanted emmc-dd-stderr-type; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-stderr-type$/,/# mutation-anchor: emmc-dd-stderr-type-end$/c\
            :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'kind=*)' "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-stderr-type: kind token remains" >&2
            exit 1
        fi
        run_one emmc-dd-stderr-type "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted emmc-dd-node-meta; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: emmc-dd-node-meta$/,/# mutation-anchor: emmc-dd-node-meta-end$/c\
    :' \
            "$work/image/installer/lib/emmc-write.sh"
        if grep -F -q 'node meta dashb=' \
            "$work/image/installer/lib/emmc-write.sh"; then
            echo "emmc-dd-node-meta: meta log remains" >&2
            exit 1
        fi
        run_one emmc-dd-node-meta "$work" test_emmc_dd_fail.sh
    fi
    if pf_mut_wanted spl-mmc2-legacy; then
        emmc_mut_ran=$((emmc_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/mutation-anchor: spl-mmc2-legacy/,/mutation-anchor: spl-mmc2-legacy-end/c\
+\tcfg->host_caps = MMC_MODE_8BIT;\
+\tcfg->host_caps |= MMC_MODE_HS_52MHz | MMC_MODE_HS;\
+\tcfg->f_max = 52000000;' \
            "$work/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch"
        if cmp -s "$ROOT/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch" \
            "$work/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch"; then
            echo "spl-mmc2-legacy: patch did not change" >&2
            exit 1
        fi
        if grep -F -q 'mutation-anchor: spl-mmc2-legacy' \
            "$work/image/uboot/pf1007l-v2025.10-no-mmc-hs.patch"; then
            echo "spl-mmc2-legacy: anchor remains" >&2
            exit 1
        fi
        run_one spl-mmc2-legacy "$work" uboot/test_spl_mmc2_legacy.sh
    fi
}

run_fw_load_mutants() {
    fw_mut_ran=0
    if pf_mut_wanted fw-load-mount-flags; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-mount-flags$/,/# mutation-anchor: fw-load-mount-flags-end$/s/-o ro,nosuid,nodev,noexec,noatime //' \
            "$work/image/initramfs/pf-firmware-load.sh"
        run_one fw-load-mount-flags "$work" emmc/test_firmware_load.sh
    fi
    if pf_mut_wanted fw-load-mount-p2; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-mount-p2$/,/# mutation-anchor: fw-load-mount-p2-end$/s/\${_disk}p1/${_disk}p2/' \
            "$work/image/initramfs/pf-firmware-load.sh"
        run_one fw-load-mount-p2 "$work" emmc/test_firmware_load.sh
    fi
    if pf_mut_wanted fw-load-disk-name; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-disk-name$/,/# mutation-anchor: fw-load-disk-name-end$/c\
    :' \
            "$work/image/initramfs/pf-firmware-load.sh"
        run_one fw-load-disk-name "$work" emmc/test_firmware_load.sh
    fi
    if pf_mut_wanted fw-load-umount; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-umount$/,/# mutation-anchor: fw-load-umount-end$/c\
    :' \
            "$work/image/initramfs/pf-firmware-load.sh"
        run_one fw-load-umount "$work" emmc/test_firmware_load.sh
    fi
    if pf_mut_wanted fw-load-error-return; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        # Bare return, not return 1. dash set -e treats return 1 like exit,
        # including inside an || list, so that edit would not keep going.
        sed -i '/# mutation-anchor: fw-load-error-return$/,/# mutation-anchor: fw-load-error-return-end$/c\
    return' \
            "$work/image/initramfs/pf-firmware-load.sh"
        run_one fw-load-error-return "$work" emmc/test_firmware_load.sh
    fi
    if pf_mut_wanted fw-load-init-or-true; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: firmware-load-gate$/,/# mutation-anchor: firmware-load-gate-end$/s/pf-firmware-load.sh; then/pf-firmware-load.sh || true; then/' \
            "$work/image/initramfs/init"
        run_one fw-load-init-or-true "$work" installer/test_init_firmware_gate.sh
    fi
    if pf_mut_wanted fw-load-seam-unset; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-seam-unset$/,/# mutation-anchor: fw-load-seam-unset-end$/c\
:' \
            "$work/image/initramfs/init"
        run_one fw-load-seam-unset "$work" installer/test_init_firmware_gate.sh
    fi
    if pf_mut_wanted fw-load-tmpdir-unset; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-seam-unset$/,/# mutation-anchor: fw-load-seam-unset-end$/s/ TMPDIR//' \
            "$work/image/initramfs/init"
        run_one fw-load-tmpdir-unset "$work" installer/test_init_firmware_gate.sh
    fi
    if pf_mut_wanted init-keep-pf-proc; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: fw-load-seam-unset$/,/# mutation-anchor: fw-load-seam-unset-end$/s/ PF_PROC//' \
            "$work/image/initramfs/init"
        run_one init-keep-pf-proc "$work" installer/test_init_unset_env.sh
    fi
    if pf_mut_wanted init-seam-unset-r7; then
        fw_mut_ran=$((fw_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/^unset PF_INSTALLER_TEST /{
            s/ PF_EMMC_BOOT0//
            s/ PF_SD_FW_ENV_CONFIG//
            s/ PF_INSTALLER_ROOT//
            s/ PF_BUILDINFO//
        }' "$work/image/initramfs/init"
        if grep -F -q 'PF_EMMC_BOOT0' "$work/image/initramfs/init"; then
            echo "init-seam-unset-r7: sed did not change the file" >&2
            exit 1
        fi
        run_one init-seam-unset-r7 "$work" installer/test_init_unset_env.sh
    fi
}

# Selectable in isolation via PF_MUTATION_ONLY. The full suite still runs
# this mutant from the main body below; do not call this in the full path.
run_check_ram_seam_test_only() {
    ram_mut_ran=0
    if pf_mut_wanted check-ram-seam-test-only; then
        ram_mut_ran=$((ram_mut_ran + 1))
        work=$(copy_tree)
        sed -i '/# mutation-anchor: check-ram-seam-test-only$/,/# mutation-anchor: check-ram-seam-test-only-end$/c\
    if [ -n "${PF_MOUNTS_FILE:-}" ] \&\& [ -r "$PF_MOUNTS_FILE" ]; then\
        printf "%s\\n" "$PF_MOUNTS_FILE"\
        return 0\
    fi' \
            "$work/image/installer/lib/check.sh"
        run_one check-ram-seam-test-only "$work" test_check_work_ram.sh
    fi
}

if [ "${PF_MUTATIONS_SOURCE_ONLY:-}" = 1 ]; then
    return 0 2>/dev/null || exit 0
fi

if [ -n "${PF_MUTATION_ONLY:-}" ]; then
    printf '%s\n' 'mutation | failing test name(s) | result'
    run_emmc_mutants
    run_fw_load_mutants
    run_check_ram_seam_test_only
    printf 'installer mutations: %s\n' "$((emmc_mut_ran + fw_mut_ran + ram_mut_ran))"
    exit "$survived"
fi

printf '%s\n' 'mutation | failing test name(s) | result'

work=$(copy_tree)
sed -i '/# mutation-anchor: test-refuse-block$/,/# mutation-anchor: test-refuse-block-end$/c\
pf_refuse_node() { return 0; }' \
    "$work/image/installer/lib/common.sh"
run_one test-refuse-block "$work" test_layout.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: real-compatible$/,/# mutation-anchor: real-compatible-end$/s/return 1/return 0/' \
    "$work/image/installer/lib/identify.sh"
run_one real-compatible "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: emmc-ro-gate$/,/# mutation-anchor: emmc-ro-gate-end$/c\
pf_gate_ro() { return 0; }' \
    "$work/image/installer/lib/identify.sh"
run_one emmc-ro-gate "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: layout-preconditions$/,/# mutation-anchor: layout-preconditions-end$/c\
pf_layout_ok_release() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one layout-preconditions "$work" test_layout.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p124-unchanged$/,/# mutation-anchor: p124-unchanged-end$/c\
pf_mbr_fixed_fields() { printf skip; }' \
    "$work/image/installer/lib/layout.sh"
run_one p124-unchanged "$work" test_mbr_guard.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: marker-sha$/,/# mutation-anchor: marker-sha-end$/c\
pf_marker_verify_backup() { return 0; }\
pf_marker_verify_firmware() { return 0; }\
pf_marker_write() { cat > "$(pf_marker_dir)/$1"; }' \
    "$work/image/installer/lib/markers.sh"
run_one marker-sha "$work" test_resume.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: pass-hash$/,/# mutation-anchor: pass-hash-end$/c\
pf_verify_backup() { return 0; }' \
    "$work/image/installer/lib/verify.sh"
run_one pass-hash "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: space-check$/,/# mutation-anchor: space-check-end$/c\
pf_space_check() { return 0; }' \
    "$work/image/installer/lib/space.sh"
run_one space-check "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: space-free-fallback$/,/# mutation-anchor: space-free-fallback-end$/c\
    PF_BACKUP_FREE=${PF_SD_FREE_BYTES:-$PF_BACKUP_FREE}' \
    "$work/image/installer/lib/space.sh"
run_one space-free-fallback "$work" test_space_hw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: sanitizer-patterns$/,/# mutation-anchor: sanitizer-patterns-end$/c\
pf_sanitize_line() { printf "%s\\n" "$1"; }' \
    "$work/image/installer/lib/sanitize.sh"
run_one sanitizer-patterns "$work" test_sanitize.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: no-wifi-runtime$/,/# mutation-anchor: no-wifi-runtime-end$/c\
pf_wifi_never() { insmod aic8800_fdrv.ko; wpa_supplicant; }' \
    "$work/image/installer/pf-firstboot.sh"
run_one no-wifi "$work" test_no_wifi.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: unknown-hash-continue$/,/# mutation-anchor: unknown-hash-continue-end$/c\
pf_extract() { echo "unknown firmware hash" >&2; exit 1; }' \
    "$work/image/installer/lib/extract.sh"
run_one unknown-hash-continue "$work" test_unknown_hash.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: install-stub-write$/,/# mutation-anchor: install-stub-write-end$/c\
target_apply() { printf written > "${PF_EMMC_DEV:-/tmp/emmc}"; return 0; }' \
    "$work/image/installer/targets/install.sh"
run_one install-stub-write "$work" test_resume.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: sysfs-path$/,/# mutation-anchor: sysfs-path-end$/c\
pf_identify() { PF_SD_DEV=$PF_SD_NODE; PF_EMMC_DEV=$PF_EMMC_NODE; PF_BOOT0_DEV=$PF_BOOT0_NODE; PF_BOOT1_DEV=$PF_BOOT1_NODE; PF_SD_NAME=mmcblk0; PF_EMMC_NAME=mmcblk2; }' \
    "$work/image/installer/lib/identify.sh"
run_one sysfs-path "$work" test_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: real-fwtool-reg$/,/# mutation-anchor: real-fwtool-reg-end$/c\
pf_extract_real_mount() {\
    pf_fwtool mbr "$PF_EMMC_DEV" > "$PF_WORK/mbr.txt" || return 1\
}' \
    "$work/image/installer/lib/extract.sh"
run_one real-fwtool-reg "$work" test_real_extract_fwtool_reg.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-cmd-firstboot$/,/# mutation-anchor: boot-cmd-firstboot-end$/c\
if load ${devtype} ${devnum}:${distro_bootpart} 0x45000000 /firstboot/.present; then\
  if load ${devtype} ${devnum}:${distro_bootpart} 0x45000000 /firstboot/firmware.done; then\
    load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-blindAM.dtb\
    setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_firstboot=auto\
  else\
    load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-installer-ro.dtb\
    setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_firstboot=auto\
  fi\
else\
  load ${devtype} ${devnum}:${distro_bootpart} 0x43000000 /sun8i-a33-pf1007-blindAM.dtb\
  setenv bootargs loglevel=4 rdinit=/init clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=5 pf_bl0=1 pf_stay pf_standalone\
fi' \
    "$work/image/boot/boot.cmd"
run_one boot-cmd-firstboot "$work" test_boot_cmd_firstboot.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: init-firstboot-token$/,/# mutation-anchor: init-firstboot-token-end$/c\
pf_cmdline_has_firstboot() { printf "%s\\n" "$1" | grep -q pf_firstboot=; }' \
    "$work/image/installer/lib/cmdline.sh"
run_one init-firstboot-token "$work" test_init_firstboot_token.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: refuse-prod-whitelist$/,/# mutation-anchor: refuse-prod-whitelist-end$/c\
    :' \
    "$work/image/installer/lib/common.sh"
run_one refuse-prod-whitelist "$work" test_layout.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: backup-never-upload$/,/# mutation-anchor: backup-never-upload-end$/c\
        :' \
    "$work/image/installer/lib/report.sh"
run_one backup-never-upload "$work" test_issue_form.sh

work=$(copy_tree)
sed -i 's/PF_LABEL_ID_LE=7100f150/PF_LABEL_ID_LE=71f10050/' \
    "$work/image/installer/lib/mbr-layout.env"
run_one label-id "$work" test_layout_mbr_match.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-resume-no-mkfs$/,/# mutation-anchor: p3-resume-no-mkfs-end$/c\
            if [ ! -d "${PF_P3:-/backup}" ]; then\
                pf_mkfs_p3\
            fi\
            mkdir -p "${PF_P3:-/backup}"\
            if ! pf_is_test; then\
                mkdir -p /backup\
                mount -o rw "${PF_SD_DEV}p3" /backup 2>/dev/null || true\
                PF_P3=/backup\
                export PF_P3\
            fi' \
    "$work/image/installer/lib/layout.sh"
run_one p3-resume-no-mkfs "$work" test_p3_resume.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-block-backup$/,/# mutation-anchor: boot-block-backup-end$/c\
pf_readable_backup_src() { [ -f "$1" ]; }' \
    "$work/image/installer/lib/backup.sh"
run_one boot-block-backup "$work" test_boot_block_backup.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: exit-trap$/,/# mutation-anchor: exit-trap-end$/c\
# trap removed' \
    "$work/image/installer/pf-firstboot.sh"
run_one exit-trap "$work" test_exit_trap.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: emmc-target-allowlist$/,/# mutation-anchor: emmc-target-allowlist-end$/c\
PF_TARGET_NAME=${PF_EMMC_TARGET:-install}\
if [ -f "$PF_TGT/${PF_TARGET_NAME}.sh" ]; then\
    . "$PF_TGT/${PF_TARGET_NAME}.sh"\
else\
    . "$PF_TGT/install.sh"\
fi' \
    "$work/image/installer/pf-firstboot.sh"
run_one emmc-target-allowlist "$work" test_emmc_target.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: dd-ro-numeric$/,/# mutation-anchor: dd-ro-numeric-end$/c\
    :' \
    "$work/image/installer/lib/extract.sh"
run_one dd-ro-numeric "$work" test_dd_ro.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-from-backup$/,/# mutation-anchor: extract-from-backup-end$/c\
    pf_extract_real_mount "$_dest"' \
    "$work/image/installer/lib/extract.sh"
run_one extract-from-backup "$work" test_extract_from_backup.sh

work=$(copy_tree)
# r3 feed: open, write k, close. The budget test must reject it.
sed -i '/# mutation-anchor: wdt-feed-held$/,/# mutation-anchor: wdt-feed-held-end$/c\
pf_wdt_feed() { printf k > "${PF_WATCHDOG:-/dev/watchdog}"; }' \
    "$work/image/installer/lib/wdt.sh"
run_one wdt-feed-held "$work" test_wdt_budget.sh

work=$(copy_tree)
# Ignore required p1/p2 mount errors and publish RAM paths anyway.
sed -i '/# mutation-anchor: required-mount$/,/# mutation-anchor: required-mount-end$/c\
        mkdir -p /boot /data\
        pf_mount_logged p1-mount "${PF_SD_DEV}p1" /boot -o rw || true\
        pf_mount_logged p2-mount "${PF_SD_DEV}p2" /data -o rw || true\
        PF_P1=/boot\
        PF_P2=/data\
        PF_FIRMWARE_DEST=/boot/firmware\
        PF_LOG=/data/log/firstboot.log\
        PF_SCREEN=/tmp/pf-screen.txt\
        mkdir -p /data/log /boot/firstboot\
        export PF_P1 PF_P2 PF_FIRMWARE_DEST PF_LOG PF_SCREEN' \
    "$work/image/installer/lib/identify.sh"
run_one required-mount "$work" test_mount_required.sh

work=$(copy_tree)
# Old unbounded copy: no driver allowlist and no redaction.
sed -i '/# mutation-anchor: dmesg-select$/,/# mutation-anchor: dmesg-select-end$/c\
pf_dmesg_select() { cat; }\
pf_dmesg_emit() {\
    if [ -n "${PF_DMESG:-}" ] && [ -f "$PF_DMESG" ]; then\
        cat "$PF_DMESG"\
        return 0\
    fi\
    if command -v dmesg >/dev/null 2>&1; then\
        dmesg 2>/dev/null || true\
    fi\
}' \
    "$work/image/installer/lib/sanitize.sh"
run_one dmesg-select "$work" test_diag_channels.sh

work=$(copy_tree)
# Pass bytes through unchanged so shell read sees them before normalization.
sed -i '/# mutation-anchor: diag-byte-norm$/,/# mutation-anchor: diag-byte-norm-end$/c\
pf_norm_stream() { cat; }' \
    "$work/image/installer/lib/sanitize.sh"
run_one diag-byte-norm "$work" test_diag_channels.sh

work=$(copy_tree)
# Previous quote mask: no escapes, no unterminated values, no mixed closers.
sed -i '/# mutation-anchor: diag-quote-mask$/,/# mutation-anchor: diag-quote-mask-end$/c\
pf_mask_quoted() { sed -r -e '\''s/([[:alnum:]_.-]+)[[:space:]]*[=:][[:space:]]*"[^"]*"/\\1=[quoted]/g'\'' -e "s/([[:alnum:]_.-]+)[[:space:]]*[=:][[:space:]]*'\''[^'\'']*'\''/\\1=[quoted]/g"; }' \
    "$work/image/installer/lib/sanitize.sh"
run_one diag-quote-mask "$work" test_diag_channels.sh

work=$(copy_tree)
# Raw readlink of ../.. does not name the controller.
sed -i '/# mutation-anchor: sysfs-canon$/,/# mutation-anchor: sysfs-canon-end$/c\
pf_sysfs_target() { readlink "$1" 2>/dev/null || true; }' \
    "$work/image/installer/lib/common.sh"
run_one sysfs-canon "$work" test_sysfs_canon.sh

work=$(copy_tree)
# Skip the early SD p4 mount. The failure report stays off the card.
sed -i '/# mutation-anchor: report-first$/,/# mutation-anchor: report-first-end$/c\
    :' \
    "$work/image/installer/lib/identify.sh"
run_one report-first "$work" test_report_persist.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: report-why$/,/# mutation-anchor: report-why-end$/c\
        :' \
    "$work/image/installer/lib/report.sh"
run_one report-why "$work" emmc/test_install_errors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: trace-mirror-bound$/,/# mutation-anchor: trace-mirror-bound-end$/c\
pf_trace_mirror_one() {\
    _nb=$1\
    _path=$2\
    [ -n "$_path" ] || return 0\
    if [ -x "${PF_TRACE_MIRROR_HOOK:-}" ]; then\
        printf '\''%s\\n'\'' "$_tm" | "$PF_TRACE_MIRROR_HOOK" "$_path" >/dev/null 2>\&1 || true\
        return 0\
    fi\
    [ -x "$_nb" ] || return 0\
    printf '\''%s\\n'\'' "$_tm" | "$_nb" --nbwrite "$_path" >/dev/null 2>\&1 || true\
}' \
    "$work/image/installer/lib/trace.sh"
run_one trace-mirror-bound "$work" test_trace.sh

work=$(copy_tree)
# Blank sizes and a blank dmesg section.
sed -i '/# mutation-anchor: report-fields$/,/# mutation-anchor: report-fields-end$/c\
        printf '\''emmc_size=%s\n'\'' "${PF_EMMC_BYTES:-}"\
        printf '\''emmc_name=%s\n'\'' "${PF_EMMC_MANUF:-unknown}"\
        printf '\''sd_size=%s\n'\'' "${PF_SD_BYTES:-}"\
        if [ -f "$PF_WORK/fw-check.out" ]; then\
            printf '\''firmware:\n'\''\
            cat "$PF_WORK/fw-check.out"\
        fi\
        printf '\''firmware_status=%s\n'\'' "${PF_FW_STATUS:-}"\
        if [ -n "${PF_LOG:-}" ] && [ -f "$PF_LOG" ]; then\
            printf '\''log:\n'\''\
            cat "$PF_LOG"\
        fi\
        printf '\''dmesg:\n'\''\
        if command -v pf_dmesg_emit >/dev/null 2>&1; then\
            pf_dmesg_emit || true\
        fi' \
    "$work/image/installer/lib/report.sh"
run_one report-fields "$work" test_diag_mmc_shape.sh

work=$(copy_tree)
# Every normalized line spends the 160, so early noise hides mmc lines.
sed -i '/# mutation-anchor: diag-scan-budget$/,/# mutation-anchor: diag-scan-budget-end$/c\
pf_dmesg_filter() {\
    _scan=0\
    _keep=0\
    while IFS= read -r _line || [ -n "$_line" ]; do\
        _scan=$((_scan + 1))\
        if [ "$_scan" -gt 160 ]; then\
            break\
        fi\
        if [ "${#_line}" -gt 240 ]; then\
            _line=$(printf '\''%s'\'' "$_line" | head -c 240)\
        fi\
        if pf_dmesg_line_allowed "$_line"; then\
            pf_sanitize_line "$_line"\
            _keep=$((_keep + 1))\
            if [ "$_keep" -ge 32 ]; then\
                break\
            fi\
        fi\
    done\
}' \
    "$work/image/installer/lib/sanitize.sh"
run_one diag-scan-budget "$work" test_diag_mmc_shape.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: diag-addr-mask$/,/# mutation-anchor: diag-addr-mask-end$/c\
        :' \
    "$work/image/installer/lib/sanitize.sh"
run_one diag-addr-mask "$work" test_diag_mmc_shape.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: layout-config$/,/# mutation-anchor: layout-config-end$/c\
pf_layout_require_config() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one layout-config "$work" test_layout_config.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: disk-bytes$/,/# mutation-anchor: disk-bytes-end$/c\
    PF_EMMC_BYTES=$(wc -c < "$PF_EMMC_DEV" | tr -d '\'' '\'')\
    PF_SD_BYTES=$(wc -c < "$PF_SD_DEV" | tr -d '\'' '\'')\
    export PF_EMMC_BYTES PF_SD_BYTES' \
    "$work/image/installer/pf-firstboot.sh"
run_one disk-bytes "$work" test_disk_bytes.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: block-bytes-meta$/,/# mutation-anchor: block-bytes-meta-end$/c\
pf_block_bytes_meta() { wc -c < "$2"; }' \
    "$work/image/installer/lib/common.sh"
run_one block-bytes-meta "$work" test_disk_bytes.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: layout-env-cpio$/,/# mutation-anchor: layout-env-cpio-end$/c\
image_assert_layout_env_cpio() { return 0; }' \
    "$work/image/gates.sh"
run_one layout-env-cpio "$work" test_layout_env_cpio.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: pack-layout-env$/,/# mutation-anchor: pack-layout-env-end$/c\
    :' \
    "$work/image/initramfs/pack.sh"
run_one pack-layout-env "$work" test_layout_env_cpio.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: pid1-reboot-trap$/,/# mutation-anchor: pid1-reboot-trap-end$/d' \
    "$work/image/initramfs/gen.sh"
run_one pid1-reboot-trap "$work" test_dev_reboot.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: dev-reboot-rewrite$/,/# mutation-anchor: dev-reboot-rewrite-end$/c\
    :' \
    "$work/image/initramfs/gen.sh"
run_one dev-reboot-rewrite "$work" test_dev_reboot.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mount-timing$/,/# mutation-anchor: mount-timing-end$/c\
    if [ -e "$_spec" ]; then\
        pf_id_log "$_tag" node=present\
    else\
        pf_id_log "$_tag" node=missing\
    fi\
    _rc=0\
    _err=$(timeout 20 mount "$@" "$_spec" "$_ml_mp" 2>&1) || _rc=$?' \
    "$work/image/installer/lib/identify.sh"
run_one mount-timing "$work" test_mount_timing.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: resolve-elapsed$/,/# mutation-anchor: resolve-elapsed-end$/c\
pf_resolve_elapsed_note() { _elog=; }' \
    "$work/image/installer/lib/identify.sh"
run_one resolve-elapsed "$work" test_mount_timing.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: sd-sectors-derive$/,/# mutation-anchor: sd-sectors-derive-end$/c\
pf_sd_sectors() { printf "%s\\n" "${PF_SD_SECTORS:?}"; }' \
    "$work/image/installer/lib/layout.sh"
run_one sd-sectors-derive "$work" test_sd_sectors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: addp3-call$/,/# mutation-anchor: addp3-call-end$/c\
pf_add_p3_kernel() { blockdev --rereadpt "$PF_SD_DEV" 2>/dev/null || true; return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one addp3-call "$work" test_p3_node.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-node-wait$/,/# mutation-anchor: p3-node-wait-end$/c\
pf_wait_p3_node() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one p3-node-wait "$work" test_p3_node.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-node-mknod$/,/# mutation-anchor: p3-node-mknod-end$/c\
pf_mknod_p3_from_sysfs() { _root=$(pf_dev_root); : > "$_root/${1}p3"; return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one p3-node-mknod "$work" test_p3_node.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-node-e17$/,/# mutation-anchor: p3-node-e17-end$/c\
pf_ensure_p3_node() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one p3-node-e17 "$work" test_p3_node.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-resume-empty-mkfs$/,/# mutation-anchor: p3-resume-empty-mkfs-end$/c\
            :' \
    "$work/image/installer/lib/layout.sh"
run_one p3-resume-empty-mkfs "$work" test_p3_resume.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: addp3-cpio$/,/# mutation-anchor: addp3-cpio-end$/c\
image_assert_addp3_cpio() { return 0; }' \
    "$work/image/gates.sh"
run_one addp3-cpio "$work" test_addp3_cpio.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: pack-addp3$/,/# mutation-anchor: pack-addp3-end$/c\
    :' \
    "$work/image/initramfs/pack.sh"
run_one pack-addp3 "$work" test_addp3_cpio.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: debugfs-cpio$/,/# mutation-anchor: debugfs-cpio-end$/c\
image_assert_debugfs_cpio() { return 0; }' \
    "$work/image/gates.sh"
run_one debugfs-cpio "$work" test_debugfs_cpio.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: pack-debugfs$/,/# mutation-anchor: pack-debugfs-end$/c\
    :' \
    "$work/image/initramfs/pack.sh"
run_one pack-debugfs "$work" test_debugfs_cpio.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-work-img$/,/# mutation-anchor: extract-work-img-end$/c\
                gzip -dc "$_src" > "$_work_img"\
                pf_extract_from_image "$_work_img" "$_dest"\
                if [ "$_work_img" = "$PF_P3/emmc-user.img" ]; then\
                    rm -f "$_work_img"\
                fi' \
    "$work/image/installer/lib/extract.sh"
run_one extract-work-img "$work" test_extract_cleanup.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mbr-guard-crumb$/,/# mutation-anchor: mbr-guard-crumb-end$/c\
    :' \
    "$work/image/installer/lib/layout.sh"
run_one mbr-guard-crumb "$work" test_sd_sectors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mbr-p3-exact$/,/# mutation-anchor: mbr-p3-exact-end$/c\
pf_p3_entry_exact() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one mbr-p3-exact "$work" test_mbr_guard.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-geometry$/,/# mutation-anchor: p3-geometry-end$/c\
    :' \
    "$work/image/installer/lib/layout.sh"
run_one p3-geometry "$work" test_mbr_guard.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-write-crumb$/,/# mutation-anchor: p3-write-crumb-end$/c\
    :' \
    "$work/image/installer/lib/layout.sh"
run_one p3-write-crumb "$work" test_sd_sectors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mkfs-crumb$/,/# mutation-anchor: mkfs-crumb-end$/c\
    :' \
    "$work/image/installer/lib/layout.sh"
run_one mkfs-crumb "$work" test_sd_sectors.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mkfs-argv$/,/# mutation-anchor: mkfs-argv-end$/c\
    printf '\''%s\\n'\'' -t ext4 -F -b 4096 -L PFBACKUP' \
    "$work/image/installer/lib/layout.sh"
run_one mkfs-argv "$work" test_mkfs_format.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mkfs-e18$/,/# mutation-anchor: mkfs-e18-end$/c\
    pf_die E-07 "SD write error or card full" "the backup partition could not be formatted"' \
    "$work/image/installer/lib/layout.sh"
run_one mkfs-e18 "$work" test_mkfs_format.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mkfs-magic$/,/# mutation-anchor: mkfs-magic-end$/c\
pf_backup_magic_ok() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one mkfs-magic "$work" test_mkfs_format.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mkfs-label$/,/# mutation-anchor: mkfs-label-end$/c\
pf_backup_label_ok() { return 0; }' \
    "$work/image/installer/lib/layout.sh"
run_one mkfs-label "$work" test_mkfs_format.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: p3-mount-ext2$/,/# mutation-anchor: p3-mount-ext2-end$/c\
    if ! mount -o rw "${PF_SD_DEV}p3" "$_mp"; then\
        pf_die E-07 "SD write error or card full" "the backup partition could not be mounted"\
    fi' \
    "$work/image/installer/lib/layout.sh"
run_one p3-mount-ext2 "$work" test_p3_resume_hw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: report-prep-crumb$/,/# mutation-anchor: report-prep-crumb-end$/c\
    :' \
    "$work/image/installer/lib/identify.sh"
run_one report-prep-crumb "$work" test_mount_timing.sh

work=$(copy_tree)
sed -i 's/realpath(path, link) == NULL/readlink(path, link, sizeof(link) - 1) < 0/' "$work/tools/fw/addp3.c"
run_one addp3-realpath "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-pno/,/mutation-anchor: addp3-pno-end/c\
    part.pno = 1;' \
    "$work/tools/fw/addp3.c"
run_one addp3-pno "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-whole-disk/,/mutation-anchor: addp3-whole-disk-end/c\
    (void)base; return 1;' \
    "$work/tools/fw/addp3.c"
run_one addp3-whole-disk "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-type-sd/,/mutation-anchor: addp3-type-sd-end/c\
    ;' \
    "$work/tools/fw/addp3.c"
run_one addp3-type-sd "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-ctl-sd/,/mutation-anchor: addp3-ctl-sd-end/c\
    return 1;' \
    "$work/tools/fw/addp3.c"
run_one addp3-ctl-sd "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-ctl-emmc/,/mutation-anchor: addp3-ctl-emmc-end/c\
    ;' \
    "$work/tools/fw/addp3.c"
run_one addp3-ctl-emmc "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-dt/,/mutation-anchor: addp3-dt-end/c\
    return 1;' \
    "$work/tools/fw/addp3.c"
run_one addp3-dt "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-blk/,/mutation-anchor: addp3-blk-end/c\
    ;' \
    "$work/tools/fw/addp3.c"
run_one addp3-blk "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-mbr-type/,/mutation-anchor: addp3-mbr-type-end/c\
    ;' \
    "$work/tools/fw/addp3.c"
run_one addp3-mbr-type "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-mbr-start/,/mutation-anchor: addp3-mbr-start-end/c\
    ;' \
    "$work/tools/fw/addp3.c"
run_one addp3-mbr-start "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-ioctl-add/,/mutation-anchor: addp3-ioctl-add-end/c\
    arg.op = 2;' \
    "$work/tools/fw/addp3.c"
run_one addp3-ioctl-add "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-resolve-match/,/mutation-anchor: addp3-resolve-match-end/c\
    ;' \
    "$work/tools/fw/addp3.c"
run_one addp3-resolve-match "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/mutation-anchor: addp3-resolve-one/,/mutation-anchor: addp3-resolve-one-end/c\
    if (hits == 0) { return -1; }' \
    "$work/tools/fw/addp3.c"
run_one addp3-resolve-one "$work" test_addp3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: emmc-egon-block$/,/# mutation-anchor: emmc-egon-block-end$/c\
pf_emmc_has_egon() {\
    _img=$1\
    if [ ! -f "$_img" ]; then\
        return 1\
    fi\
    _magic=$(dd if="$_img" bs=1 skip=4 count=8 2>/dev/null || true)\
    if [ "$_magic" = "eGON.BT0" ]; then\
        return 0\
    fi\
    _magic=$(dd if="$_img" bs=1 skip=8196 count=8 2>/dev/null || true)\
    if [ "$_magic" = "eGON.BT0" ]; then\
        return 0\
    fi\
    return 1\
}' \
    "$work/image/installer/lib/identify.sh"
run_one emmc-egon-block "$work" test_emmc_stock_block.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: emmc-mbr-exact$/,/# mutation-anchor: emmc-mbr-exact-end$/c\
    _mbr=$(dd if="$PF_EMMC_DEV" bs=1 skip=510 count=2 2>/dev/null | od -An -tx1)\
    case "$_mbr" in\
        *55*aa*|*55*AA*) ;;\
        *) return 1 ;;\
    esac' \
    "$work/image/installer/lib/identify.sh"
run_one emmc-mbr-exact "$work" test_emmc_stock_block.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: backup-src-block-gate$/,/# mutation-anchor: backup-src-block-gate-end$/c\
        return 1' \
    "$work/image/installer/lib/backup.sh"
run_one backup-src-block-gate "$work" test_block_whitelist.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: refuse-block-seam$/,/# mutation-anchor: refuse-block-seam-end$/c\
                    return 0' \
    "$work/image/installer/lib/common.sh"
run_one refuse-block-seam "$work" test_block_whitelist.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: consent-backup-id$/,/# mutation-anchor: consent-backup-id-end$/c\
    _sha=$(awk '\''NR==1 { print $1 }'\'' "$PF_P3/MANIFEST.txt")\
    _raw=$(awk -F= '\''$1=="raw_bytes" { print $2; exit }'\'' "$PF_P3/MANIFEST.txt")\
    _gz=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d '\'' '\'')\
    set -- --consent --sha "$_sha" --size "$_raw" --fw "$_fw" --question "$_q" --risk "$_r"\
    if [ -n "$_gz" ]; then\
        set -- "$@" --gz-size "$_gz"\
    fi' \
    "$work/image/installer/pf-firstboot.sh"
run_one consent-gz-id "$work" test_consent_backup_id.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: consent-backup-id$/,/# mutation-anchor: consent-backup-id-end$/c\
    _sha=$(awk -F= '\''$1=="raw_sha256" { print $2; exit }'\'' "$PF_P3/MANIFEST.txt")\
    _raw=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d '\'' '\'')\
    set -- --consent --sha "$_sha" --size "$_raw" --fw "$_fw" --question "$_q" --risk "$_r"' \
    "$work/image/installer/pf-firstboot.sh"
run_one consent-gz-size "$work" test_consent_backup_id.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: manifest-bytes-len$/,/# mutation-anchor: manifest-bytes-len-end$/c\
    :' \
    "$work/image/installer/lib/verify.sh"
run_one manifest-bytes-len "$work" test_manifest_raw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: manifest-bytes-max$/,/# mutation-anchor: manifest-bytes-max-end$/s/<=/</' \
    "$work/image/installer/lib/verify.sh"
run_one manifest-bytes-lt "$work" test_manifest_raw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: manifest-bytes-max$/,/# mutation-anchor: manifest-bytes-max-end$/c\
    :' \
    "$work/image/installer/lib/verify.sh"
run_one manifest-bytes-nocmp "$work" test_manifest_raw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: manifest-raw-pair$/,/# mutation-anchor: manifest-raw-pair-end$/s/&&/||/' \
    "$work/image/installer/lib/verify.sh"
run_one manifest-raw-pair "$work" test_manifest_raw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: manifest-no-lone-bytes$/,/# mutation-anchor: manifest-no-lone-bytes-end$/c\
    if pf_manifest_bytes_ok "$_ml_bytes"; then\
        printf '\''raw_bytes=%s\n'\'' "$_ml_bytes"\
    fi' \
    "$work/image/installer/lib/verify.sh"
run_one manifest-no-lone-bytes "$work" test_manifest_raw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: manifest-sysfs-fallback$/,/# mutation-anchor: manifest-sysfs-fallback-end$/c\
        if pf_manifest_sha_ok "$_wm_sha" && ! pf_manifest_bytes_ok "$_wm_bytes"; then\
            _wm_bytes=${PF_EMMC_BYTES:-}\
        fi' \
    "$work/image/installer/lib/verify.sh"
run_one manifest-sysfs-fallback "$work" test_manifest_raw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: size-ok$/,/# mutation-anchor: size-ok-end$/c\
    (void)0;' \
    "$work/src/installer/screens.c"
run_one size-ok "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: confirm-lock-removed$/,/# mutation-anchor: confirm-lock-removed-end$/c\
    g_unlocked = 1;' \
    "$work/src/installer/screens.c"
run_one confirm-lock-removed "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: yes-click-ignores-armed$/,/# mutation-anchor: yes-click-ignores-armed-end$/c\
    ;' \
    "$work/src/installer/screens.c"
run_one yes-click-ignores-armed "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: yes-press-always-arms$/,/# mutation-anchor: yes-press-always-arms-end$/c\
    g_yes_armed = 1;' \
    "$work/src/installer/screens.c"
run_one yes-press-always-arms "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: unlock-never$/,/# mutation-anchor: unlock-never-end$/c\
    ;' \
    "$work/src/installer/screens.c"
run_one unlock-never "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: confirm-lock-ms$/,/# mutation-anchor: confirm-lock-ms-end$/s/PF_CONFIRM_LOCK_MS/999/' \
    "$work/src/installer/screens.c"
run_one lock-ms-short "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: confirm-lock-ms$/,/# mutation-anchor: confirm-lock-ms-end$/s/PF_CONFIRM_LOCK_MS/1001/' \
    "$work/src/installer/screens.c"
run_one lock-ms-long "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: armed-not-cleared$/,/# mutation-anchor: armed-not-cleared-end$/c\
    ;' \
    "$work/src/installer/screens.c"
run_one armed-not-cleared "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: draw-confirm-armed-reset$/,/# mutation-anchor: draw-confirm-armed-reset-end$/c\
    ;' \
    "$work/src/installer/screens.c"
run_one draw-confirm-armed-not-reset "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: drop-queued-input-empty$/,/# mutation-anchor: drop-queued-input-empty-end$/c\
    (void)0;' \
    "$work/src/installer/screens.c"
run_one drop-queued-input-empty "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: click-armed-not-reset$/,/# mutation-anchor: click-armed-not-reset-end$/c\
    ;' \
    "$work/src/installer/screens.c"
run_one click-armed-not-reset "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: arm-guard-500$/,/# mutation-anchor: arm-guard-500-end$/c\
    g_click_armed = 1;' \
    "$work/src/installer/screens.c"
run_one arm-guard-500 "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: arm-guard-500$/,/# mutation-anchor: arm-guard-500-end$/s/>= 500/>= 499/' \
    "$work/src/installer/screens.c"
run_one arm-guard-499 "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: arm-guard-500$/,/# mutation-anchor: arm-guard-500-end$/s/>= 500/>= 501/' \
    "$work/src/installer/screens.c"
run_one arm-guard-501 "$work" test_confirm_lock.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: view-load-press-clear$/,/# mutation-anchor: view-load-press-clear-end$/c\
    ;' \
    "$work/src/installer/screens.c"
run_one view-load-press-clear "$work" test_confirm_lock.sh



work=$(copy_tree)
sed -i '/# mutation-anchor: extract-prefix-limit$/,/# mutation-anchor: extract-prefix-limit-end$/c\
                gzip -dc "$_src" > "$_work_img"' \
    "$work/image/installer/lib/extract.sh"
run_one extract-prefix-limit "$work" test_extract_prefix.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-prefix-size$/,/# mutation-anchor: extract-prefix-size-end$/c\
                :' \
    "$work/image/installer/lib/extract.sh"
run_one extract-prefix-size "$work" test_extract_prefix.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-prefix-space$/,/# mutation-anchor: extract-prefix-space-end$/c\
                :' \
    "$work/image/installer/lib/extract.sh"
run_one extract-prefix-space "$work" test_extract_prefix.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-raw-bytes$/,/# mutation-anchor: extract-raw-bytes-end$/c\
    printf "%s\\n" "$_erb"; return 0' \
    "$work/image/installer/lib/extract.sh"
run_one extract-raw-bytes "$work" test_extract_prefix.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: progress-ready-first$/,/# mutation-anchor: progress-ready-first-end$/c\
    :' \
    "$work/image/installer/pf-firstboot.sh"
run_one progress-ready-first "$work" test_progress_ui.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: gz-mtime-check$/,/# mutation-anchor: gz-mtime-check-end$/c\
                        _gz_fast=1' \
    "$work/image/installer/lib/markers.sh"
run_one gz-mtime-check "$work" test_gz_hash_skip.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: gz-size-check$/,/# mutation-anchor: gz-size-check-end$/c\
        :' \
    "$work/image/installer/lib/markers.sh"
run_one gz-size-check "$work" test_gz_hash_skip.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: gz-bytes-validate$/,/# mutation-anchor: gz-bytes-validate-end$/c\
    :' \
    "$work/image/installer/lib/verify.sh"
run_one gz-bytes-validate "$work" test_gz_hash_skip.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: gz-verify-fail$/,/# mutation-anchor: gz-verify-fail-end$/c\
            :' \
    "$work/image/installer/lib/markers.sh"
run_one gz-verify-fail "$work" test_gz_hash_skip.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: gz-force-rehash$/,/# mutation-anchor: gz-force-rehash-end$/c\
            :' \
    "$work/image/installer/lib/markers.sh"
run_one gz-force-rehash "$work" test_gz_hash_skip.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: verify-single-read$/,/# mutation-anchor: verify-single-read-end$/c\
    sha256sum "$_gz" > "$PF_WORK/gz.second"\
    gzip -dc "$_gz" | pf_streamstat -s "$PF_WORK/zcat.stat" -o /dev/null' \
    "$work/image/installer/lib/verify.sh"
run_one verify-single-read "$work" test_space_hw.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: gz-manifest-var$/,/# mutation-anchor: gz-manifest-var-end$/c\
        _ml_h=${PF_PASS1_SHA:-}\
        _ml_s=${PF_GZ_BYTES:-}' \
    "$work/image/installer/lib/verify.sh"
run_one gz-manifest-var "$work" test_gz_hash_skip.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: mkfs-inodes$/,/# mutation-anchor: mkfs-inodes-end$/c\
    :' \
    "$work/image/installer/lib/layout.sh"
run_one mkfs-inodes "$work" test_mkfs_format.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-arm-guard-log$/,/mutation-anchor: ui-arm-guard-log-end$/c\
        /* arm guard log removed */' \
    "$work/src/installer/ui_log.c"
run_one ui-arm-guard-log "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-locked-log$/,/mutation-anchor: ui-locked-log-end$/c\
        /* locked click log removed */' \
    "$work/src/installer/ui_log.c"
run_one ui-locked-log "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-log-path$/,/mutation-anchor: ui-log-path-end$/c\
    path = "/dev/kmsg";\
    (void)envname;' \
    "$work/src/installer/ui_log.c"
run_one ui-log-path "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-append$/,/# mutation-anchor: boot-log-append-end$/c\
    if ! cp "$_st_spool" "$_st_dest.tmp" 2>/dev/null; then\
        return 1\
    fi' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-append "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-sep$/,/# mutation-anchor: boot-log-sep-end$/c\
        : > "$_bp_sep"' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-sep "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-counter$/,/# mutation-anchor: boot-log-counter-end$/c\
        _bp_n=1' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-counter "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-rotate$/,/# mutation-anchor: boot-log-rotate-end$/c\
        :' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-rotate "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-rotate-two$/,/# mutation-anchor: boot-log-rotate-two-end$/c\
        cp "$_rdest.1" "$_rdest.2"' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-rotate-two "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-rotate-none$/,/# mutation-anchor: boot-log-rotate-none-end$/c\
        rm -f "$_rdest.1"' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-rotate-none "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: boot-log-cap$/,/# mutation-anchor: boot-log-cap-end$/c\
pf_trace_over_cap() { return 1; }' \
    "$work/image/installer/lib/trace.sh"
run_one boot-log-cap "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: claim-this-boot$/,/# mutation-anchor: claim-this-boot-end$/c\
    grep -q "step=firstboot-complete result=ok" "$PF_P4/pf-boot.log"' \
    "$work/image/installer/lib/trace.sh"
run_one claim-this-boot "$work" test_boot_log_append.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-sys-end$/,/# mutation-anchor: extract-sys-end-end$/c\
    :' \
    "$work/image/installer/lib/extract.sh"
run_one extract-sys-end "$work" test_extract_prefix.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: extract-nonzero$/,/# mutation-anchor: extract-nonzero-end$/c\
    :' \
    "$work/image/installer/lib/extract.sh"
run_one extract-nonzero "$work" test_extract_prefix.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-log-cap$/,/mutation-anchor: ui-log-cap-end$/c\
    ;' \
    "$work/src/installer/ui_log.c"
run_one ui-log-cap "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-log-ratelimit$/,/mutation-anchor: ui-log-ratelimit-end$/c\
    ;' \
    "$work/src/installer/ui_log.c"
run_one ui-log-ratelimit "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-log-fsync$/,/mutation-anchor: ui-log-fsync-end$/c\
    if (fd >= 0) {\
        fsync(fd);\
    }' \
    "$work/src/installer/ui_log.c"
run_one ui-log-fsync "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/mutation-anchor: ui-log-nofollow$/,/mutation-anchor: ui-log-nofollow-end$/c\
    extra = 0;\
    need_reg = 0;' \
    "$work/src/installer/ui_log.c"
run_one ui-log-nofollow "$work" test_ui_event_log.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: emmc-write-tripwire$/,/# mutation-anchor: emmc-write-tripwire-end$/c\
pf_emmc_write_tripwire_never() {\
    dd if=/dev/zero of="$PF_EMMC_DEV"\
}' \
    "$work/image/installer/lib/common.sh"
run_one emmc-write-tripwire "$work" test_emmc_write_tripwire.sh

work=$(copy_tree)
sed -i '/mutation-anchor: frame-no-env$/,/mutation-anchor: frame-no-env-end$/c\
            env_dec = getenv("PF_INSTALLER_DECISION");\
            if (env_dec != NULL && env_dec[0] != 0) {\
                printf("DECISION %s\\n", env_dec);\
                return 0;\
            }' \
    "$work/src/installer/main.c"
run_one frame-no-env "$work" test_frame_no_env_seams.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: preflight-sha$/,/# mutation-anchor: preflight-sha-end$/c\
    :' \
    "$work/image/installer/targets/install.sh"
run_one preflight-sha "$work" test_install_preflight.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: preflight-bytes$/,/# mutation-anchor: preflight-bytes-end$/c\
    :' \
    "$work/image/installer/targets/install.sh"
run_one preflight-bytes "$work" test_install_preflight.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: install-preflight-call$/,/# mutation-anchor: install-preflight-call-end$/c\
        :' \
    "$work/image/installer/pf-firstboot.sh"
run_one install-preflight-call "$work" test_install_preflight.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: full-verify-raw-hash$/,/# mutation-anchor: full-verify-raw-hash-end$/c\
    :' \
    "$work/image/installer/lib/verify.sh"
run_one full-verify-raw-hash "$work" test_install_full_verify.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: full-verify-raw-bytes$/,/# mutation-anchor: full-verify-raw-bytes-end$/c\
    :' \
    "$work/image/installer/lib/verify.sh"
run_one full-verify-raw-bytes "$work" test_install_full_verify.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: full-verify-gz-hash$/,/# mutation-anchor: full-verify-gz-hash-end$/c\
    :' \
    "$work/image/installer/lib/verify.sh"
run_one full-verify-gz-hash "$work" test_install_full_verify.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: full-verify-no-mtime$/,/# mutation-anchor: full-verify-no-mtime-end$/c\
    _fv_mt=$(awk -F= '"'"'$1=="gz_hashed_mtime" { print $2; exit }'"'"' "$_fv_man")\
    _fv_now=$(stat -c %Y "$_fv_gz" 2>/dev/null || true)\
    if [ "$_fv_mt" = "$_fv_now" ] && [ "${PF_FORCE_REHASH:-}" != 1 ]; then\
        return 0\
    fi' \
    "$work/image/installer/lib/verify.sh"
run_one full-verify-no-mtime "$work" test_install_full_verify.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: verify-code-gzip$/,/# mutation-anchor: verify-code-gzip-end$/c\
        pf_verify_set E-22 "install full verify refused: gzip hash"' \
    "$work/image/installer/lib/verify.sh"
run_one verify-code-gzip "$work" test_install_full_verify.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: preflight-nul$/,/# mutation-anchor: preflight-nul-end$/c\
    :' \
    "$work/image/installer/targets/install.sh"
run_one preflight-nul "$work" test_install_preflight.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-pct-max$/,/# mutation-anchor: check-pct-max-end$/c\
            pct = pct' \
    "$work/image/installer/lib/check.sh"
run_one check-pct-max "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-pct-mono$/,/# mutation-anchor: check-pct-mono-end$/c\
            pct = pct' \
    "$work/image/installer/lib/check.sh"
run_one check-pct-mono "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-eta-down$/,/# mutation-anchor: check-eta-down-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-eta-down "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-eta-up$/,/# mutation-anchor: check-eta-up-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-eta-up "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-repaint-gap$/,/# mutation-anchor: check-repaint-gap-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-repaint-gap "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-paint-after-join$/,/# mutation-anchor: check-paint-after-join-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-paint-after-join "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ticker-stop$/,/# mutation-anchor: check-ticker-stop-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-ticker-stop "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-exit-stop$/,/# mutation-anchor: check-exit-stop-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-exit-stop "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-die-stop$/,/# mutation-anchor: check-die-stop-end$/c\
    :' \
    "$work/image/installer/lib/common.sh"
run_one check-die-stop "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-install-needs-pass$/,/# mutation-anchor: check-install-needs-pass-end$/c\
    return 0' \
    "$work/image/installer/lib/check.sh"
run_one check-install-needs-pass "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-notnow-stop$/,/# mutation-anchor: check-notnow-stop-end$/c\
        :' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-notnow-stop "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-job-stop$/,/# mutation-anchor: check-job-stop-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-job-stop "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-nice$/,/# mutation-anchor: check-nice-end$/c\
    setsid sh "$PF_LIB/check-job.sh" </dev/null >>"$PF_WORK/chk.joblog" 2>\&1 \&\
    _ck_pid=$!' \
    "$work/image/installer/lib/check.sh"
# Flow test compares job ni to the parent (>= min(19, parent ni + 10)).
# At parent ni 19 the nice cap cannot catch this mutant; the test then
# requires ionice idle when ionice -c3 works.
run_one check-nice "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-skip-no-job$/,/# mutation-anchor: check-skip-no-job-end$/c\
        pf_check_start || true' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-skip-no-job "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-tmpfs-guard$/,/# mutation-anchor: check-tmpfs-guard-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-tmpfs-guard "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-success-100$/,/# mutation-anchor: check-success-100-end$/c\
        pf_checking_write_status pass 99 done 2 ""' \
    "$work/image/installer/lib/check.sh"
run_one check-success-100 "$work" test_checking_flow.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-no-persist$/,/# mutation-anchor: check-no-persist-end$/c\
        :' \
    "$work/image/installer/lib/common.sh"
run_one check-no-persist "$work" test_checking_ui.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: no-unplug-claim$/,/# mutation-anchor: no-unplug-claim-end$/c\
const char pf_copy_check_panel_title[] = "It is safe if the power goes off.";' \
    "$work/src/installer/screens_copy.c"
run_one no-unplug-claim "$work" test_checking_ui.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-pct-cap$/,/# mutation-anchor: check-pct-cap-end$/c\
    return pct;' \
    "$work/src/installer/screens_copy.c"
run_one check-pct-cap "$work" test_frame_no_env_seams.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: dump-path-prefix$/,/# mutation-anchor: dump-path-prefix-end$/c\
        if (0) return -1;' \
    "$work/src/installer/main.c"
run_one dump-path-prefix "$work" test_frame_no_env_seams.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-poll-frame$/,/# mutation-anchor: check-poll-frame-end$/c\
    return getenv("PF_CHECK_POLL_MS") != NULL ? 50u : 1000u;' \
    "$work/src/installer/screens.c"
run_one check-poll-frame "$work" test_frame_no_env_seams.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-yes-reread$/,/# mutation-anchor: check-yes-reread-end$/c\
    g_yes_reread = 0;' \
    "$work/src/installer/screens.c"
run_one check-yes-reread "$work" test_checking_screens.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-honor-quiet$/,/# mutation-anchor: check-honor-quiet-end$/c\
    g_honor_quiet = 0;' \
    "$work/src/installer/screens.c"
run_one check-honor-quiet "$work" test_checking_screens.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-hint-pct-only$/,/# mutation-anchor: check-hint-pct-only-end$/c\
    g_hint_pct_only = 0;' \
    "$work/src/installer/screens.c"
run_one check-hint-pct-only "$work" test_checking_screens.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: streamstat-progress-rename$/,/# mutation-anchor: streamstat-progress-rename-end$/c\
    unlink(tmp);' \
    "$work/tools/fw/streamstat.c"
run_one streamstat-progress-rename "$work" fw/test_streamstat_progress.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-start-constant$/,/# mutation-anchor: check-start-constant-end$/c\
PF_CHECK_START=consent' \
    "$work/image/installer/lib/check.sh"
run_one check-start-constant "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-start-constant$/,/# mutation-anchor: check-start-constant-end$/c\
PF_CHECK_START=${PF_CHECK_START:-backup-verified}' \
    "$work/image/installer/lib/check.sh"
run_one check-start-constant-env "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-start-after-backup$/,/# mutation-anchor: check-start-after-backup-end$/c\
    :' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-start-after-backup "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-start-target$/,/# mutation-anchor: check-start-target-end$/c\
    if [ "$PF_CHECK_START" = backup-verified ]; then' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-start-target "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-fail-before-consent$/,/# mutation-anchor: check-fail-before-consent-end$/c\
    :' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-fail-before-consent "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-reboot-stop$/,/# mutation-anchor: check-reboot-stop-end$/c\
        :' \
    "$work/image/installer/lib/touch.sh"
run_one check-reboot-stop "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-one-job$/,/# mutation-anchor: check-one-job-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-one-job "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-drop-stale$/,/# mutation-anchor: check-drop-stale-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-drop-stale "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-consent-start$/,/# mutation-anchor: check-consent-start-end$/c\
    :' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-consent-start "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-consent-start$/,/# mutation-anchor: check-consent-start-end$/c\
    pf_check_start || true' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-consent-always-start "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-consent-status$/,/# mutation-anchor: check-consent-status-end$/c\
    :' \
    "$work/image/installer/pf-firstboot.sh"
run_one check-consent-status "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-no-wallclock$/,/# mutation-anchor: check-no-wallclock-end$/c\
        _to=0\
        while :; do\
            _to=$((_to + 1))\
            if [ "$_to" -gt 1 ]; then\
                # TIMEOUT\
                pf_verify_die E-22\
            fi\
            _cg_res=$(pf_check_result | awk '"'"'NR==1 { print; exit }'"'"')\
            _cg_code=$(pf_check_result | awk '"'"'NR==2 { print; exit }'"'"')\
            if [ "$_cg_res" = pass ]; then\
                pf_checking_paint done 100 done\
                sleep 2\
                return 0\
            fi\
            if [ "$_cg_res" = fail ]; then\
                pf_verify_die "${_cg_code:-E-22}"\
            fi\
            if ! pf_check_job_alive; then\
                break\
            fi\
            sleep 1\
        done' \
    "$work/image/installer/lib/check.sh"
run_one check-no-wallclock "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-headstart$/,/# mutation-anchor: check-headstart-end$/c\
_delay=2\
if pf_is_test && [ -n "${PF_CHECK_START_DELAY:-}" ]; then\
    _delay=$PF_CHECK_START_DELAY\
fi\
sleep "$_delay"' \
    "$work/image/installer/lib/check-job.sh"
run_one check-headstart-always "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-headstart$/,/# mutation-anchor: check-headstart-end$/c\
    :' \
    "$work/image/installer/lib/check-job.sh"
run_one check-headstart-removed "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-preflight-guard$/,/# mutation-anchor: check-preflight-guard-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-preflight-guard "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-pause-cont$/,/# mutation-anchor: check-pause-cont-end$/c\
            :' \
    "$work/image/installer/lib/check.sh"
run_one check-pause-cont "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-pause-stop$/,/# mutation-anchor: check-pause-stop-end$/c\
    return 0' \
    "$work/image/installer/lib/check.sh"
run_one check-pause-stop "$work" test_checking_r3.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-hint-before-present$/,/# mutation-anchor: check-hint-before-present-end$/c\
    view_present();\
    check_refresh_hint();\
    g_hold_present = 0;' \
    "$work/src/installer/screens.c"
run_one check-hint-before-present "$work" test_checking_screens.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-extract-copy$/,/# mutation-anchor: check-extract-copy-end$/c\
const char pf_copy_keep_body_extract[] = "Changed extract body.";' \
    "$work/src/installer/screens_copy.c"
run_one check-extract-copy "$work" test_checking_screens.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-rootfs$/,/# mutation-anchor: check-ram-rootfs-end$/c\
            return 1' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-rootfs "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-rootfs-root$/,/# mutation-anchor: check-ram-rootfs-root-end$/c\
            :' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-rootfs-root "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-longest$/,/# mutation-anchor: check-ram-longest-end$/c\
            if (best < 0 && n >= 0) { best = n; fs = $3; mpbest = mp }' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-longest "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-later-wins$/,/# mutation-anchor: check-ram-later-wins-end$/c\
            :' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-later-wins "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-octal$/,/# mutation-anchor: check-ram-octal-end$/c\
            :' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-octal "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-canon$/,/# mutation-anchor: check-ram-canon-end$/c\
    :' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-canon "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-seam-test-only$/,/# mutation-anchor: check-ram-seam-test-only-end$/c\
    if [ -n "${PF_MOUNTS_FILE:-}" ] \&\& [ -r "$PF_MOUNTS_FILE" ]; then\
        printf "%s\\n" "$PF_MOUNTS_FILE"\
        return 0\
    fi' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-seam-test-only "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-fail-closed$/,/# mutation-anchor: check-ram-fail-closed-end$/c\
    [ -n "$_pf_wfs" ] || return 0' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-fail-closed "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-ram-any-fstype$/,/# mutation-anchor: check-ram-any-fstype-end$/c\
    [ -n "$_pf_wfs" ] \&\& return 0\
    return 1' \
    "$work/image/installer/lib/check.sh"
run_one check-ram-any-fstype "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-skip-work-not-ram$/,/# mutation-anchor: check-skip-work-not-ram-end$/c\
        :' \
    "$work/image/installer/lib/check.sh"
run_one check-skip-work-not-ram "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-skip-no-preflight$/,/# mutation-anchor: check-skip-no-preflight-end$/c\
        :' \
    "$work/image/installer/lib/check.sh"
run_one check-skip-no-preflight "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-skip-no-work$/,/# mutation-anchor: check-skip-no-work-end$/c\
        :' \
    "$work/image/installer/lib/check.sh"
run_one check-skip-no-work "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-skip-no-setsid$/,/# mutation-anchor: check-skip-no-setsid-end$/c\
        :' \
    "$work/image/installer/lib/check.sh"
run_one check-skip-no-setsid "$work" test_check_work_ram.sh

work=$(copy_tree)
sed -i '/# mutation-anchor: check-skip-fstype-word$/,/# mutation-anchor: check-skip-fstype-word-end$/c\
    printf "%s\\n" fixed' \
    "$work/image/installer/lib/check.sh"
run_one check-skip-fstype-word "$work" test_check_work_ram.sh

run_emmc_mutants
run_fw_load_mutants

n=$(printf '%s\n' \
    test-refuse-block real-compatible emmc-ro-gate layout-preconditions \
    p124-unchanged marker-sha pass-hash space-check sanitizer-patterns \
    no-wifi unknown-hash-continue install-stub-write sysfs-path \
    real-fwtool-reg boot-cmd-firstboot init-firstboot-token \
    refuse-prod-whitelist backup-never-upload \
    label-id p3-resume-no-mkfs boot-block-backup exit-trap \
    emmc-target-allowlist dd-ro-numeric extract-from-backup \
    wdt-feed-held required-mount dmesg-select \
    diag-byte-norm diag-quote-mask \
    sysfs-canon report-first report-why trace-mirror-bound report-fields diag-scan-budget \
    diag-addr-mask layout-config disk-bytes block-bytes-meta \
    layout-env-cpio pack-layout-env pid1-reboot-trap \
    dev-reboot-rewrite mount-timing resolve-elapsed \
    sd-sectors-derive addp3-call p3-node-wait p3-node-mknod p3-node-e17 \
    p3-resume-empty-mkfs addp3-cpio pack-addp3 mbr-guard-crumb \
    mbr-p3-exact p3-geometry \
    p3-write-crumb mkfs-crumb mkfs-argv mkfs-e18 mkfs-magic mkfs-label \
    p3-mount-ext2 report-prep-crumb \
    addp3-realpath addp3-pno addp3-whole-disk addp3-type-sd addp3-ctl-sd addp3-ctl-emmc \
    addp3-dt addp3-blk addp3-mbr-type addp3-mbr-start addp3-ioctl-add \
    addp3-resolve-match addp3-resolve-one \
    emmc-egon-block emmc-mbr-exact backup-src-block-gate refuse-block-seam \
    consent-gz-id consent-gz-size \
    manifest-bytes-len manifest-bytes-lt manifest-bytes-nocmp \
    manifest-raw-pair manifest-no-lone-bytes manifest-sysfs-fallback \
    size-ok confirm-lock-removed \
    yes-click-ignores-armed yes-press-always-arms unlock-never \
    lock-ms-short lock-ms-long armed-not-cleared \
    draw-confirm-armed-not-reset drop-queued-input-empty \
    click-armed-not-reset \
    arm-guard-500 arm-guard-499 arm-guard-501 view-load-press-clear \
    space-free-fallback debugfs-cpio pack-debugfs extract-work-img \
    extract-prefix-limit extract-prefix-size extract-prefix-space extract-raw-bytes \
    progress-ready-first \
    gz-mtime-check gz-size-check gz-bytes-validate gz-verify-fail \
    gz-force-rehash gz-manifest-var verify-single-read \
    mkfs-inodes \
    ui-arm-guard-log ui-locked-log ui-log-path \
    boot-log-append boot-log-sep boot-log-counter \
    boot-log-rotate boot-log-rotate-two boot-log-rotate-none \
    boot-log-cap claim-this-boot \
    extract-sys-end extract-nonzero \
    ui-log-cap ui-log-ratelimit ui-log-fsync ui-log-nofollow \
    emmc-write-tripwire \
    emmc-skip-preflight emmc-skip-layout emmc-wrong-offset \
    emmc-skip-readback emmc-linux-boot0 \
    emmc-path-u1 emmc-path-u2 emmc-path-u3 emmc-path-u4 emmc-path-u5 \
    emmc-path-u6 emmc-path-u7 emmc-path-u8 emmc-path-u9 \
    boot-cmd-missing-star emmc-dd-follow \
    ofd-no-fsync ofd-ignore-close ofd-fail-detail ofd-path-reason ofd-parent-ident \
    ofd-type-diag ofd-type-nofollow \
    ofd-no-fstat-reg ofd-ignore-short-write ofd-no-eintr \
    ofd-accept-short-read ofd-no-seek-overflow ofd-o-creat \
    ofd-accept-unknown ofd-parse-sign ofd-dup-last ofd-allow-grow \
    ofd-count-bs-overflow ofd-count-grow ofd-nocount-reg \
    ofd-parse-overflow ofd-parse-empty \
    ofd-follow-parent ofd-walk-nofollow ofd-no-devino ofd-no-blk-size ofd-allow-proc \
    path-follow-parent path-no-devino path-restat-dd-once emmc-dd-trace-clobber boot0-self-pin \
    ofd-skip-dev ofd-ino-only ofd-skip-rdev ofd-no-oexcl \
    boot0-pin-true boot0-pin-symlink boot0-no-pflib boot0-payload-pin-symlink \
    boot0-request boot0-flag-cleared boot0-reboot boot0-env-node \
    boot0-committed-pin boot0-real-uboot \
    boot0-flag-literal boot0-hex-setter boot0-stray-byte boot0-setter-early \
    sd-measure-dev sd-measure-proc sd-measure-sys \
    sd-measure-symlink sd-measure-block sd-measure-crc \
    sd-measure-size sd-measure-parse sd-measure-missing sd-measure-write \
    sd-env-gate-skip sd-env-symlink sd-env-file sd-env-empty \
    sd-env-extra sd-env-crc sd-env-measured sd-env-name sd-env-size \
    sd-env-override-prod sd-env-arming-true boot0-set-unarmed \
    sd-env-user-arm sd-env-user-comment \
    arming-ignores-pin arming-ignores-record prod-honours-arm-pin \
    emmc-prod-skip-arm emmc-prod-skip-proof emmc-prod-accept-nonblock \
    emmc-prod-skip-name emmc-dd-drop-rdev brom-sd-first-prod \
    boot-proof-skip-bootdev boot-proof-accept-bootdev-1 \
    boot-proof-skip-script boot-proof-skip-sysfs boot-proof-skip-mount \
    boot-proof-read-marker-prod boot-proof-allow-dup \
    boot-cmd-drop-bootdev boot-cmd-load-rw \
    arming-status-always-0 arming-status-always-1 \
    sd-env-pack-always sd-env-pack-symlink sd-env-record-src \
    frame-no-env preflight-sha preflight-bytes install-preflight-call \
    full-verify-raw-hash full-verify-raw-bytes full-verify-gz-hash \
    full-verify-no-mtime \
    verify-code-gzip preflight-nul \
    check-pct-max check-pct-mono check-eta-down check-eta-up \
    check-repaint-gap check-paint-after-join check-ticker-stop \
    check-exit-stop check-die-stop check-install-needs-pass \
    check-notnow-stop check-job-stop check-nice check-skip-no-job \
    check-tmpfs-guard check-success-100 \
    check-no-persist no-unplug-claim \
    check-pct-cap dump-path-prefix check-poll-frame \
    check-yes-reread check-honor-quiet check-hint-pct-only \
    streamstat-progress-rename \
    check-start-constant check-start-constant-env check-start-after-backup \
    check-start-target check-fail-before-consent check-reboot-stop \
    check-one-job check-drop-stale check-consent-start check-consent-always-start \
    check-consent-status check-no-wallclock check-headstart-always \
    check-headstart-removed check-preflight-guard check-pause-cont \
    check-pause-stop check-hint-before-present check-extract-copy \
    check-ram-rootfs check-ram-rootfs-root check-ram-longest \
    check-ram-later-wins check-ram-octal check-ram-canon \
    check-ram-seam-test-only check-ram-fail-closed check-ram-any-fstype \
    check-skip-work-not-ram check-skip-no-preflight check-skip-no-work \
    check-skip-no-setsid check-skip-fstype-word \
    rw-release-arming rw-release-proof rw-release-node \
    rw-release-user-path rw-release-already rw-release-write \
    rw-release-readback rw-release-call \
    emmc-mode-env-prod emmc-mode-packed-path emmc-mode-packed-case \
    emmc-mode-packed-case-loose sd-fw-env-cfg-prod \
    installer-root-prod \
    boot-proof-host-default \
    emmc-fail-sentence emmc-dd-fail-report emmc-zero-bytes emmc-prior-write \
    emmc-stage-safe emmc-dd-stderr-raw emmc-dd-stderr-reason emmc-dd-stderr-type \
    emmc-dd-node-meta emmc-copy-reset \
    spl-mmc2-legacy \
    emmc-dd-ro-sample \
    emmc-verify-cap-check emmc-progress-ui emmc-manuf \
    emmc-boot0-raw-absent emmc-identity-extcsd emmc-extcsd-after-write \
    emmc-identity-marker emmc-identity-cid emmc-serial-hex \
    emmc-extcsd-live \
    emmc-stage-publish emmc-step-marker emmc-work-restage \
    err-subcode-bare err-qr-title err-report-subcode \
    fw-load-mount-flags fw-load-mount-p2 fw-load-disk-name \
    fw-load-umount fw-load-error-return fw-load-init-or-true \
    fw-load-seam-unset fw-load-tmpdir-unset init-keep-pf-proc \
    init-seam-unset-r7 | wc -l | tr -d ' ')
printf 'installer mutations: %s\n' "$n"
exit "$survived"
