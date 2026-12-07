# shellcheck shell=sh
# Temp directories and temp files for tests and test tools.
#
#   PF_TMP_HELPER=$ROOT/tests/lib/tmpclean.sh
#   # shellcheck disable=SC1090
#   . "$PF_TMP_HELPER"
#   d=$(mktemp -d "${TMPDIR:-/tmp}/name.XXXXXX")
#   pf_tmp_register "$d"
#
# Set PF_TMP_HELPER to this file before sourcing it. A shell script that
# lives outside the repository has no other way to tell a dash script where
# this file is, and the sentinel has to source it.
#
# pf_tmp_register records the directory or regular file and removes it on
# EXIT, on INT (exit 130), TERM (exit 143), and HUP (exit 129), and if the
# shell is killed. Call it in the same shell that created the path, right
# after mktemp. Do not register a path you did not just create.
#
# An earlier trap is kept. It runs before the path is removed, so it can
# still read the directory (unmount, copy a log). Removal follows. The
# EXIT trap does not call exit, so the status of the original exit stays.
# On INT, TERM, and HUP the previous action for that signal runs first.
# If EXIT is still the handler installed here, the signal handler then
# exits and that EXIT trap does the removal. If a later trap replaced
# EXIT, the signal handler removes the paths itself and then exits. A
# detached sentinel also removes the paths after SIGKILL, after `trap -`,
# or after a replaced EXIT trap. It polls about four times a second and
# exits once the owner is gone.
#
# The sentinel refuses an empty path, "/", a trailing slash, a symlink,
# a path with ".." or whitespace, anything that is not a directory or a
# regular file, and anything whose physical path is not under
# ${TMPDIR:-/tmp} or /tmp. PF_TMP_OWNER_PID, when set before the first
# register, is the pid the sentinel watches instead of $$.
#
# Dash does not run an EXIT trap when TERM or HUP kills the shell and no
# trap is set for that signal. Bash does. A trap that only names EXIT is
# not enough on /bin/sh.
#
# A non-interactive shell that is entered with SIGHUP already ignored
# cannot install a HUP trap. HUP then does not exit, and the directory
# stays until a later EXIT, INT, or TERM, or until the sentinel runs
# after a hard kill. EXIT, INT (exit 130), and TERM (exit 143) cleanup
# still run.
#
# Dash clears traps in a subshell. Bash keeps them. A subshell that
# registers a path therefore sees these handlers already installed and
# must not chain them: chaining pf_tmp_on_exit calls it again until the
# shell crashes. The caller's own earlier trap still runs in the caller.
#
# A subshell does not share this shell's traps. Paths it registers are
# removed when that subshell exits, and the registry line is dropped.
# If the subshell is killed before its EXIT trap runs, the path stays
# on the registry for the main shell's sentinel.
#
# A function that prints a temp path for $(func) must not lose that
# path on the way out. Call pf_tmp_arm in the caller first (so the
# registry and the sentinel belong to the caller), register inside the
# function, and call pf_tmp_handoff on the path after it is ready and
# before printing it. A failure before the handoff still removes the
# path. The bookkeeping files are removed by the process that created
# them, including a subshell that created its own registry.

# Group-signal guard for tests. Not used by the sentinel.
if [ -n "${PF_TMP_HELPER:-}" ]; then
    _pf_own_group_sh=$(CDPATH='' cd -- "$(dirname "$PF_TMP_HELPER")" && pwd)/own_group.sh
    # shellcheck disable=SC1090
    . "$_pf_own_group_sh"
fi

# Append one validated path to the registry and arm handlers once.
pf_tmp_register() {
    _pf_reg_path=$1
    if ! pf_tmp_path_ok "$_pf_reg_path"; then
        return 1
    fi
    if ! pf_tmp_ensure_registry; then
        return 1
    fi
    if [ -f "$PF_TMP_REGISTRY" ] && grep -F -x -q -- "$_pf_reg_path" "$PF_TMP_REGISTRY"; then
        :
    else
        printf '%s\n' "$_pf_reg_path" >> "$PF_TMP_REGISTRY" || return 1
    fi
    pf_tmp_note_own "$_pf_reg_path" || return 1
    pf_tmp_install_traps
    pf_tmp_start_sentinel
    return 0
}

