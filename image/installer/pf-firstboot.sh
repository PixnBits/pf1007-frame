#!/bin/sh
# PF1007 first-boot installer. Runs from /init when pf_firstboot= is set.
# File-backed install writes only when the test gate allows a regular file.
# Block devices stay refused. Test mode: PF_INSTALLER_TEST=1.
set -eu
PF_FIRMWARE_MANIFEST=${PF_FIRMWARE_MANIFEST:-/usr/share/pf1007/firmware.sha256}
export PF_FIRMWARE_MANIFEST

# mutation-anchor: installer-root-prod
if [ "${PF_INSTALLER_TEST:-}" != 1 ]; then
    unset PF_INSTALLER_ROOT
fi
# mutation-anchor: installer-root-prod-end
if [ -z "${PF_INSTALLER_ROOT:-}" ]; then
    case "$0" in
        */*) PF_INSTALLER_ROOT=$(CDPATH= cd -- "$(dirname "$0")" && pwd) ;;
        *) PF_INSTALLER_ROOT=/usr/lib/pf1007 ;;
    esac
fi
# When this file lives at image/installer/pf-firstboot.sh, libs are alongside.
if [ -d "$PF_INSTALLER_ROOT/lib" ]; then
    PF_LIB=$PF_INSTALLER_ROOT/lib
    PF_TGT=$PF_INSTALLER_ROOT/targets
else
    PF_LIB=$PF_INSTALLER_ROOT/installer/lib
    PF_TGT=$PF_INSTALLER_ROOT/installer/targets
fi

# shellcheck disable=SC1091
. "$PF_LIB/common.sh"
# shellcheck disable=SC1091
. "$PF_LIB/sanitize.sh"
# shellcheck disable=SC1091
. "$PF_LIB/trace.sh"
# shellcheck disable=SC1091
. "$PF_LIB/wdt.sh"
# shellcheck disable=SC1091
. "$PF_LIB/report.sh"
# shellcheck disable=SC1091
. "$PF_LIB/markers.sh"
# shellcheck disable=SC1091
. "$PF_LIB/identify.sh"
# shellcheck disable=SC1091
. "$PF_LIB/layout.sh"
# shellcheck disable=SC1091
. "$PF_LIB/space.sh"
# shellcheck disable=SC1091
. "$PF_LIB/backup.sh"
# shellcheck disable=SC1091
. "$PF_LIB/verify.sh"
# shellcheck disable=SC1091
. "$PF_LIB/check.sh"
# shellcheck disable=SC1091
. "$PF_LIB/extract.sh"
# shellcheck disable=SC1091
. "$PF_LIB/touch.sh"

if pf_is_test; then
    PF_WORK=${PF_WORK_DIR:?}
else
    PF_WORK=${PF_WORK:-/tmp/pf-firstboot}
fi
mkdir -p "$PF_WORK"
export PF_WORK

# mutation-anchor: exit-trap
PF_DIED=0
PF_CLEAN_EXIT=0
export PF_DIED PF_CLEAN_EXIT

pf_exit_trap() {
    _rc=${1:-1}
    if command -v pf_on_exit >/dev/null 2>&1; then
        pf_on_exit || true
    fi
    trap - EXIT
    trap - ERR 2>/dev/null || true
    if command -v pf_extract_remove_work_img >/dev/null 2>&1; then
        pf_extract_remove_work_img || true
    fi
    if [ "${PF_DIED:-0}" = 1 ] || [ "${PF_CLEAN_EXIT:-0}" = 1 ]; then
        exit "$_rc"
    fi
    if [ "$_rc" -eq 0 ] || [ "$_rc" -eq 137 ]; then
        exit "$_rc"
    fi
    PF_TRAP_RC=$_rc
    PF_TRAP_STEP=${PF_STEP:-unknown}
    PF_TRAP_FN=${PF_FN:-unknown}
    export PF_TRAP_RC PF_TRAP_STEP PF_TRAP_FN
    pf_log "unexpected exit step=$PF_TRAP_STEP rc=$PF_TRAP_RC fn=$PF_TRAP_FN"
    pf_die E-07.02 "SD write error or card full" \
        "an installer step failed unexpectedly step=$PF_TRAP_STEP rc=$PF_TRAP_RC fn=$PF_TRAP_FN"
}

trap 'pf_exit_trap $?' EXIT
trap 'pf_exit_trap $?' ERR 2>/dev/null || true
# mutation-anchor: exit-trap-end

# mutation-anchor: emmc-target-allowlist
PF_TARGET_NAME=${PF_EMMC_TARGET:-install}
case "$PF_TARGET_NAME" in
    install|none) ;;
    *)
        pf_die E-04.01 "card is not a fresh release card (layout differs)" \
            "PF_EMMC_TARGET is not install or none"
        ;;
esac
if [ -f "$PF_TGT/${PF_TARGET_NAME}.sh" ]; then
    # shellcheck disable=SC1090
    . "$PF_TGT/${PF_TARGET_NAME}.sh"
else
    # shellcheck disable=SC1091
    . "$PF_TGT/install.sh"
fi
# mutation-anchor: emmc-target-allowlist-end

# mutation-anchor: no-wifi
pf_assert_no_wifi() {
    if grep -qE '^[^#]*insmod[[:space:]]+aic8800' "$0" "$PF_LIB"/*.sh "$PF_TGT"/*.sh 2>/dev/null; then
        pf_log "wifi start found in installer sources"
    fi
}
# mutation-anchor: no-wifi-end

pf_consent() {
    # mutation-anchor: check-consent-start
    if [ "$PF_CHECK_START" = consent ] && [ "$PF_TARGET_NAME" != none ]; then
        if command -v target_preflight >/dev/null 2>&1; then
            pf_check_start || true
        fi
    fi
    # mutation-anchor: check-consent-start-end
    # mutation-anchor: check-fail-before-consent
    _cf_out=$(pf_check_result)
    _cf_res=$(printf '%s\n' "$_cf_out" | awk 'NR==1 { print; exit }')
    _cf_code=$(printf '%s\n' "$_cf_out" | awk 'NR==2 { print; exit }')
    if [ "$_cf_res" = fail ]; then
        pf_verify_die "${_cf_code:-E-22}"
        return 0
    fi
    # mutation-anchor: check-fail-before-consent-end
    _q=
    _r=
    if command -v target_describe >/dev/null 2>&1; then
        _desc=$(target_describe)
        _q=$(printf '%s\n' "$_desc" | sed -n 's/^question=//p')
        _r=$(printf '%s\n' "$_desc" | sed -n 's/^risk=//p')
    fi
    _fw=${PF_FW_STATUS:-OK}
    _dump=${PF_SCREEN:-}
    # mutation-anchor: consent-backup-id
    # Size from MANIFEST raw_bytes only. The screen shows Saved at path, not
    # the raw hash (hash stays in argv/logs). Old cards without raw_* need a
    # fresh image; no sysfs or gz-only size fallback.
    _sha=
    _raw=
    _gz=
    if [ -f "$PF_P3/MANIFEST.txt" ]; then
        _sha=$(awk -F= '$1=="raw_sha256" { print $2; exit }' "$PF_P3/MANIFEST.txt")
        _raw=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$PF_P3/MANIFEST.txt")
    fi
    if ! pf_manifest_sha_ok "$_sha"; then
        _sha=unavailable
    fi
    if pf_manifest_bytes_ok "$_raw" && [ -f "$PF_P3/emmc-user.img.gz" ]; then
        _gz=$(wc -c < "$PF_P3/emmc-user.img.gz" | tr -d ' ')
        if ! pf_manifest_bytes_ok "$_gz"; then
            _gz=
        fi
    else
        if ! pf_manifest_bytes_ok "$_raw"; then
            _raw=unavailable
        fi
        _gz=
    fi
    set -- --consent --sha "$_sha" --size "$_raw" --fw "$_fw" --question "$_q" --risk "$_r"
    if [ -n "$_gz" ]; then
        set -- "$@" --gz-size "$_gz"
    fi
    # mutation-anchor: consent-backup-id-end
    if [ -n "$_dump" ]; then
        set -- "$@" --dump "$_dump"
    fi
    PF_CHECK_UI_PAINTED=0
    # mutation-anchor: check-consent-status
    if [ -f "$PF_WORK/chk.pgid" ] || [ -f "$PF_WORK/chk.result" ]; then
        set -- "$@" --check-status "$PF_WORK/chk.status"
        PF_CHECK_UI_PAINTED=1
    fi
    # mutation-anchor: check-consent-status-end
    export PF_CHECK_UI_PAINTED
    # The frame binary ignores a decision override. Pass one only in test mode
    # so a stray environment value cannot choose Install outside the tests.
    if pf_is_test && [ -n "${PF_INSTALLER_DECISION:-}" ]; then
        set -- "$@" --decision "$PF_INSTALLER_DECISION"
    fi
    pf_check_pause_for_paint || true
    _out=$(pf_ui "$@" ) || true
    # mutation-anchor: check-pause-resume
    pf_check_resume || true
    # mutation-anchor: check-pause-resume-end
    _dec=$(printf '%s\n' "$_out" | awk '$1=="DECISION"{print $2; exit}')
    _dcode=$(printf '%s\n' "$_out" | awk '$1=="DECISION" && $2=="checkfail"{print $3; exit}')
    if [ "$_dec" = notnow ]; then
        # mutation-anchor: check-notnow-stop
        pf_check_stop || true
        # mutation-anchor: check-notnow-stop-end
        printf 'notnow\n' | pf_marker_write decision
        set -- --notnow
        if [ -n "$_dump" ]; then
            set -- "$@" --dump "$_dump"
        fi
        pf_ui "$@" || true
        return 0
    fi
    if [ "$_dec" = checkfail ]; then
        pf_check_stop || true
        pf_verify_die "${_dcode:-E-22}"
        return 0
    fi
    if [ "$_dec" = install ]; then
        printf 'install\n' | pf_marker_write decision
        # mutation-anchor: install-preflight-call
        if ! pf_consent_install_gate; then
            return 0
        fi
        # mutation-anchor: install-preflight-call-end
        if ! target_apply; then
            pf_log "target apply refused (expected in phase 1)"
        fi
        return 0
    fi
    pf_check_stop || true
    pf_log "consent produced no decision"
}

pf_run() {
    # mutation-anchor: progress-ready-first
    pf_progress ready
    # mutation-anchor: progress-ready-first-end
    pf_assert_no_wifi
    pf_wdt_note_bootstatus
    pf_wdt_start_feeder
    PF_STEP=identify
    pf_wdt_feed
    pf_identify
    pf_gate_ro
    # mutation-anchor: disk-bytes
    PF_STEP=size
    # Call in this shell. A command substitution is a subshell, and its EXIT
    # trap would report E-07 before this step can report E-16.
    if ! pf_disk_bytes "$PF_EMMC_DEV" emmc > "$PF_WORK/size.emmc"; then
        pf_die E-16.01 "device size unavailable" \
            "could not read the eMMC size from sysfs or blockdev"
    fi
    IFS= read -r PF_EMMC_BYTES < "$PF_WORK/size.emmc" || PF_EMMC_BYTES=
    case "$PF_EMMC_BYTES" in
        ''|*[!0-9]*|0|0*)
            pf_die E-16.01 "device size unavailable" \
                "could not read the eMMC size from sysfs or blockdev"
            ;;
    esac
    if ! pf_disk_bytes "$PF_SD_DEV" sd > "$PF_WORK/size.sd"; then
        pf_die E-16.01 "device size unavailable" \
            "could not read the SD size from sysfs or blockdev"
    fi
    IFS= read -r PF_SD_BYTES < "$PF_WORK/size.sd" || PF_SD_BYTES=
    case "$PF_SD_BYTES" in
        ''|*[!0-9]*|0|0*)
            pf_die E-16.01 "device size unavailable" \
                "could not read the SD size from sysfs or blockdev"
            ;;
    esac
    export PF_EMMC_BYTES PF_SD_BYTES
    # mutation-anchor: disk-bytes-end

    PF_STEP=layout
    pf_wdt_feed
    pf_layout

    _md=$(pf_marker_dir)
    _backup_ok=0
    if pf_marker_verify_backup; then
        _backup_ok=1
        pf_log "backup.done verified"
    elif [ -f "$_md/backup.done" ]; then
        pf_log "backup.done failed verification"
        if [ -f "$_md/verify.fail" ]; then
            pf_die E-13.01 "marker verification failed twice" \
                "the backup marker was tampered or the backup files do not match"
        fi
        printf '1\n' | pf_marker_write verify.fail
        pf_marker_clear_step backup
    fi

    if [ "$_backup_ok" != 1 ]; then
        if [ -f "$PF_P3/MANIFEST.txt" ] && [ -f "$PF_P3/emmc-user.img.gz" ] \
            && [ ! -f "$_md/backup.done" ]; then
            PF_STEP=verify
            pf_show_progress verify
            pf_write_manifest
        else
            PF_STEP=space
            pf_space_before
            PF_STEP=pass1
            pf_wdt_feed
            pf_backup
            PF_STEP=verify
            pf_show_progress verify
            pf_verify_backup
            if pf_fault manifest kill; then
                # Write MANIFEST then die before backup.done. Same raw_* lines
                # as pf_write_manifest so the following rewrite can keep them.
                pf_manifest_lines "${PF_PASS1_SHA:-}" "${PF_EMMC_BYTES:-}" \
                    > "$PF_P3/MANIFEST.txt"
                exit 137
            fi
            pf_write_manifest
            rm -f "$_md/verify.fail"
        fi
    fi

    # mutation-anchor: check-start-after-backup
    # mutation-anchor: check-start-target
    if [ "$PF_TARGET_NAME" != none ] && [ "$PF_CHECK_START" = backup-verified ]; then
    # mutation-anchor: check-start-target-end
        if command -v target_preflight >/dev/null 2>&1; then
            pf_check_start || true
        fi
    fi
    # mutation-anchor: check-start-after-backup-end

    _fw_ok=0
    if pf_marker_verify_firmware; then
        _fw_ok=1
        pf_log "firmware.done verified"
        if [ -z "${PF_FW_STATUS:-}" ]; then
            if [ -f "$PF_WORK/fw-check.out" ] && grep -q 'unknown firmware hash' "$PF_WORK/fw-check.out"; then
                _n=$(grep -c 'unknown firmware hash' "$PF_WORK/fw-check.out")
                PF_FW_STATUS="$_n warnings (unknown versions, continuing)"
            else
                PF_FW_STATUS=OK
            fi
        fi
    elif [ -f "$_md/firmware.done" ]; then
        pf_log "firmware.done failed verification"
        if [ -f "$_md/verify.fail.fw" ]; then
            pf_die E-13.01 "marker verification failed twice" \
                "the firmware marker was tampered"
        fi
        printf '1\n' | pf_marker_write verify.fail.fw
        pf_marker_clear_step firmware
    fi

    if [ "$_fw_ok" != 1 ]; then
        PF_STEP=extract
        pf_show_progress extract
        pf_wdt_feed
        pf_extract
    fi

    PF_STEP=touch
    pf_wdt_feed
    pf_touch_or_reboot

    if [ "$PF_TARGET_NAME" = none ]; then
        # mutation-anchor: check-skip-no-job
        # Skip does not start the backup check.
        # mutation-anchor: check-skip-no-job-end
        pf_log "target none: skip consent"
        return 0
    fi
    if command -v pf_emmc_recovery_boot >/dev/null 2>&1; then
        pf_emmc_recovery_boot || true
    fi
    PF_STEP=consent
    pf_consent
}

# Static trace: never start Wi-Fi.
# mutation-anchor: no-wifi-runtime
# Wi-Fi driver and wpa are never started here.
# mutation-anchor: no-wifi-runtime-end

pf_run
if ! pf_trace_claim_success; then
    pf_die E-07.01 "SD write error or card full" \
        "the boot log was not stored on the SD card"
fi
pf_wdt_disarm
PF_CLEAN_EXIT=1
export PF_CLEAN_EXIT
exit 0
