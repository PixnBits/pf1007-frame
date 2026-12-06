# shellcheck shell=sh
# Signal only a process this shell started.
#
# A group id is signaled only when it is a decimal pid greater than 1,
# not this shell, a descendant of this shell, and the leader of its own
# group (pgid or sid equals the id). The leading dash is added only
# after those checks. A positive signal uses the same shape and
# descendant checks and never adds a dash.

if [ -z "${PF_OWN_ROOT:-}" ]; then
    PF_OWN_ROOT=$$
fi

_pf_og_shape() {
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

# Prints "ppid pgrp session" from /proc/<pid>/stat. The command name can
# contain spaces; the last ")" ends it.
_pf_og_fields() {
    _og_pid=$1
    _og_stat=$(cat "/proc/${_og_pid}/stat" 2>/dev/null) || return 1
    _og_rest=${_og_stat##*)}
    # shellcheck disable=SC2086
    set -- $_og_rest
    [ "$#" -ge 4 ] || return 1
    printf '%s %s %s\n' "$2" "$3" "$4"
}

_pf_og_descendant() {
    _og_cur=$1
    _og_n=0
    while [ "$_og_n" -lt 32 ]; do
        _og_n=$((_og_n + 1))
        _og_fields=$(_pf_og_fields "$_og_cur") || return 1
        # shellcheck disable=SC2086
        set -- $_og_fields
        _og_pp=$1
        case $_og_pp in
            ''|*[!0-9]*) return 1 ;;
        esac
        if [ "$_og_pp" = "$$" ] || [ "$_og_pp" = "$PF_OWN_ROOT" ]; then
            return 0
        fi
        if [ "$_og_pp" -le 1 ]; then
            return 1
        fi
        if [ "$_og_cur" = "$_og_pp" ]; then
            return 1
        fi
        _og_cur=$_og_pp
    done
    return 1
}

_pf_og_leader() {
    _og_id=$1
    _og_fields=$(_pf_og_fields "$_og_id") || return 1
    # shellcheck disable=SC2086
    set -- $_og_fields
    [ "$2" = "$_og_id" ] || [ "$3" = "$_og_id" ]
}

_pf_og_sig_ok() {
    case ${1:-} in
        HUP|INT|TERM|KILL|STOP|CONT) return 0 ;;
        *) return 1 ;;
    esac
}

pf_own_pid_ok() {
    _pf_og_shape "${1:-}" || return 1
    _pf_og_descendant "${1:-}" || return 1
    return 0
}

pf_own_group_ok() {
    _og_id=${1:-}
    _pf_og_shape "$_og_id" || return 1
    _pf_og_leader "$_og_id" || return 1
    _pf_og_descendant "$_og_id" || return 1
    return 0
}

pf_own_pid_signal() {
    _og_sig=$1
    _og_id=${2:-}
    _pf_og_sig_ok "$_og_sig" || return 1
    pf_own_pid_ok "$_og_id" || return 1
    _pf_og_shape "$_og_id" || return 1
    kill -"$_og_sig" "$_og_id" 2>/dev/null
}

pf_own_group_signal() {
    _og_sig=$1
    _og_id=${2:-}
    _pf_og_sig_ok "$_og_sig" || return 1
    pf_own_group_ok "$_og_id" || return 1
    _pf_og_shape "$_og_id" || return 1
    case $_og_id in
        ''|*[!0-9]*|0*|1|???????????*) return 1 ;;
    esac
    kill -"$_og_sig" -"$_og_id" 2>/dev/null
}

# Existence check. Signal 0, and only after the group checks above.
pf_own_group_alive() {
    _og_id=${1:-}
    pf_own_group_ok "$_og_id" || return 1
    _pf_og_shape "$_og_id" || return 1
    kill -0 -"$_og_id" 2>/dev/null
}