# Remove registered paths. A subshell removes only paths it registered.
# Safe to call more than once. Does not delete the registry file.
pf_tmp_cleanup() {
    if [ -z "${PF_TMP_REGISTRY:-}" ] || [ ! -f "$PF_TMP_REGISTRY" ]; then
        return 0
    fi
    pf_tmp_set_real
    if [ "$_pf_real" != "$$" ]; then
        pf_tmp_cleanup_own || true
        return 0
    fi
    pf_tmp_consume_registry "$PF_TMP_REGISTRY" || true
    return 0
}

# Drop the registry after the last cleanup of the process that created it.
# A subshell that inherited the caller's registry must not unlink it.
pf_tmp_shutdown() {
    pf_tmp_cleanup || true
    pf_tmp_set_real
    if [ -n "${PF_TMP_REGISTRY_OWNER:-}" ]; then
        if [ "$PF_TMP_REGISTRY_OWNER" != "$_pf_real" ]; then
            return 0
        fi
    elif [ "$_pf_real" != "$$" ]; then
        return 0
    fi
    if [ -n "${PF_TMP_REGISTRY:-}" ]; then
        rm -f -- "$PF_TMP_REGISTRY" "$PF_TMP_REGISTRY.sen" "$PF_TMP_REGISTRY.trap" \
            "$PF_TMP_REGISTRY".own.* || true
    fi
    return 0
}

# Read registry file $1 and remove each path that still passes the checks.
pf_tmp_consume_registry() {
    _pf_reg_file=$1
    if [ ! -f "$_pf_reg_file" ]; then
        return 0
    fi
    while IFS= read -r _pf_one || [ -n "${_pf_one:-}" ]; do
        if [ -n "${_pf_one:-}" ]; then
            pf_tmp_safe_rm "$_pf_one" || true
        fi
    done < "$_pf_reg_file"
    : > "$_pf_reg_file"
    return 0
}

