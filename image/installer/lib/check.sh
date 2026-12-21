# shellcheck shell=sh
# Background backup check. Scratch files stay under $PF_WORK.
# The result is a flow shortcut only. It is not a write precondition.

# Build-time start point. Assigned here so a stray environment value is ignored.
# backup-verified: pf_run, after the backup block, no head-start sleep.
# consent: top of pf_consent, with a 2 second head start (the previous flow).
# mutation-anchor: check-start-constant
PF_CHECK_START=backup-verified
# mutation-anchor: check-start-constant-end

# Longest covering mount of the canonical PF_WORK path must be RAM-backed
# (tmpfs, ramfs, or the initramfs rootfs at /). Otherwise the check is
# skipped and one line is written to the log. Tests may set PF_MOUNTS_FILE
# when PF_INSTALLER_TEST=1; production reads /proc/mounts.

pf_mounts_file() {
    # mutation-anchor: check-ram-seam-test-only
    if pf_is_test && [ -n "${PF_MOUNTS_FILE:-}" ] && [ -r "$PF_MOUNTS_FILE" ]; then
        printf '%s\n' "$PF_MOUNTS_FILE"
        return 0
    fi
    # mutation-anchor: check-ram-seam-test-only-end
    printf '%s\n' /proc/mounts
}