# Pid of this shell. $$ does not change in a subshell. readlink is a
# separate process, so /proc/self would be readlink's pid, not ours.
# cd is a builtin: /proc/self is this shell. BASHPID is the same on bash.
pf_tmp_set_real() {
    if [ -n "${BASHPID:-}" ]; then
        _pf_real=$BASHPID
        return 0
    fi
    _pf_oldpwd=${PWD:-}
    if ! CDPATH='' cd -P /proc/self 2>/dev/null; then
        _pf_real=$$
        return 0
    fi
    _pf_real=${PWD##*/}
    if [ -n "$_pf_oldpwd" ]; then
        CDPATH='' cd -P -- "$_pf_oldpwd" 2>/dev/null || CDPATH='' cd -P / || true
    fi
    return 0
}

# Record $1 on this process's own list (a subshell must not drop the parent's).
pf_tmp_note_own() {
    pf_tmp_set_real
    _pf_ownf=$PF_TMP_REGISTRY.own.$_pf_real
    printf '%s\n' "$1" >> "$_pf_ownf" || return 1
    return 0
}

pf_tmp_cleanup_own() {
    pf_tmp_set_real
    _pf_ownf=$PF_TMP_REGISTRY.own.$_pf_real
    if [ ! -f "$_pf_ownf" ]; then
        return 0
    fi
    while IFS= read -r _pf_one || [ -n "${_pf_one:-}" ]; do
        if [ -n "${_pf_one:-}" ]; then
            pf_tmp_safe_rm "$_pf_one" || true
            pf_tmp_registry_drop "$_pf_one" || true
        fi
    done < "$_pf_ownf"
    rm -f -- "$_pf_ownf" || true
    return 0
}

# Drop $1 from this process's own-list. Do not delete the path and do
# not drop it from the shared registry. A function that prints a temp
# path from $(func) calls this once the caller must keep the path, so
# the subshell EXIT trap does not delete it. The caller must already
# have called pf_tmp_arm or pf_tmp_register, so the registry is the
# caller's and the sentinel watches the caller. A failure before this
# call still deletes the path when the subshell exits.
pf_tmp_handoff() {
    _pf_hand=$1
    if [ -z "${PF_TMP_REGISTRY:-}" ] || [ -z "${_pf_hand:-}" ]; then
        return 0
    fi
    pf_tmp_set_real
    _pf_ownf=$PF_TMP_REGISTRY.own.$_pf_real
    if [ ! -f "$_pf_ownf" ]; then
        return 0
    fi
    _pf_new=$(mktemp "${TMPDIR:-/tmp}/pf-tmp-ed.XXXXXX") || return 0
    grep -F -x -v -- "$_pf_hand" "$_pf_ownf" > "$_pf_new" || true
    mv -f -- "$_pf_new" "$_pf_ownf" || rm -f -- "$_pf_new"
    return 0
}

# Delete one exact line from the registry. The path itself is not removed.
pf_tmp_registry_drop() {
    _pf_drop=$1
    if [ -z "${PF_TMP_REGISTRY:-}" ] || [ ! -f "$PF_TMP_REGISTRY" ]; then
        return 0
    fi
    _pf_new=$(mktemp "${TMPDIR:-/tmp}/pf-tmp-ed.XXXXXX") || return 0
    grep -F -x -v -- "$_pf_drop" "$PF_TMP_REGISTRY" > "$_pf_new" || true
    mv -f -- "$_pf_new" "$PF_TMP_REGISTRY" || rm -f -- "$_pf_new"
    return 0
}

# Return 0 when $1 may be removed. Does not remove it.
pf_tmp_path_ok() {
    _pf_p=$1
    if [ -z "${_pf_p:-}" ]; then
        return 1
    fi
    case "$_pf_p" in
        /*) ;;
        *) return 1 ;;
    esac
    case "$_pf_p" in
        *[[:space:]]*|/*/) return 1 ;;
    esac
    case "$_pf_p" in
        /|/.|/..) return 1 ;;
        */..|*/../*|../*|*/.|*/./*|./*) return 1 ;;
    esac
    _pf_pfx1=${TMPDIR:-/tmp}
    _pf_pfx2=/tmp
    case "$_pf_pfx1" in
        */) _pf_pfx1=${_pf_pfx1%/} ;;
    esac
    if [ "$_pf_p" = "$_pf_pfx1" ] || [ "$_pf_p" = "$_pf_pfx2" ]; then
        return 1
    fi
    _pf_under=0
    case "$_pf_p" in
        "$_pf_pfx1"/*) _pf_under=1 ;;
    esac
    case "$_pf_p" in
        "$_pf_pfx2"/*) _pf_under=1 ;;
    esac
    if [ "$_pf_under" != 1 ]; then
        return 1
    fi
    if [ -L "$_pf_p" ]; then
        return 1
    fi
    if [ -d "$_pf_p" ]; then
        _pf_phys=$(CDPATH='' cd -P -- "$_pf_p" 2>/dev/null && pwd -P) || return 1
    elif [ -f "$_pf_p" ]; then
        _pf_dir=$(dirname -- "$_pf_p")
        _pf_base=$(basename -- "$_pf_p")
        _pf_realdir=$(CDPATH='' cd -P -- "$_pf_dir" 2>/dev/null && pwd -P) || return 1
        _pf_phys=$_pf_realdir/$_pf_base
    else
        return 1
    fi
    _pf_rp1=$(CDPATH='' cd -P -- "$_pf_pfx1" 2>/dev/null && pwd -P) || return 1
    _pf_rp2=$(CDPATH='' cd -P -- "$_pf_pfx2" 2>/dev/null && pwd -P) || return 1
    case "$_pf_phys" in
        "$_pf_rp1"/*|"$_pf_rp2"/*) ;;
        *) return 1 ;;
    esac
    if [ "$_pf_phys" = "$_pf_rp1" ] || [ "$_pf_phys" = "$_pf_rp2" ]; then
        return 1
    fi
    return 0
}

# Remove $1 only when pf_tmp_path_ok still agrees. Missing paths are fine.
pf_tmp_safe_rm() {
    _pf_rm=$1
    if ! pf_tmp_path_ok "$_pf_rm"; then
        return 0
    fi
    if [ -L "$_pf_rm" ]; then
        return 0
    fi
    if [ -d "$_pf_rm" ]; then
        rm -rf -- "$_pf_rm" || true
    elif [ -f "$_pf_rm" ]; then
        rm -f -- "$_pf_rm" || true
    fi
    return 0
}

pf_tmp_ensure_registry() {
    if [ -n "${PF_TMP_REGISTRY:-}" ] && [ -f "$PF_TMP_REGISTRY" ]; then
        return 0
    fi
    PF_TMP_REGISTRY=$(mktemp "${TMPDIR:-/tmp}/pf-tmp-reg.XXXXXX") || return 1
    : > "$PF_TMP_REGISTRY"
    pf_tmp_set_real
    PF_TMP_REGISTRY_OWNER=$_pf_real
    return 0
}

# Create the registry, install traps, and start the sentinel in this
# shell. Call this before $(func) when func registers a path and then
# pf_tmp_handoff's it. Safe to call more than once.
pf_tmp_arm() {
    if ! pf_tmp_ensure_registry; then
        return 1
    fi
    pf_tmp_install_traps || return 1
    pf_tmp_start_sentinel
    return 0
}

# Print the current action for one signal from a trap(1) dump file.
# Dash prints INT; bash prints SIGINT. Both print: trap -- 'action' NAME
# The dump must be produced by `trap > file` in the shell that owns the traps.
# A command substitution runs in a subshell whose trap list is empty.
pf_tmp_trap_get() {
    _pf_want=$1
    _pf_dump=$2
    awk -v want="$_pf_want" '
function sigmatch(sig) {
    if (want == "INT" && (sig == "INT" || sig == "SIGINT" || sig == "2")) return 1
    if (want == "TERM" && (sig == "TERM" || sig == "SIGTERM" || sig == "15")) return 1
    if (want == "HUP" && (sig == "HUP" || sig == "SIGHUP" || sig == "1")) return 1
    if (want == "EXIT" && (sig == "EXIT" || sig == "0")) return 1
    return 0
}
function anysig(sig,    n, i, w) {
    n = split(sig, w, /[[:space:]]+/)
    for (i = 1; i <= n; i++) if (sigmatch(w[i])) return 1
    return 0
}
function take(s,    q, i, n, c, four, five) {
    q = sprintf("%c", 39)
    # bash embeds a single quote as '\'' . dash embeds it as '"'"' .
    four = q "\\" q q
    five = q "\"" q "\"" q
    i = 1
    n = length(s)
    while (i <= n) {
        c = substr(s, i, 1)
        if (c == q) {
            if (substr(s, i, 5) == five) {
                action = action q
                i += 5
                continue
            }
            if (substr(s, i, 4) == four) {
                action = action q
                i += 4
                continue
            }
            sig = substr(s, i + 1)
            sub(/^[[:space:]]+/, "", sig)
            sub(/[[:space:]]+$/, "", sig)
            if (!done && anysig(sig)) {
                printf "%s", action
                done = 1
            }
            action = ""
            return 1
        }
        action = action c
        i++
    }
    return 0
}
BEGIN { action = ""; done = 0; q = sprintf("%c", 39); prefix = "trap -- " q }
{
    if (!inrec) {
        if (index($0, prefix) == 1) {
            inrec = 1
            if (take(substr($0, length(prefix) + 1))) inrec = 0
        }
    } else {
        action = action "\n"
        if (take($0)) inrec = 0
    }
}
' "$_pf_dump"
}

pf_tmp_capture_prev() {
    _pf_dump=$PF_TMP_REGISTRY.trap
    trap > "$_pf_dump" || return 1
    PF_TMP_PREV_EXIT=$(pf_tmp_trap_get EXIT "$_pf_dump" || true)
    PF_TMP_PREV_INT=$(pf_tmp_trap_get INT "$_pf_dump" || true)
    PF_TMP_PREV_TERM=$(pf_tmp_trap_get TERM "$_pf_dump" || true)
    PF_TMP_PREV_HUP=$(pf_tmp_trap_get HUP "$_pf_dump" || true)
    rm -f -- "$_pf_dump" || true
    # Bash runs a command substitution with the caller's traps still set.
    # Dash clears them. If the inherited action is one of these handlers,
    # chaining it calls the same function until the shell crashes.
    case ${PF_TMP_PREV_EXIT:-} in pf_tmp_on_exit) PF_TMP_PREV_EXIT= ;; esac
    case ${PF_TMP_PREV_INT:-} in pf_tmp_on_int) PF_TMP_PREV_INT= ;; esac
    case ${PF_TMP_PREV_TERM:-} in pf_tmp_on_term) PF_TMP_PREV_TERM= ;; esac
    case ${PF_TMP_PREV_HUP:-} in pf_tmp_on_hup) PF_TMP_PREV_HUP= ;; esac
    return 0
}

pf_tmp_install_traps() {
    pf_tmp_set_real
    if [ "$_pf_real" != "$$" ]; then
        if [ "${PF_TMP_SUB_TRAPS:-}" = 1 ]; then
            return 0
        fi
    elif [ "${PF_TMP_TRAPS_ON:-}" = 1 ]; then
        return 0
    fi
    pf_tmp_capture_prev || return 1
    # shellcheck disable=SC2064
    trap 'pf_tmp_on_exit' EXIT
    trap 'pf_tmp_on_int' INT
    trap 'pf_tmp_on_term' TERM
    trap 'pf_tmp_on_hup' HUP
    if [ "$_pf_real" != "$$" ]; then
        PF_TMP_SUB_TRAPS=1
    else
        PF_TMP_TRAPS_ON=1
    fi
    return 0
}

# 0 when the current EXIT action is still the one installed here.
pf_tmp_exit_is_ours() {
    _pf_act=
    if [ -z "${PF_TMP_REGISTRY:-}" ]; then
        return 1
    fi
    _pf_dump=$PF_TMP_REGISTRY.trap
    trap > "$_pf_dump" 2>/dev/null || return 1
    _pf_act=$(pf_tmp_trap_get EXIT "$_pf_dump" 2>/dev/null || true)
    rm -f -- "$_pf_dump" || true
    [ "$_pf_act" = "pf_tmp_on_exit" ]
}

pf_tmp_run_prev() {
    _pf_prev=$1
    if [ -n "${_pf_prev:-}" ]; then
        eval "$_pf_prev" || true
    fi
}

pf_tmp_on_exit() {
    if [ -n "${PF_TMP_PREV_EXIT:-}" ]; then
        eval "$PF_TMP_PREV_EXIT" || true
    fi
    pf_tmp_shutdown || true
}

pf_tmp_on_int() {
    pf_tmp_run_prev "${PF_TMP_PREV_INT:-}"
    if pf_tmp_exit_is_ours; then
        exit 130
    fi
    pf_tmp_shutdown || true
    exit 130
}

pf_tmp_on_term() {
    pf_tmp_run_prev "${PF_TMP_PREV_TERM:-}"
    if pf_tmp_exit_is_ours; then
        exit 143
    fi
    pf_tmp_shutdown || true
    exit 143
}

pf_tmp_on_hup() {
    pf_tmp_run_prev "${PF_TMP_PREV_HUP:-}"
    if pf_tmp_exit_is_ours; then
        exit 129
    fi
    pf_tmp_shutdown || true
    exit 129
}

pf_tmp_start_sentinel() {
    if [ "${PF_TMP_SENTINEL_ON:-}" = 1 ]; then
        return 0
    fi
    pf_tmp_set_real
    # A subshell shares the main shell's sentinel. Killing the subshell
    # still leaves its paths on the registry for that sentinel.
    if [ "$_pf_real" != "$$" ]; then
        return 0
    fi
    _pf_owner=${PF_TMP_OWNER_PID:-$$}
    case $_pf_owner in
        ''|*[!0-9]*) return 0 ;;
    esac
    if [ "$_pf_owner" -le 1 ]; then
        return 0
    fi
    _pf_helper=${PF_TMP_HELPER:-}
    if [ -z "$_pf_helper" ] || [ ! -f "$_pf_helper" ]; then
        return 0
    fi
    _pf_sen=$PF_TMP_REGISTRY.sen
    cat > "$_pf_sen" << 'EOF'
#!/bin/sh
owner=$1
reg=$2
helper=$3
while kill -0 "$owner" 2>/dev/null; do
    sleep 0.25
done
PF_TMP_HELPER=$helper
# shellcheck disable=SC1090
. "$helper"
if [ -f "$reg" ]; then
    pf_tmp_consume_registry "$reg" || true
fi
rm -f -- "$reg" "$reg".own.* "$reg".trap "$0"
exit 0
EOF
    chmod 700 "$_pf_sen" || return 0
    # setsid -f returns at once and reparents the sleeper, so this shell
    # and any command substitution do not wait for it.
    if setsid -f /bin/true </dev/null >/dev/null 2>&1; then
        setsid -f "$_pf_sen" "$_pf_owner" "$PF_TMP_REGISTRY" "$_pf_helper" \
            </dev/null >/dev/null 2>&1 &
    else
        (trap '' HUP
         "$_pf_sen" "$_pf_owner" "$PF_TMP_REGISTRY" "$_pf_helper" \
             </dev/null >/dev/null 2>&1 &)
    fi
    PF_TMP_SENTINEL_ON=1
    return 0
}

# Resolve this file so the sentinel can source the same checks.
# Prefer PF_TMP_HELPER, then bash's BASH_SOURCE, then a walk from $0.
# dash has no BASH_SOURCE. A script that is not inside this repository
# must set PF_TMP_HELPER before sourcing this file.
_pf_tmp_here=
if [ -z "${PF_TMP_HELPER:-}" ] && [ -n "${BASH_SOURCE:-}" ]; then
    _pf_tmp_here=$(CDPATH='' cd -- "$(dirname "${BASH_SOURCE}")" && pwd)/tmpclean.sh || _pf_tmp_here=
fi
if [ -z "${PF_TMP_HELPER:-}" ] && [ ! -f "${_pf_tmp_here:-}" ]; then
    _pf_walk=$(CDPATH='' cd -- "$(dirname "$0")" && pwd) || _pf_walk=
    while [ -n "$_pf_walk" ] && [ "$_pf_walk" != / ]; do
        if [ -f "$_pf_walk/tests/lib/tmpclean.sh" ]; then
            _pf_tmp_here=$_pf_walk/tests/lib/tmpclean.sh
            break
        fi
        if [ -f "$_pf_walk/tmpclean.sh" ]; then
            _pf_tmp_here=$_pf_walk/tmpclean.sh
            break
        fi
        _pf_walk=$(dirname -- "$_pf_walk")
    done
fi
if [ -z "${PF_TMP_HELPER:-}" ] && [ -n "${_pf_tmp_here:-}" ] && [ -f "$_pf_tmp_here" ]; then
    PF_TMP_HELPER=$_pf_tmp_here
fi
unset _pf_tmp_here _pf_walk