# Sets _pf_wfs and _pf_wmp from the covering mount. Empty when unknown.
pf_work_lookup() {
    _pf_wfs=
    _pf_wmp=
    if pf_is_test && [ -n "${PF_MOUNTS_FILE:-}" ] && [ ! -r "$PF_MOUNTS_FILE" ]; then
        return 1
    fi
    _pf_wc=${PF_WORK:-}
    [ -n "$_pf_wc" ] || return 1
    [ -d "$_pf_wc" ] || return 1
    case "$_pf_wc" in
        /*) ;;
        *) return 1 ;;
    esac
    # mutation-anchor: check-ram-canon
    _pf_wc=$( ( cd -P -- "$_pf_wc" && pwd -P ) ) || return 1
    # mutation-anchor: check-ram-canon-end
    [ -n "$_pf_wc" ] || return 1
    case "$_pf_wc" in
        /*) ;;
        *) return 1 ;;
    esac
    case "$_pf_wc" in
        *'
'*) return 1 ;;
    esac
    _pf_mf=$(pf_mounts_file)
    [ -n "$_pf_mf" ] || return 1
    [ -r "$_pf_mf" ] || return 1
    _pf_out=$(awk -v p="$_pf_wc" '
        function unescape(s,    out, i, n, c, oct, v) {
            out = ""
            i = 1
            n = length(s)
            while (i <= n) {
                c = substr(s, i, 1)
                if (c == "\\" && i + 3 <= n) {
                    oct = substr(s, i + 1, 3)
                    if (oct ~ /^[0-7][0-7][0-7]$/) {
                        v = (substr(oct, 1, 1) + 0) * 64 + (substr(oct, 2, 1) + 0) * 8 + (substr(oct, 3, 1) + 0)
                        out = out sprintf("%c", v)
                        i += 4
                        continue
                    }
                }
                out = out c
                i++
            }
            return out
        }
        function covers(mp, path,    pref) {
            if (mp == path) return 1
            if (mp == "/") return 1
            pref = mp "/"
            if (substr(path, 1, length(pref)) == pref) return 1
            return 0
        }
        BEGIN { best = -1; fs = ""; mpbest = "" }
        NF < 4 { next }
        {
            mp = $2
            # mutation-anchor: check-ram-octal
            mp = unescape(mp)
            # mutation-anchor: check-ram-octal-end
            if (substr(mp, 1, 1) != "/") next
            if (!covers(mp, p)) next
            n = length(mp)
            # mutation-anchor: check-ram-longest
            if (n > best) { best = n; fs = $3; mpbest = mp }
            # mutation-anchor: check-ram-longest-end
            # mutation-anchor: check-ram-later-wins
            if (n == best && n >= 0) { fs = $3; mpbest = mp }
            # mutation-anchor: check-ram-later-wins-end
        }
        END {
            print fs
            print mpbest
        }
    ' "$_pf_mf" 2>/dev/null || true)
    _pf_wfs=$(printf '%s\n' "$_pf_out" | awk 'NR==1 { print; exit }')
    _pf_wmp=$(printf '%s\n' "$_pf_out" | awk 'NR==2 { print; exit }')
    [ -n "$_pf_wfs" ]
}

pf_work_fstype() {
    pf_work_lookup || true
    printf '%s\n' "$_pf_wfs"
}

pf_work_is_tmpfs() {
    pf_work_lookup || true
    # mutation-anchor: check-ram-fail-closed
    [ -n "$_pf_wfs" ] || return 1
    # mutation-anchor: check-ram-fail-closed-end
    # mutation-anchor: check-ram-any-fstype
    case "$_pf_wfs" in
        tmpfs|ramfs) return 0 ;;
        rootfs)
            # mutation-anchor: check-ram-rootfs-root
            [ "$_pf_wmp" = / ] || return 1
            # mutation-anchor: check-ram-rootfs-root-end
            # mutation-anchor: check-ram-rootfs
            return 0
            # mutation-anchor: check-ram-rootfs-end
            ;;
    esac
    return 1
    # mutation-anchor: check-ram-any-fstype-end
}

pf_check_skip_log() {
    if command -v pf_log >/dev/null 2>&1; then
        pf_log "$1" || true
    fi
}

pf_check_skip_fstype() {
    _sf=$(pf_work_fstype 2>/dev/null || true)
    # mutation-anchor: check-skip-fstype-word
    case "$_sf" in
        ''|*[!A-Za-z0-9._-]*) _sf=unknown ;;
    esac
    printf '%s\n' "$_sf"
    # mutation-anchor: check-skip-fstype-word-end
}

# Minutes from the size rule. gz 0 uses raw only, with the 1.03 factor.
pf_check_est_minutes() {
    _em_raw=${1:-0}
    _em_gz=${2:-0}
    awk -v raw="$_em_raw" -v gz="$_em_gz" 'BEGIN {
        gz_bps = 17000000
        raw_bps = 22500000
        raw += 0
        gz += 0
        if (gz <= 0) work = (raw / raw_bps) * 1.03
        else work = gz / gz_bps + raw / raw_bps
        m = work / 60
        if (m < 20) n = int(m + 0.5)
        else n = 5 * int(m / 5 + 0.5)
        if (n < 1) n = 1
        if (n > 999) n = 999
        print n
    }'
}

pf_checking_load_sizes() {
    if [ -n "${PF_CHECK_RAW_BYTES:-}" ] && [ -n "${PF_CHECK_GZ_BYTES:-}" ]; then
        export PF_CHECK_RAW_BYTES PF_CHECK_GZ_BYTES
        return 0
    fi
    _ls_raw=0
    _ls_gz=0
    _ls_man=${PF_P3:-}/MANIFEST.txt
    if [ -f "$_ls_man" ]; then
        _ls_raw=$(awk -F= '$1=="raw_bytes" { print $2; exit }' "$_ls_man")
        _ls_gz=$(awk 'NR==1 { print $2; exit }' "$_ls_man")
    fi
    case ${_ls_raw:-} in
        ''|*[!0-9]*) _ls_raw=0 ;;
    esac
    case ${_ls_gz:-} in
        ''|*[!0-9]*) _ls_gz=0 ;;
    esac
    if [ -z "${PF_CHECK_RAW_BYTES:-}" ]; then
        PF_CHECK_RAW_BYTES=$_ls_raw
    fi
    if [ -z "${PF_CHECK_GZ_BYTES:-}" ]; then
        PF_CHECK_GZ_BYTES=$_ls_gz
    fi
    export PF_CHECK_RAW_BYTES PF_CHECK_GZ_BYTES
}

pf_checking_write_status() {
    _ws_state=$1
    _ws_pct=$2
    _ws_hint=$3
    _ws_phase=$4
    _ws_code=${5:-}
    _ws_tmp=$PF_WORK/chk.status.tmp
    _ws_t=$(date +%s)
    {
        printf 'v=1\n'
        printf 'state=%s\n' "$_ws_state"
        printf 'phase=%s\n' "$_ws_phase"
        printf 'pct=%s\n' "$_ws_pct"
        printf 'hint=%s\n' "$_ws_hint"
        printf 't=%s\n' "$_ws_t"
        if [ -n "$_ws_code" ]; then
            printf 'code=%s\n' "$_ws_code"
        fi
    } > "$_ws_tmp"
    mv -f "$_ws_tmp" "$PF_WORK/chk.status"
}

pf_checking_init() {
    pf_checking_load_sizes
    _ci_n=$(pf_check_est_minutes "$PF_CHECK_RAW_BYTES" "$PF_CHECK_GZ_BYTES")
    # tick pct hint k prev_done d d_at above almost last_paint phase est
    printf '%s\n' "0 0 est:${_ci_n} 1 0 ${_ci_n} 0 0 0 0 1 ${_ci_n}" \
        > "$PF_WORK/chk.tick"
    printf '1\n' > "$PF_WORK/chk.phase"
    pf_checking_write_status running 0 "est:${_ci_n}" 1 ""
}

# One simulated second. Counters come from the .p files, or from
# PF_CHECK_* when PF_CHECK_INJECT=1 (tests).
pf_checking_tick_once() {
    # mutation-anchor: check-eta-down
    _eta_down=15
    # mutation-anchor: check-eta-down-end
    # mutation-anchor: check-eta-up
    _eta_up=30
    # mutation-anchor: check-eta-up-end
    pf_checking_load_sizes
    _tk_phase=1
    _tk_gz_read=0
    _tk_raw_out=0
    if [ "${PF_CHECK_INJECT:-}" = 1 ]; then
        _tk_phase=${PF_CHECK_PHASE:-1}
        _tk_gz_read=${PF_CHECK_GZ_READ:-0}
        _tk_raw_out=${PF_CHECK_RAW_OUT:-0}
    else
        if [ -f "$PF_WORK/chk.phase" ]; then
            IFS= read -r _tk_phase < "$PF_WORK/chk.phase" || _tk_phase=1
        fi
        if [ -f "$PF_WORK/gz1.p" ]; then
            _tk_gz_read=$(awk -F= '$1=="bytes" { print $2; exit }' "$PF_WORK/gz1.p")
        fi
        if [ -f "$PF_WORK/zcat.p" ]; then
            _tk_raw_out=$(awk -F= '$1=="bytes" { print $2; exit }' "$PF_WORK/zcat.p")
        fi
    fi
    case ${_tk_phase:-} in
        1|2) ;;
        *) _tk_phase=1 ;;
    esac
    case ${_tk_gz_read:-} in
        ''|*[!0-9]*) _tk_gz_read=0 ;;
    esac
    case ${_tk_raw_out:-} in
        ''|*[!0-9]*) _tk_raw_out=0 ;;
    esac
    _tk_out=$(awk -v down="$_eta_down" -v up="$_eta_up" \
        -v phase="$_tk_phase" -v gz_read="$_tk_gz_read" -v raw_out="$_tk_raw_out" \
        -v gz="$PF_CHECK_GZ_BYTES" -v raw="$PF_CHECK_RAW_BYTES" \
        -v st="$PF_WORK/chk.tick" '
        BEGIN {
            tick = 0; prev = 0; hint = "est:1"; k = 1; prevd = 0
            d = 1; dat = 0; above = 0; almost = 0; lp = 0; ph = 1; est = 1
            if ((getline line < st) > 0) {
                n = split(line, a, " ")
                if (n >= 12) {
                    tick = a[1] + 0; prev = a[2] + 0; hint = a[3]
                    k = a[4] + 0; prevd = a[5] + 0; d = a[6] + 0
                    dat = a[7] + 0; above = a[8] + 0; almost = a[9] + 0
                    lp = a[10] + 0; ph = a[11] + 0; est = a[12] + 0
                }
            }
            close(st)
            gz_bps = 17000000
            raw_bps = 22500000
            gz += 0; raw += 0; gz_read += 0; raw_out += 0; phase += 0
            down += 0; up += 0
            if (gz <= 0) work = (raw / raw_bps) * 1.03
            else work = gz / gz_bps + raw / raw_bps
            if (work < 0.001) work = 0.001
            if (phase <= 1) done = gz_read / gz_bps
            else done = gz / gz_bps + raw_out / raw_bps
            if (done < 0) done = 0
            tick++
            inst = done - prevd
            prevd = done
            if (tick > 15) {
                if (inst < 0.2) inst = 0.2
                if (inst > 3.0) inst = 3.0
                k = k + (inst - k) / 16
                if (k < 0.05) k = 0.05
            }
            eta = (work - done) / k
            if (eta < 0) eta = 0
            mins = eta / 60
            raw_min = int(mins)
            if (raw_min + 0 < mins) raw_min++
            if (almost) {
                if (eta > 120) almost = 0
            } else if (tick > 15 && eta <= 60) {
                almost = 1
            }
            if (tick <= 15) {
                hint = "est:" est
            } else if (almost) {
                hint = "almost"
            } else {
                if (raw_min < d && (tick - dat) >= down) {
                    d = d - 1
                    dat = tick
                    above = 0
                }
                if (raw_min > d) {
                    if (above == 0) above = tick
                    if ((tick - above) >= up && (tick - dat) >= up) {
                        d = d + 1
                        dat = tick
                        above = tick
                    }
                } else {
                    above = 0
                }
                if (d < 1) d = 1
                hint = "left:" d
            }
            pct = int(100 * done / work)
            if (pct < 0) pct = 0
            # mutation-anchor: check-pct-max
            if (pct > 99) pct = 99
            # mutation-anchor: check-pct-max-end
            # mutation-anchor: check-pct-mono
            if (pct < prev) pct = prev
            # mutation-anchor: check-pct-mono-end
            changed = (pct != prev || hint != a[3]) ? 1 : 0
            if (tick == 1) changed = 0
            phase_changed = (phase != ph) ? 1 : 0
            prev = pct
            ph = phase
            printf "%s %s %s %s %s %s %s %s %s %s %s %s\n", \
                tick, prev, hint, k, prevd, d, dat, above, almost, lp, ph, est \
                > st
            close(st)
            printf "%d %s %d %d %d %d\n", tick, hint, phase + 0, changed, phase_changed, lp
        }
    ') || return 0
    set -- $_tk_out
    [ $# -ge 6 ] || return 0
    _tk_tick=$1
    _tk_hint=$2
    _tk_ph=$3
    _tk_chg=$4
    _tk_pch=$5
    _tk_lp=$6
    _tk_pct=$(awk '{ print $2 }' "$PF_WORK/chk.tick")
    pf_checking_write_status running "$_tk_pct" "$_tk_hint" "$_tk_ph" ""
    _tk_do=0
    if [ "$_tk_chg" = 1 ] || [ "$_tk_pch" = 1 ]; then
        _tk_do=1
    fi
    _tk_since=$((_tk_tick - _tk_lp))
    # mutation-anchor: check-repaint-gap
    if [ "$_tk_since" -lt 2 ] && [ "$_tk_pch" != 1 ]; then
        _tk_do=0
    fi
    # mutation-anchor: check-repaint-gap-end
    if [ -f "$PF_WORK/chk.joined" ] && [ "$_tk_lp" = 0 ]; then
        _tk_do=1
    fi
    # mutation-anchor: check-paint-after-join
    if [ ! -f "$PF_WORK/chk.joined" ]; then
        _tk_do=0
    fi
    # mutation-anchor: check-paint-after-join-end
    if [ "$_tk_do" = 1 ]; then
        # pf_ui is a shell function. nice(1) cannot exec it. The job is
        # already niced, and the ticker drops to 10 when the shell allows it.
        pf_ui --checking "$_tk_ph" "$_tk_pct" "$_tk_hint" || true
        printf 'paint %s %s %s\n' "$_tk_ph" "$_tk_pct" "$_tk_hint" >> "$PF_WORK/chk.paints"
        awk -v t="$_tk_tick" '{ $10 = t; print }' "$PF_WORK/chk.tick" \
            > "$PF_WORK/chk.tick.tmp"
        mv -f "$PF_WORK/chk.tick.tmp" "$PF_WORK/chk.tick"
    fi
}

pf_checking_ticker_start() {
    if [ -f "$PF_WORK/chk.ticker" ]; then
        return 0
    fi
    (
        while :; do
            sleep 1
            pf_checking_tick_once || true
        done
    ) &
    _tk_pid=$!
    printf '%s\n' "$_tk_pid" > "$PF_WORK/chk.ticker"
    # $$ is the parent shell in a subshell, so renice the recorded pid.
    # A job already at 19 cannot move back to 10; that failure is ignored.
    if command -v renice >/dev/null 2>&1; then
        renice -n 10 -p "$_tk_pid" >/dev/null 2>&1 || true
    fi
}

pf_check_kill_tree() {
    _kt=$1
    [ -n "$_kt" ] || return 0
    if [ -r "/proc/$_kt/task/$_kt/children" ]; then
        for _kc in $(cat "/proc/$_kt/task/$_kt/children" 2>/dev/null); do
            pf_check_kill_tree "$_kc"
        done
    fi
    kill -TERM "$_kt" 2>/dev/null || true
}

pf_checking_ticker_stop() {
    _ts=
    # mutation-anchor: check-ticker-stop
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.ticker" ]; then
        IFS= read -r _ts < "$PF_WORK/chk.ticker" || _ts=
        if [ -n "$_ts" ]; then
            pf_check_kill_tree "$_ts"
            kill -KILL "$_ts" 2>/dev/null || true
            wait "$_ts" 2>/dev/null || true
        fi
        rm -f "$PF_WORK/chk.ticker"
    fi
    # mutation-anchor: check-ticker-stop-end
    return 0
}

pf_checking_final() {
    _fn_state=$1
    _fn_code=${2:-}
    pf_checking_ticker_stop || true
    if [ "$_fn_state" = pass ]; then
        # mutation-anchor: check-success-100
        pf_checking_write_status pass 100 done 2 ""
        # mutation-anchor: check-success-100-end
    else
        _fn_pct=0
        _fn_hint=est:1
        _fn_ph=1
        if [ -f "$PF_WORK/chk.tick" ]; then
            _fn_pct=$(awk '{ print $2 }' "$PF_WORK/chk.tick")
            _fn_hint=$(awk '{ print $3 }' "$PF_WORK/chk.tick")
            _fn_ph=$(awk '{ print $11 }' "$PF_WORK/chk.tick")
        fi
        pf_checking_write_status fail "$_fn_pct" "$_fn_hint" "$_fn_ph" "$_fn_code"
    fi
}

pf_check_job_alive() {
    _ja=
    [ -n "${PF_WORK:-}" ] || return 1
    [ -f "$PF_WORK/chk.pgid" ] || return 1
    IFS= read -r _ja < "$PF_WORK/chk.pgid" || return 1
    [ -n "$_ja" ] || return 1
    kill -0 "$_ja" 2>/dev/null
}

# Prints one word: pass, fail, running, none. A second line is the code
# when the word is fail.
pf_check_result() {
    _cr=
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.result" ]; then
        IFS= read -r _cr < "$PF_WORK/chk.result" || _cr=
        case $_cr in
            pass)
                printf '%s\n' pass
                return 0
                ;;
            "fail E-21"|"fail E-22")
                printf '%s\n' fail
                printf '%s\n' "${_cr#fail }"
                return 0
                ;;
        esac
    fi
    if pf_check_job_alive; then
        printf '%s\n' running
        return 0
    fi
    printf '%s\n' none
}

# Continue a group that was stopped for the consent-1 paint, and drop the
# Group ids are read from a file. Signal one only when it is a decimal
# pid greater than 1, not this shell, a descendant of this shell, and
# the leader of its own group. The leading dash is added only then.
# Applets: cat and kill, plus /proc. Both are in the image busybox.
if [ -z "${PF_OWN_ROOT:-}" ]; then
    PF_OWN_ROOT=$$
fi

_pf_ck_shape() {
    case ${1:-} in
        ''|*[!0-9]*|0*|1|???????????*) return 1 ;;
    esac
    if [ "$1" = "$$" ] || [ "$1" = "$PF_OWN_ROOT" ]; then
        return 1
    fi
    if [ "$1" -le 1 ]; then
        return 1
    fi
    return 0
}

_pf_ck_fields() {
    _ck_pid=$1
    _ck_stat=$(cat "/proc/${_ck_pid}/stat" 2>/dev/null) || return 1
    _ck_rest=${_ck_stat##*)}
    # shellcheck disable=SC2086
    set -- $_ck_rest
    [ "$#" -ge 4 ] || return 1
    printf '%s %s %s\n' "$2" "$3" "$4"
}

_pf_ck_descendant() {
    _ck_cur=$1
    _ck_n=0
    while [ "$_ck_n" -lt 32 ]; do
        _ck_n=$((_ck_n + 1))
        _ck_fields=$(_pf_ck_fields "$_ck_cur") || return 1
        # shellcheck disable=SC2086
        set -- $_ck_fields
        _ck_pp=$1
        case $_ck_pp in
            ''|*[!0-9]*) return 1 ;;
        esac
        if [ "$_ck_pp" = "$$" ] || [ "$_ck_pp" = "$PF_OWN_ROOT" ]; then
            return 0
        fi
        if [ "$_ck_pp" -le 1 ]; then
            return 1
        fi
        if [ "$_ck_cur" = "$_ck_pp" ]; then
            return 1
        fi
        _ck_cur=$_ck_pp
    done
    return 1
}

_pf_ck_leader() {
    _ck_id=$1
    _ck_fields=$(_pf_ck_fields "$_ck_id") || return 1
    # shellcheck disable=SC2086
    set -- $_ck_fields
    [ "$2" = "$_ck_id" ] || [ "$3" = "$_ck_id" ]
}

_pf_ck_sig_ok() {
    case ${1:-} in
        HUP|INT|TERM|KILL|STOP|CONT) return 0 ;;
        *) return 1 ;;
    esac
}

pf_check_pid_ok() {
    _pf_ck_shape "${1:-}" || return 1
    _pf_ck_descendant "${1:-}" || return 1
    return 0
}

pf_check_group_ok() {
    _ck_id=${1:-}
    _pf_ck_shape "$_ck_id" || return 1
    _pf_ck_leader "$_ck_id" || return 1
    _pf_ck_descendant "$_ck_id" || return 1
    return 0
}

pf_check_pid_signal() {
    _ck_sig=$1
    _ck_id=${2:-}
    _pf_ck_sig_ok "$_ck_sig" || return 1
    pf_check_pid_ok "$_ck_id" || return 1
    _pf_ck_shape "$_ck_id" || return 1
    kill -"$_ck_sig" "$_ck_id" 2>/dev/null
}

pf_check_group_signal() {
    _ck_sig=$1
    _ck_id=${2:-}
    _pf_ck_sig_ok "$_ck_sig" || return 1
    pf_check_group_ok "$_ck_id" || return 1
    _pf_ck_shape "$_ck_id" || return 1
    case $_ck_id in
        ''|*[!0-9]*|0*|1|???????????*) return 1 ;;
    esac
    kill -"$_ck_sig" -"$_ck_id" 2>/dev/null
}

# sleeper that would continue it later. Safe to call more than once.
pf_check_resume() {
    _cr_pid=
    _cr_pg=
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.contpid" ]; then
        IFS= read -r _cr_pid < "$PF_WORK/chk.contpid" || _cr_pid=
        rm -f "$PF_WORK/chk.contpid"
        if pf_check_pid_ok "$_cr_pid"; then
            pf_check_pid_signal TERM "$_cr_pid" || true
            wait "$_cr_pid" 2>/dev/null || true
        fi
    fi
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.pgid" ]; then
        IFS= read -r _cr_pg < "$PF_WORK/chk.pgid" || _cr_pg=
        if [ -n "$_cr_pg" ]; then
            # mutation-anchor: check-pause-cont
            pf_check_group_signal CONT "$_cr_pg" || true
            # mutation-anchor: check-pause-cont-end
        fi
    fi
    return 0
}

# Stop the job for about 2 seconds so consent-1's first paint is not fighting
# it. The status file stays inside the 5 second stale limit. The sleeper is
# not in the job's process group, so the stop does not freeze the continue.
pf_check_pause_for_paint() {
    _pp_res=
    _pp_pg=
    [ "${PF_CHECK_START:-}" = backup-verified ] || return 0
    pf_check_job_alive || return 0
    _pp_res=$(pf_check_result | awk 'NR==1 { print; exit }')
    [ "$_pp_res" = running ] || return 0
    IFS= read -r _pp_pg < "$PF_WORK/chk.pgid" || return 0
    [ -n "$_pp_pg" ] || return 0
    # mutation-anchor: check-pause-stop
    pf_check_group_signal STOP "$_pp_pg" || return 0
    # mutation-anchor: check-pause-stop-end
    (
        sleep 2
        pf_check_group_signal CONT "$_pp_pg" || true
    ) &
    printf '%s\n' "$!" > "$PF_WORK/chk.contpid"
    return 0
}

pf_check_stop() {
    _cs_pg=
    pf_check_resume || true
    PF_CHECK_STARTED=0
    # mutation-anchor: check-job-stop
    if [ -n "${PF_WORK:-}" ] && [ -f "$PF_WORK/chk.pgid" ]; then
        IFS= read -r _cs_pg < "$PF_WORK/chk.pgid" || _cs_pg=
        if pf_check_group_ok "$_cs_pg"; then
            # A leading dash is the process group. It is added only after
            # pf_check_group_ok has accepted this id.
            pf_check_group_signal TERM "$_cs_pg" || true
            if command -v usleep >/dev/null 2>&1; then
                usleep 100000 2>/dev/null || true
            else
                sleep 1
            fi
            pf_check_group_signal KILL "$_cs_pg" || true
            pf_check_pid_signal KILL "$_cs_pg" || true
            wait "$_cs_pg" 2>/dev/null || true
        fi
    fi
    pf_checking_ticker_stop || true
    if [ -n "${PF_WORK:-}" ]; then
        rm -f "$PF_WORK"/chk.status "$PF_WORK"/chk.status.tmp \
            "$PF_WORK"/chk.result "$PF_WORK"/chk.result.tmp \
            "$PF_WORK"/chk.joined "$PF_WORK"/chk.pgid \
            "$PF_WORK"/chk.reason "$PF_WORK"/chk.phase \
            "$PF_WORK"/chk.tick "$PF_WORK"/chk.tick.tmp \
            "$PF_WORK"/chk.paints "$PF_WORK"/chk.ticker \
            "$PF_WORK"/chk.contpid "$PF_WORK"/chk.joblog "$PF_WORK"/gz1.p \
            "$PF_WORK"/gz.p "$PF_WORK"/zcat.p
    fi
    # mutation-anchor: check-job-stop-end
    return 0
}

pf_on_exit() {
    # mutation-anchor: check-exit-stop
    pf_check_stop || true
    # mutation-anchor: check-exit-stop-end
    return 0
}

pf_check_start() {
    if [ -z "${PF_WORK:-}" ]; then
        # mutation-anchor: check-skip-no-work
        pf_check_skip_log "event=check-skip reason=no-work"
        # mutation-anchor: check-skip-no-work-end
        return 0
    fi
    # mutation-anchor: check-preflight-guard
    if ! command -v target_preflight >/dev/null 2>&1; then
        # mutation-anchor: check-skip-no-preflight
        pf_check_skip_log "event=check-skip reason=no-preflight"
        # mutation-anchor: check-skip-no-preflight-end
        return 0
    fi
    # mutation-anchor: check-preflight-guard-end
    # mutation-anchor: check-tmpfs-guard
    if ! pf_work_is_tmpfs; then
        # mutation-anchor: check-skip-work-not-ram
        pf_check_skip_log "event=check-skip reason=work-not-ram fstype=$(pf_check_skip_fstype)"
        # mutation-anchor: check-skip-work-not-ram-end
        return 0
    fi
    # mutation-anchor: check-tmpfs-guard-end
    if ! command -v setsid >/dev/null 2>&1; then
        # mutation-anchor: check-skip-no-setsid
        pf_check_skip_log "event=check-skip reason=no-setsid"
        # mutation-anchor: check-skip-no-setsid-end
        return 0
    fi
    # mutation-anchor: check-one-job
    if pf_check_job_alive; then
        return 0
    fi
    if [ "${PF_CHECK_STARTED:-0}" = 1 ] && [ -f "$PF_WORK/chk.result" ]; then
        return 0
    fi
    # mutation-anchor: check-one-job-end
    # mutation-anchor: check-drop-stale
    rm -f "$PF_WORK"/chk.status "$PF_WORK"/chk.status.tmp \
        "$PF_WORK"/chk.result "$PF_WORK"/chk.result.tmp \
        "$PF_WORK"/chk.joined \
        "$PF_WORK"/chk.pgid "$PF_WORK"/chk.reason "$PF_WORK"/chk.phase \
        "$PF_WORK"/chk.tick "$PF_WORK"/chk.tick.tmp \
        "$PF_WORK"/chk.paints "$PF_WORK"/chk.ticker \
        "$PF_WORK"/chk.contpid "$PF_WORK"/chk.joblog
    # mutation-anchor: check-drop-stale-end
    export PF_P3 PF_WORK PF_LIB PF_TGT
    [ -n "${PF_UI:-}" ] && export PF_UI
    [ -n "${PF_STREAMSTAT:-}" ] && export PF_STREAMSTAT
    [ -n "${PF_INSTALLER_ROOT:-}" ] && export PF_INSTALLER_ROOT
    [ -n "${PF_INSTALLER_TEST:-}" ] && export PF_INSTALLER_TEST
    [ -n "${PF_P1:-}" ] && export PF_P1
    [ -n "${PF_P2:-}" ] && export PF_P2
    [ -n "${PF_P4:-}" ] && export PF_P4
    [ -n "${PF_LOG:-}" ] && export PF_LOG
    _ck_launch="sh $PF_LIB/check-job.sh"
    if command -v ionice >/dev/null 2>&1 && ionice -c3 true >/dev/null 2>&1; then
        _ck_launch="ionice -c3 $_ck_launch"
    fi
    if command -v nice >/dev/null 2>&1 && nice -n 19 true >/dev/null 2>&1; then
        _ck_launch="nice -n 19 $_ck_launch"
    elif command -v nice >/dev/null 2>&1; then
        _ck_launch="nice -n 10 $_ck_launch"
    fi
    # mutation-anchor: check-nice
    # shellcheck disable=SC2086
    setsid $_ck_launch </dev/null >>"$PF_WORK/chk.joblog" 2>&1 &
    _ck_pid=$!
    # mutation-anchor: check-nice-end
    printf '%s\n' "$_ck_pid" > "$PF_WORK/chk.pgid"
    PF_CHECK_STARTED=1
    return 0
}

pf_verify_die() {
    _vd=${1:-${PF_VERIFY_CODE:-E-22}}
    case $_vd in
        E-21|E-21.*) _vd=E-21.01 ;;
        E-22|E-22.*) _vd=E-22.01 ;;
        *) _vd=E-22.01 ;;
    esac
    pf_check_stop || true
    if [ "$_vd" = E-21.01 ]; then
        pf_die E-21.01 "The backup on this card failed its last check." \
            "Write the installer onto the card again, then start again."
    fi
    pf_die E-22.01 "The backup on this card is missing or incomplete." \
        "Write the installer onto the card again, then start again."
}

pf_checking_paint() {
    _cp_phase=$1
    _cp_pct=$2
    _cp_hint=$3
    _cp_dump=${PF_SCREEN:-}
    set -- --checking "$_cp_phase" "$_cp_pct" "$_cp_hint"
    if [ -n "$_cp_dump" ]; then
        set -- "$@" --dump "$_cp_dump"
    fi
    pf_ui "$@" || true
}

# Cheap manifest checks, then the background result or a foreground read.
# Returns 0 only when the backup checked out. target_apply stays outside.
pf_consent_install_gate() {
    if ! pf_preflight_cheap; then
        pf_verify_die "${PF_VERIFY_CODE:-E-22}"
    fi
    _cg_res=$(pf_check_result | awk 'NR==1 { print; exit }')
    _cg_code=$(pf_check_result | awk 'NR==2 { print; exit }')
    if [ "$_cg_res" = pass ]; then
        return 0
    fi
    # mutation-anchor: check-install-needs-pass
    if [ "$_cg_res" = fail ]; then
        pf_verify_die "${_cg_code:-E-22}"
    fi
    # mutation-anchor: check-install-needs-pass-end
    if [ "$_cg_res" = running ] || pf_check_job_alive; then
        : > "$PF_WORK/chk.joined"
        # mutation-anchor: check-no-wallclock
        while :; do
            _cg_res=$(pf_check_result | awk 'NR==1 { print; exit }')
            _cg_code=$(pf_check_result | awk 'NR==2 { print; exit }')
            if [ "$_cg_res" = pass ]; then
                pf_checking_paint done 100 done
                sleep 2
                return 0
            fi
            if [ "$_cg_res" = fail ]; then
                pf_verify_die "${_cg_code:-E-22}"
            fi
            if ! pf_check_job_alive; then
                break
            fi
            sleep 1
        done
        # mutation-anchor: check-no-wallclock-end
    fi
    pf_check_stop || true
    if [ "${PF_CHECK_UI_PAINTED:-0}" != 1 ]; then
        pf_checking_load_sizes
        _cg_n=$(pf_check_est_minutes "$PF_CHECK_RAW_BYTES" "$PF_CHECK_GZ_BYTES")
        pf_checking_paint 1 0 "est:${_cg_n}"
    fi
    : > "$PF_WORK/chk.joined"
    pf_checking_init
    pf_checking_ticker_start
    if ! target_preflight; then
        pf_checking_ticker_stop || true
        pf_verify_die "${PF_VERIFY_CODE:-E-22}"
    fi
    pf_checking_ticker_stop || true
    pf_checking_paint done 100 done
    sleep 2
    return 0
}
