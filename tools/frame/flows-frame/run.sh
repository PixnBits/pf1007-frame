#!/bin/bash
# shellcheck disable=SC2317 # f_F10 is defined twice; later flows call functions by name
# On-frame flow runner. Configuration, safety rules, and exit codes: README.md
# next to this script.
# Drives docs/flows/FLOWS.md on the frame through the dev-hook socket.
# Each flow starts a fresh dev UI on a RAM copy of the frame config, so seeds
# and app writes never reach SD. Prints PASS/FAIL/PENDING/KNOWN-FAILING/
# UNEXPECTED-PASS per flow and a summary. Never prints secrets.
# REALAP=1 implies RA_DOWN=1 when RA_DOWN is unset, so a Wi-Fi pre-step with
# no ssid passes the guard. An explicit RA_DOWN=0 stays 0.
set -u

# Names set in the environment before this script assigns anything. Restored
# after the config file is sourced so the environment wins.
_pf_env_names=()
_pf_env_vals=()
_pf_save_env() {
  local name=$1
  if [ -n "${!name+x}" ]; then
    _pf_env_names+=("$name")
    _pf_env_vals+=("${!name}")
  fi
}
while IFS= read -r _pf_n; do
  [ -n "${_pf_n}" ] && _pf_save_env "$_pf_n"
done < <(compgen -v PF_FLOWS_ || true)
for _pf_n in REPO TAG LOG REALAP RA_DOWN ONLY; do
  _pf_save_env "$_pf_n"
done
unset _pf_n

_pf_env_has() {
  local i
  [ "${#_pf_env_names[@]}" -eq 0 ] && return 1
  for i in "${!_pf_env_names[@]}"; do
    [ "${_pf_env_names[$i]}" = "$1" ] && return 0
  done
  return 1
}
_pf_restore_env() {
  local i
  [ "${#_pf_env_names[@]}" -eq 0 ] && return 0
  for i in "${!_pf_env_names[@]}"; do
    printf -v "${_pf_env_names[$i]}" '%s' "${_pf_env_vals[$i]}"
  done
}

# MAC -> <mac>: colon, dash, comma, or a word-bounded 12-hex token. Both hex cases.
REDACT_E='s/([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2}/<mac>/g;s/([0-9A-Fa-f]{2}-){5}[0-9A-Fa-f]{2}/<mac>/g;s/([0-9A-Fa-f]{2},){5}[0-9A-Fa-f]{2}/<mac>/g;s/\b[0-9A-Fa-f]{12}\b/<mac>/g'
redact() { sed -E "$REDACT_E"; }

pf_die() {
  echo "!!! $*" | redact >&2
  exit 2
}

usage() {
  cat <<'EOF'
Usage: run.sh [--help] [--print-config | --dry-run] [--config FILE]

Drive docs/flows/FLOWS.md on the frame. With the built-in defaults, frame
commands match the original on-frame runner. See README.md next to this script.

Precedence, highest first:
  1. Environment variables set when run.sh starts
  2. Assignments in the config file
  3. Built-in defaults below

The config file is the first of:
  --config FILE
  $PF_FLOWS_CONF
  ${XDG_CONFIG_HOME:-$HOME/.config}/pf1007/flows-frame.conf  (only if that file exists)

It is a bash file of VAR=value lines and is sourced. A name set in the
environment is copied back after sourcing, so it overrides the file. Names
left unset in both places keep the default. Defaults that mention another
variable are computed from the value that won.

No positional arguments. An unknown option prints this usage and exits 2.
--print-config and --dry-run are the same: resolve, validate, print, exit 0.
They do not create the log directory, open the run log, touch the serial
device, or install traps.

Variables and built-in defaults:
  PF_FLOWS_PF_DIR=$HOME/pf1007
  PF_FLOWS_HELPER_DIR=$PF_FLOWS_PF_DIR/tests/flows-frame
  PF_FLOWS_PFSH=$PF_FLOWS_PF_DIR/bin/pfsh.py
  PF_FLOWS_FBSPLIT=$PF_FLOWS_PF_DIR/pftest/fbsplit.py
  PF_FLOWS_SERIAL=/dev/ttyACM0
  PF_FLOWS_LOG_ROOT=$PF_FLOWS_PF_DIR/logs
  TAG=8052285
  LOG=$PF_FLOWS_LOG_ROOT/flows-$TAG
  REPO=/tmp/pf-test
  REALAP=0
  RA_DOWN=(unset; REALAP=1 uses 1 when this is unset)
  ONLY=(unset; run every flow)
  PF_FLOWS_LAB_SSID=pf1007-lab
  PF_FLOWS_LAB_CON=pf1007-lab-ap
  PF_FLOWS_REALAP_SH=$PF_FLOWS_HELPER_DIR/realap.sh
  PF_FLOWS_REALAP_CONF=$PF_FLOWS_PF_DIR/secrets/realap.conf
  PF_FLOWS_HOME_SSID=(empty; no household pre-run exception)
  PF_FLOWS_SYNO_CONF=$PF_FLOWS_PF_DIR/secrets/hil-synology.conf
  PF_FLOWS_FR_RUN=/tmp/pf1007-run
  PF_FLOWS_FR_HOOKC=/tmp/hookc
  PF_FLOWS_FR_UI=/tmp/pf1007-ui-dev
  PF_FLOWS_FR_CFG=/tmp/pfcfg
  PF_FLOWS_FR_DEVLOG=/tmp/pfdev.log
  PF_FLOWS_FR_WPA_CTRL=/run/wpa_supplicant
  PF_FLOWS_FR_IFACE=wlan0
  PF_FLOWS_FR_CONFIG=/config
  PF_FLOWS_FR_PHOTOS=/data/photos
  PF_FLOWS_FR_WPAGEN=/tmp/wpa-gen-lab.sh
  PF_FLOWS_UI_USER=pf1007

PF_FLOWS_SYNO_CONF is only reported by --print-config. Flows do not read it.
Secret files are never printed; --print-config shows present, absent, or
unreadable. An empty legacy TAG, LOG, REPO, or REALAP is treated as unset.
EOF
}

pf_check_path() {
  local name=$1 val=$2
  local re='^/[A-Za-z0-9._/-]+$'
  [[ "$val" =~ $re ]] || pf_die "$name must match ^/[A-Za-z0-9._/-]+\$ : $val"
}
pf_check_iface() {
  local name=$1 val=$2
  local re='^[A-Za-z0-9._-]+$'
  [[ "$val" =~ $re ]] || pf_die "$name must match ^[A-Za-z0-9._-]+\$ : $val"
}
pf_check_ssid() {
  local name=$1 val=$2 allow_empty=$3
  local re='^[A-Za-z0-9 ._-]{1,32}$'
  if [ -z "$val" ]; then
    [ "$allow_empty" = 1 ] && return 0
    pf_die "$name is empty"
  fi
  case "$val" in
    [[:space:]]*|*[[:space:]]) pf_die "$name has leading or trailing space";;
  esac
  [[ "$val" =~ $re ]] || pf_die "$name must match ^[A-Za-z0-9 _.-]{1,32}\$ with no leading or trailing space: $val"
}

# present: readable. unreadable: non-empty but not readable. otherwise absent.
# Only test -r and test -s, so this never reads file contents.
pf_file_state() {
  local f=$1
  if [ -r "$f" ]; then
    printf '%s (present)' "$f"
  elif [ -s "$f" ]; then
    printf '%s (unreadable)' "$f"
  else
    printf '%s (absent)' "$f"
  fi
}
pf_helper_state() {
  local f=$1
  if [ -r "$f" ]; then
    printf '%s (present)' "$f"
  else
    printf '%s (absent)' "$f"
  fi
}

pf_print_config() {
  local serial_state=absent
  [ -e "$PF_FLOWS_SERIAL" ] && serial_state=present
  {
    printf 'LOG=%s\n' "$LOG"
    printf 'ONLY=%s\n' "${ONLY-}"
    printf 'PF_FLOWS_FBSPLIT=%s\n' "$PF_FLOWS_FBSPLIT"
    printf 'PF_FLOWS_FR_CFG=%s\n' "$PF_FLOWS_FR_CFG"
    printf 'PF_FLOWS_FR_CONFIG=%s\n' "$PF_FLOWS_FR_CONFIG"
    printf 'PF_FLOWS_FR_DEVLOG=%s\n' "$PF_FLOWS_FR_DEVLOG"
    printf 'PF_FLOWS_FR_HOOKC=%s\n' "$PF_FLOWS_FR_HOOKC"
    printf 'PF_FLOWS_FR_IFACE=%s\n' "$PF_FLOWS_FR_IFACE"
    printf 'PF_FLOWS_FR_PHOTOS=%s\n' "$PF_FLOWS_FR_PHOTOS"
    printf 'PF_FLOWS_FR_RUN=%s\n' "$PF_FLOWS_FR_RUN"
    printf 'PF_FLOWS_FR_UI=%s\n' "$PF_FLOWS_FR_UI"
    printf 'PF_FLOWS_FR_WPA_CTRL=%s\n' "$PF_FLOWS_FR_WPA_CTRL"
    printf 'PF_FLOWS_FR_WPAGEN=%s\n' "$PF_FLOWS_FR_WPAGEN"
    printf 'PF_FLOWS_HELPER_DIR=%s\n' "$PF_FLOWS_HELPER_DIR"
    printf 'PF_FLOWS_HOME_SSID=%s\n' "$PF_FLOWS_HOME_SSID"
    printf 'PF_FLOWS_LAB_CON=%s\n' "$PF_FLOWS_LAB_CON"
    printf 'PF_FLOWS_LAB_SSID=%s\n' "$PF_FLOWS_LAB_SSID"
    printf 'PF_FLOWS_LOG_ROOT=%s\n' "$PF_FLOWS_LOG_ROOT"
    printf 'PF_FLOWS_PFSH=%s\n' "$PF_FLOWS_PFSH"
    printf 'PF_FLOWS_PF_DIR=%s\n' "$PF_FLOWS_PF_DIR"
    printf 'PF_FLOWS_REALAP_CONF=%s\n' "$(pf_file_state "$PF_FLOWS_REALAP_CONF")"
    printf 'PF_FLOWS_REALAP_SH=%s\n' "$PF_FLOWS_REALAP_SH"
    printf 'PF_FLOWS_SERIAL=%s\n' "$PF_FLOWS_SERIAL"
    printf 'PF_FLOWS_SYNO_CONF=%s\n' "$(pf_file_state "$PF_FLOWS_SYNO_CONF")"
    printf 'PF_FLOWS_UI_USER=%s\n' "$PF_FLOWS_UI_USER"
    printf 'RA_DOWN=%s\n' "${RA_DOWN-}"
    printf 'REALAP=%s\n' "$REALAP"
    printf 'REPO=%s\n' "$REPO"
    printf 'TAG=%s\n' "$TAG"
    if [ -n "$_pf_cfg_path" ]; then
      printf 'helper_config=%s\n' "$_pf_cfg_path"
    else
      printf 'helper_config=(none)\n'
    fi
    printf 'helper_pfsh=%s\n' "$(pf_helper_state "$PF_FLOWS_PFSH")"
    printf 'helper_realap=%s\n' "$(pf_helper_state "$PF_FLOWS_REALAP_SH")"
    printf 'helper_serial=%s (%s)\n' "$PF_FLOWS_SERIAL" "$serial_state"
    printf 'helper_targets=%s\n' "$(pf_helper_state "$PF_FLOWS_HELPER_DIR/targets.tsv")"
    printf 'helper_xy=%s\n' "$(pf_helper_state "$PF_FLOWS_HELPER_DIR/xy.py")"
  } | LC_ALL=C sort
}

_pf_default_order=(
  PF_FLOWS_PF_DIR
  PF_FLOWS_HELPER_DIR
  PF_FLOWS_PFSH
  PF_FLOWS_FBSPLIT
  PF_FLOWS_SERIAL
  PF_FLOWS_LOG_ROOT
  PF_FLOWS_LAB_SSID
  PF_FLOWS_LAB_CON
  PF_FLOWS_REALAP_SH
  PF_FLOWS_REALAP_CONF
  PF_FLOWS_HOME_SSID
  PF_FLOWS_SYNO_CONF
  PF_FLOWS_FR_RUN
  PF_FLOWS_FR_HOOKC
  PF_FLOWS_FR_UI
  PF_FLOWS_FR_CFG
  PF_FLOWS_FR_DEVLOG
  PF_FLOWS_FR_WPA_CTRL
  PF_FLOWS_FR_IFACE
  PF_FLOWS_FR_CONFIG
  PF_FLOWS_FR_PHOTOS
  PF_FLOWS_FR_WPAGEN
  PF_FLOWS_UI_USER
  TAG
  LOG
  REPO
  REALAP
)
_pf_apply_one_default() {
  case "$1" in
    PF_FLOWS_PF_DIR) PF_FLOWS_PF_DIR=$HOME/pf1007;;
    PF_FLOWS_HELPER_DIR) PF_FLOWS_HELPER_DIR=$PF_FLOWS_PF_DIR/tests/flows-frame;;
    PF_FLOWS_PFSH) PF_FLOWS_PFSH=$PF_FLOWS_PF_DIR/bin/pfsh.py;;
    PF_FLOWS_FBSPLIT) PF_FLOWS_FBSPLIT=$PF_FLOWS_PF_DIR/pftest/fbsplit.py;;
    PF_FLOWS_SERIAL) PF_FLOWS_SERIAL=/dev/ttyACM0;;
    PF_FLOWS_LOG_ROOT) PF_FLOWS_LOG_ROOT=$PF_FLOWS_PF_DIR/logs;;
    PF_FLOWS_LAB_SSID) PF_FLOWS_LAB_SSID=pf1007-lab;;
    PF_FLOWS_LAB_CON) PF_FLOWS_LAB_CON=pf1007-lab-ap;;
    PF_FLOWS_REALAP_SH) PF_FLOWS_REALAP_SH=$PF_FLOWS_HELPER_DIR/realap.sh;;
    PF_FLOWS_REALAP_CONF) PF_FLOWS_REALAP_CONF=$PF_FLOWS_PF_DIR/secrets/realap.conf;;
    PF_FLOWS_HOME_SSID) PF_FLOWS_HOME_SSID=;;
    PF_FLOWS_SYNO_CONF) PF_FLOWS_SYNO_CONF=$PF_FLOWS_PF_DIR/secrets/hil-synology.conf;;
    PF_FLOWS_FR_RUN) PF_FLOWS_FR_RUN=/tmp/pf1007-run;;
    PF_FLOWS_FR_HOOKC) PF_FLOWS_FR_HOOKC=/tmp/hookc;;
    PF_FLOWS_FR_UI) PF_FLOWS_FR_UI=/tmp/pf1007-ui-dev;;
    PF_FLOWS_FR_CFG) PF_FLOWS_FR_CFG=/tmp/pfcfg;;
    PF_FLOWS_FR_DEVLOG) PF_FLOWS_FR_DEVLOG=/tmp/pfdev.log;;
    PF_FLOWS_FR_WPA_CTRL) PF_FLOWS_FR_WPA_CTRL=/run/wpa_supplicant;;
    PF_FLOWS_FR_IFACE) PF_FLOWS_FR_IFACE=wlan0;;
    PF_FLOWS_FR_CONFIG) PF_FLOWS_FR_CONFIG=/config;;
    PF_FLOWS_FR_PHOTOS) PF_FLOWS_FR_PHOTOS=/data/photos;;
    PF_FLOWS_FR_WPAGEN) PF_FLOWS_FR_WPAGEN=/tmp/wpa-gen-lab.sh;;
    PF_FLOWS_UI_USER) PF_FLOWS_UI_USER=pf1007;;
    TAG) TAG=8052285;;
    LOG) LOG=$PF_FLOWS_LOG_ROOT/flows-$TAG;;
    REPO) REPO=/tmp/pf-test;;
    REALAP) REALAP=0;;
    *) pf_die "internal: no default for $1";;
  esac
}
_pf_apply_all_defaults() {
  local name
  for name in "${_pf_default_order[@]}"; do
    _pf_apply_one_default "$name"
  done
}
# Recompute defaults that neither the environment nor the config file set,
# in dependency order, so HELPER_DIR follows the PF_DIR that actually won.
_pf_redefault() {
  local name explicitly
  for name in "${_pf_default_order[@]}"; do
    explicitly=0
    _pf_env_has "$name" && explicitly=1
    [ -n "${_pf_cfg_set[$name]-}" ] && explicitly=1
    if [ "$explicitly" = 0 ]; then
      _pf_apply_one_default "$name"
    fi
    case "$name" in
      TAG|LOG|REPO|REALAP)
        if [ -z "${!name:-}" ]; then
          _pf_apply_one_default "$name"
        fi
        ;;
    esac
  done
}
declare -A _pf_cfg_set=()
_pf_mark_assignments() {
  local line name
  while IFS= read -r line || [ -n "$line" ]; do
    line=${line%$'\r'}
    while [[ "$line" == [[:space:]]* ]]; do
      line=${line#?}
    done
    case "$line" in
      ''|\#*) continue;;
    esac
    if [[ "$line" =~ ^(export[[:space:]]+)?([A-Za-z_][A-Za-z0-9_]*)= ]]; then
      name=${BASH_REMATCH[2]}
      _pf_cfg_set["$name"]=1
    fi
  done < "$1"
}
pf_map_add() {
  [ "$1" = "$2" ] && return 0
  _pf_map_from+=("$1")
  _pf_map_to+=("$2")
  _pf_map_on=1
}

_pf_print=0
_pf_help=0
_pf_cfg_cli=""
while [ $# -gt 0 ]; do
  case "$1" in
    --help) _pf_help=1; shift;;
    --print-config|--dry-run) _pf_print=1; shift;;
    --config)
      [ $# -ge 2 ] || { usage >&2; exit 2; }
      _pf_cfg_cli=$2
      shift 2;;
    --config=*)
      _pf_cfg_cli=${1#--config=}
      [ -n "$_pf_cfg_cli" ] || { usage >&2; exit 2; }
      shift;;
    --)
      shift
      [ $# -eq 0 ] || { usage >&2; exit 2; }
      ;;
    -*) usage >&2; exit 2;;
    *) usage >&2; exit 2;;
  esac
done
if [ "$_pf_help" = 1 ]; then
  usage
  exit 0
fi

_pf_cfg_path=""
if [ -n "$_pf_cfg_cli" ]; then
  _pf_cfg_path=$_pf_cfg_cli
elif [ -n "${PF_FLOWS_CONF:-}" ]; then
  _pf_cfg_path=$PF_FLOWS_CONF
else
  _pf_xdg=${XDG_CONFIG_HOME:-$HOME/.config}/pf1007/flows-frame.conf
  if [ -f "$_pf_xdg" ]; then
    _pf_cfg_path=$_pf_xdg
  fi
fi
if [ -n "$_pf_cfg_path" ] && { [ ! -f "$_pf_cfg_path" ] || [ ! -r "$_pf_cfg_path" ]; }; then
  pf_die "config file is missing or not readable: $_pf_cfg_path"
fi

# Defaults first so the file can mention them, then the environment, then the
# file, then the environment again. Untouched dependents are recomputed last.
_pf_apply_all_defaults
_pf_restore_env
if [ -n "$_pf_cfg_path" ]; then
  _pf_mark_assignments "$_pf_cfg_path"
  _pf_pwd=$PWD
  _pf_ifs=$IFS
  _pf_opts=$(set +o)
  # shellcheck disable=SC1090 # config path is chosen at runtime
  source "$_pf_cfg_path" || pf_die "failed to source config: $_pf_cfg_path"
  IFS=$_pf_ifs
  # shellcheck disable=SC1090 # restoring this script's own set +o output
  eval "$_pf_opts"
  set -u
  cd -- "$_pf_pwd" || pf_die "cannot return to the starting directory"
  _pf_restore_env
fi
_pf_redefault
if [ "$REALAP" = 1 ] && [ -z "${RA_DOWN+x}" ]; then
  RA_DOWN=1
fi

pf_check_path PF_FLOWS_FR_RUN "$PF_FLOWS_FR_RUN"
pf_check_path PF_FLOWS_FR_HOOKC "$PF_FLOWS_FR_HOOKC"
pf_check_path PF_FLOWS_FR_UI "$PF_FLOWS_FR_UI"
pf_check_path PF_FLOWS_FR_CFG "$PF_FLOWS_FR_CFG"
pf_check_path PF_FLOWS_FR_DEVLOG "$PF_FLOWS_FR_DEVLOG"
pf_check_path PF_FLOWS_FR_WPA_CTRL "$PF_FLOWS_FR_WPA_CTRL"
pf_check_path PF_FLOWS_FR_CONFIG "$PF_FLOWS_FR_CONFIG"
pf_check_path PF_FLOWS_FR_PHOTOS "$PF_FLOWS_FR_PHOTOS"
pf_check_path PF_FLOWS_FR_WPAGEN "$PF_FLOWS_FR_WPAGEN"
pf_check_iface PF_FLOWS_FR_IFACE "$PF_FLOWS_FR_IFACE"
pf_check_ssid PF_FLOWS_LAB_SSID "$PF_FLOWS_LAB_SSID" 0
pf_check_ssid PF_FLOWS_HOME_SSID "$PF_FLOWS_HOME_SSID" 1
[ -z "$PF_FLOWS_HOME_SSID" ] || [ "$PF_FLOWS_HOME_SSID" != "$PF_FLOWS_LAB_SSID" ] || pf_die "PF_FLOWS_HOME_SSID must differ from PF_FLOWS_LAB_SSID"
[[ "$PF_FLOWS_UI_USER" =~ ^[A-Za-z][A-Za-z0-9_-]*$ ]] || pf_die "PF_FLOWS_UI_USER must match ^[A-Za-z][A-Za-z0-9_-]*\$ : $PF_FLOWS_UI_USER"
_pf_ui_base=${PF_FLOWS_FR_UI%/}
_pf_ui_base=${_pf_ui_base##*/}
[ -n "$_pf_ui_base" ] || pf_die "PF_FLOWS_FR_UI has an empty program name"

_pf_map_on=0
_pf_map_from=()
_pf_map_to=()
_pf_lab_hex=$(printf '%s' "$PF_FLOWS_LAB_SSID" | LC_ALL=C od -An -v -tx1 | LC_ALL=C tr -d ' \t\n')
[ -n "$_pf_lab_hex" ] || pf_die "could not hex-encode PF_FLOWS_LAB_SSID"
if [ "$PF_FLOWS_LAB_SSID" = pf1007-lab ] && [ "$_pf_lab_hex" != 7066313030372d6c6162 ]; then
  pf_die "internal: hex for pf1007-lab did not match the built-in ssid_hex literal"
fi
_pf_home_hex=
if [ -n "$PF_FLOWS_HOME_SSID" ]; then
  _pf_home_hex=$(printf '%s' "$PF_FLOWS_HOME_SSID" | LC_ALL=C od -An -v -tx1 | LC_ALL=C tr -d ' \t\n')
fi
# Longest default literal first. pf1007-ui-dev is the pidof name and is a
# suffix of the UI path, so the full path is rewritten before the bare name.
# Sentinels in fsh stop a new value from being rewritten by a later literal.
# /config is not a substring of --config-dir or /tmp/pfcfg.
pf_map_add "ssid_hex=7066313030372d6c6162" "ssid_hex=${_pf_lab_hex}"
pf_map_add /run/wpa_supplicant "$PF_FLOWS_FR_WPA_CTRL"
pf_map_add /tmp/wpa-gen-lab.sh "$PF_FLOWS_FR_WPAGEN"
pf_map_add /tmp/pf1007-ui-dev "$PF_FLOWS_FR_UI"
pf_map_add /tmp/pf1007-run "$PF_FLOWS_FR_RUN"
pf_map_add /tmp/pfdev.log "$PF_FLOWS_FR_DEVLOG"
pf_map_add pf1007-ui-dev "$_pf_ui_base"
pf_map_add /data/photos "$PF_FLOWS_FR_PHOTOS"
pf_map_add /tmp/pfcfg "$PF_FLOWS_FR_CFG"
pf_map_add /tmp/hookc "$PF_FLOWS_FR_HOOKC"
pf_map_add pf1007-lab "$PF_FLOWS_LAB_SSID"
pf_map_add /config "$PF_FLOWS_FR_CONFIG"
pf_map_add wlan0 "$PF_FLOWS_FR_IFACE"

H=$PF_FLOWS_HELPER_DIR
SER=$LOG/serial.log
T=$H/targets.tsv
S=$PF_FLOWS_FR_RUN/dev-hook.sock
KF=$REPO/tests/flows/known-failing.txt
FL=$REPO/docs/flows/FLOWS.md

if [ "$_pf_print" = 1 ]; then
  pf_print_config | redact
  exit 0
fi

if [ "$PF_FLOWS_SERIAL" != /dev/ttyACM0 ]; then
  if [ ! -r "$PF_FLOWS_PFSH" ] || ! grep -q PFSH_TTY "$PF_FLOWS_PFSH"; then
    pf_die "PF_FLOWS_SERIAL is $PF_FLOWS_SERIAL but $PF_FLOWS_PFSH does not honour PFSH_TTY (pfsh.py pins /dev/ttyACM0 and has no device option)"
  fi
fi
if [ ! -c "$PF_FLOWS_SERIAL" ]; then
  pf_die "PF_FLOWS_SERIAL is not a character device: $PF_FLOWS_SERIAL"
fi
export PFSH_TTY=$PF_FLOWS_SERIAL
export PF_FLOWS_LAB_CON PF_FLOWS_LAB_SSID PF_FLOWS_REALAP_CONF
mkdir -p "$LOG/fbshots"
exec 3>>"$LOG/run.log"
log() { echo "$(date +%T) $*" | redact >&3; }
# pfsh.py drops the whole send when any stdin line is >= 550 chars. Fail here instead of sending.
# Snippets keep their default literals. When a setting differs, rewrite those
# literals longest-first through sentinels, then run the 550 guard on the result.
fsh() {
  local line n bad=0 s=$1 i tok
  local -a hold=()
  if [ "$_pf_map_on" = 1 ]; then
    for i in "${!_pf_map_from[@]}"; do
      tok=$'\x1e'"$i"$'\x1f'
      hold+=("$tok")
      s=${s//"${_pf_map_from[$i]}"/"$tok"}
    done
    for i in "${!hold[@]}"; do
      s=${s//"${hold[$i]}"/"${_pf_map_to[$i]}"}
    done
  fi
  while IFS= read -r line || [ -n "$line" ]; do
    n=${#line}
    if [ "$n" -ge 550 ]; then echo "!!! fsh line too long ($n chars)" >&2; bad=1; fi
  done <<<"$s"
  [ "$bad" = 1 ] && return 1
  timeout 150 python3 "$PF_FLOWS_PFSH" -t "${2:-60}" -l "$SER" <<<"$s" | redact
}
# in-place rewrite of the three run logs (sed -i -E). serial.log is written by pfsh, not by log().
ra_scrub() { local f; for f in run.log serial.log wifi-guard.log; do [ -f "$LOG/$f" ] && sed -i -E "$REDACT_E" "$LOG/$f"; done; }
q='"screen":"[^"]*"'; pick() { grep -ao "$q" | tail -1 | cut -d'"' -f4; }
# One word for /bin/sh. An embedded ' is written as '\'' .
pf_sh_sq() {
  local s=$1
  s=${s//\'/\'\\\'\'}
  printf "'%s'" "$s"
}
# hookc as the UI user. accept keeps only that uid, so the root serial shell
# must su. Each argv is quoted for the serial shell and again for the UI shell.
pf_hook_sh() {
  local body="" a
  body=$(pf_sh_sq "$PF_FLOWS_FR_HOOKC")
  for a in "$@"; do
    body+=" $(pf_sh_sq "$a")"
  done
  printf 'su -s /bin/sh %s -c %s' "$(pf_sh_sq "$PF_FLOWS_UI_USER")" "$(pf_sh_sq "$body")"
}
hk() {
  local a b
  a=$(pf_hook_sh "$S" "$1")
  b=$(pf_hook_sh "$S" query)
  fsh "$a | grep -q ok || echo HOOKERR
sleep ${2:-0.8}
$b" | tee >(grep -q '^HOOKERR.\?$' && log "hook err: ${1%% *}") | pick
}
scr() { fsh "$(pf_hook_sh "$S" query)" | pick; }
# shellcheck disable=SC2053 # $2 is a glob (02*, 05*, 06a*)
is() { [[ "$1" == $2 || "$1" == $2-* || "$1" == ${2}[dt] || "$1" == ${2}[dt]-* ]]; }
CUR=""; PORT=0
xy() { local s; for s in "$CUR" 03-wifi-password 03-wifi-password-symbols 06k-synology-keyboard 06kp-synology-password; do
  [ "$PORT" = 1 ] && break; awk -F'\t' -v s="$s" -v n="$1" '$1==s&&$2==n{print $3, $4; f=1; exit} END{exit !f}' "$T" && return 0; done
  REPO=$REPO python3 "$H/xy.py" "$CUR" "$1" "$PORT"; }
tap() { local p; CUR=$(scr); p=$(xy "$1") || { WHY="no target $1 on $CUR"; log "$WHY"; return 1; }; CUR=$(hk "tap $p" "${2:-0.8}"); log "tap $1 ($p) -> $CUR"; }
key() { CUR=$(hk "key POWER $1" 1); log "key $1 -> $CUR"; }
cmd() { CUR=$(hk "$1" "${2:-0.8}"); log "$1 -> $CUR"; }
# text is queued by the hook; one byte per pump, so wait ~0.15 s/char
txt() { CUR=$(hk "text $1" "$(awk -v n=${#1} 'BEGIN{print 1+n*0.15}')"); log "text <${#1} chars> -> $CUR"; }
want() { local i; for i in $(seq 1 "${2:-5}"); do CUR=$(scr); is "$CUR" "$1" && return 0; sleep 1; done; WHY="want $1 got $CUR"; log "$WHY"; return 1; }
shot() { fsh "stty -echo; echo __FBINFO__ 800,1280 32 3200 tag=$1 ; head -c 4096000 /dev/fb0 > /tmp/fb0.raw; md5sum /tmp/fb0.raw; echo __FB_BEGIN__; gzip -c /tmp/fb0.raw | base64; rm /tmp/fb0.raw; echo __FB_END__; stty echo" 120 > "$LOG/fbshots/$1.log"
  python3 "$PF_FLOWS_FBSPLIT" "$LOG/fbshots/$1.log" "$LOG/fbshots" >&3 && rm -f "$LOG/fbshots/$1.log"; }
# PHD (RAM photo dir, /tmp only) + UICWD: fresh empty dir owned by pf1007, also written to /tmp/pfcfg/photo_dir so `seed photo` resolves to it, never /data
phprep() { case "${PHD:-}" in /tmp/?*) echo "rm -rf $PHD; mkdir -m 700 $PHD; chown $PF_FLOWS_UI_USER:$PF_FLOWS_UI_USER $PHD; echo $PHD > /tmp/pfcfg/photo_dir; chown $PF_FLOWS_UI_USER:$PF_FLOWS_UI_USER /tmp/pfcfg/photo_dir; chmod 600 /tmp/pfcfg/photo_dir;";; esac; }
# A late exit of the old dev UI unlinks the new UI's dev-hook.sock
# (pf_dev_hook_stop, platform/dev_hook.c:1033). The snippet kills the current
# pids and polls kill -0 every 0.2 s (10 s, then kill -9 for 3 s). A zombie is
# reaped so the pid actually disappears. Prints UIKILL ok waited=<s>, UIKILL ok none,
# or UIKILL FAIL. Callers must not start a UI unless uikill returns 0.
uikill_snip() {
  cat <<'EOF'
old=$(pidof pf1007-ui-dev 2>/dev/null || true)
if [ -z "$old" ]; then
echo UIKILL ok none
else
kill $old 2>/dev/null || true
phase=0
i=0
j=0
alive=1
while [ "$alive" = 1 ]; do
alive=0
for p in $old; do
if kill -0 "$p" 2>/dev/null; then
st=$(awk '{ print $3 }' /proc/$p/stat 2>/dev/null || true)
if [ "$st" = Z ]; then wait "$p" 2>/dev/null || true; fi
kill -0 "$p" 2>/dev/null && alive=1
fi
done
if [ "$alive" = 0 ]; then break; fi
if [ "$phase" = 0 ]; then
if [ "$i" -ge 50 ]; then
kill -9 $old 2>/dev/null || true
phase=1
else
sleep 0.2
i=$((i+1))
fi
else
if [ "$j" -ge 15 ]; then break; fi
sleep 0.2
j=$((j+1))
fi
done
if [ "$alive" = 1 ]; then
echo UIKILL FAIL
else
t=$((i+j))
echo UIKILL ok waited=$((t/5)).$(((t%5)*2))
fi
fi
unset old phase i j alive p st t
EOF
}
uikill() {
  local out line
  out=$(fsh "$(uikill_snip)" 30) || true
  line=$(printf '%s\n' "$out" | grep -aE '^UIKILL (ok none|ok waited=[0-9]+\.[0-9]+|FAIL)$' | tail -1)
  case "$line" in
    "UIKILL ok "*) log "$line"; return 0;;
  esac
  WHY="old UI pid did not exit"
  log "$WHY"
  echo "!!! $WHY" >&2
  return 1
}
# fresh dev UI on a RAM config copy; $1 = PF_DEV_SEED (optional)
# Keep wpa-reapply. Deleting it changes its stat; the watcher then reconfigures from the new /config copy (no lab).
uistart() {
  local prep
  fsh "$(pf_hook_sh "$S" "fault clear") >/dev/null 2>&1" 30 >/dev/null || return 1
  uikill || return 1
  fsh "rm -rf /tmp/pfcfg
cp -a /config /tmp/pfcfg
for e in /tmp/pf1007-run/* /tmp/pf1007-run/.[!.]*; do
[ \"\$e\" = /tmp/pf1007-run/wpa-reapply ] || rm -rf \"\$e\"
done
mkdir -p -m 700 /tmp/pf1007-run
chown $PF_FLOWS_UI_USER:$PF_FLOWS_UI_USER /tmp/pf1007-run
chmod 700 /tmp/pf1007-run" 30 >/dev/null || return 1
  prep=$(phprep)
  [ -n "$prep" ] && { fsh "$prep" 30 >/dev/null || return 1; }
  fsh "cd ${UICWD:-/}
su -s /bin/sh $PF_FLOWS_UI_USER -c 'PF_RUN_DIR=/tmp/pf1007-run PF_DEV_SEED=\"${1:-}\" exec /tmp/pf1007-ui-dev --config-dir /tmp/pfcfg --photo-dir ${PHD:-/data/photos} ${2:-}' >> /tmp/pfdev.log 2>&1 < /dev/null &
sleep 7
$(pf_hook_sh "$S" query)" 60 >/dev/null || return 1
  PORT=0; CUR=$(scr); log "uistart seed=${1:-none} ${2:-} -> $CUR"; [ -n "$CUR" ]; }
# fake reboot: stop the UI and start it again on the same /tmp/pfcfg ($1 = seconds before the first query)
# shellcheck disable=SC2120 # $1 sleep seconds and $2 seed are optional; callers omit them
uirelaunch() {
  uikill || return 1
  fsh "rm -f /tmp/pf1007-run/priv-*
su -s /bin/sh $PF_FLOWS_UI_USER -c 'PF_RUN_DIR=/tmp/pf1007-run PF_DEV_SEED=\"${2:-}\" exec /tmp/pf1007-ui-dev --config-dir /tmp/pfcfg --photo-dir /data/photos' >> /tmp/pfdev.log 2>&1 < /dev/null &
sleep ${1:-7}
$(pf_hook_sh "$S" query)" 60 >/dev/null
  CUR=$(scr); log "relaunch -> $CUR"; }
# fake the root daemon: ack the UI's next priv-request (RAM run dir only; nothing reboots or powers off)
privack() { fsh "for i in 1 2 3 4 5 6 7 8; do [ -f /tmp/pf1007-run/priv-request ] && break; sleep 0.5; done; cat /tmp/pf1007-run/priv-request | tr '\\n' ' '; echo; id=\$(sed -n 's/^id=//p' /tmp/pf1007-run/priv-request); printf 'id=%s\\nresult=ok\\n' \$id > /tmp/pf1007-run/priv-ack.t && mv /tmp/pf1007-run/priv-ack.t /tmp/pf1007-run/priv-ack" 30 | grep -a 'verb=' | tail -1; }
# one-finger long-press (hook `hold X Y MS`)
hold() { local p; CUR=$(scr); p=$(xy "$1") || { WHY="no target $1 on $CUR"; log "$WHY"; return 1; }; CUR=$(hk "hold $p ${2:-2200}" "$(awk -v m="${2:-2200}" 'BEGIN{print m/1000+0.8}')"); log "hold $1 ($p) ${2:-2200} ms -> $CUR"; }
# live Wi-Fi guard: wpa_state, exact ssid as x+hex, and saved-network count (never psk or MAC).
# The leading x is a word char, so redact's \b 12-hex MAC rule cannot rewrite a 6-byte SSID.
wsnap() { fsh "$(cat <<'WSNAP'
W='wpa_cli -p /run/wpa_supplicant -i wlan0'
s=$($W status)
st=$(printf '%s\n' "$s" | sed -n '/^wpa_state=/{s/^wpa_state=//;p;q;}')
ss=$(printf '%s\n' "$s" | sed -n '/^ssid=/{p;q;}')
n=$($W list_networks | tail -n +2 | grep -c .)
if [ -n "$ss" ]; then
h=$(printf '%s' "${ss#ssid=}" | od -An -v -tx1 | tr -d ' \n')
printf 'WS wpa_state=%s ssid_hex=x%s nets=%s\n' "$st" "$h" "$n"
else
printf 'WS wpa_state=%s nets=%s\n' "$st" "$n"
fi
WSNAP
)" 30 | grep -a '^WS ' | tail -1 | cut -c4-; }
# ssid_hex from a wsnap line. Strip one leading x and lowercase. Empty when the field is absent or the value has no leading x.
ws_hex() {
  local rest=${1-}
  case " $rest " in
    *" ssid_hex="*) ;;
    *) return 0;;
  esac
  rest=${rest#*ssid_hex=}
  rest=${rest%% *}
  case "$rest" in
    x*) rest=${rest#x};;
    *) rest=;;
  esac
  printf '%s' "$rest" | tr 'A-F' 'a-f'
}
# 0 only when that hex equals the lab, or the non-empty home, in either letter case. No leading x means no match.
ws_is() {
  local got want
  case "${1-}" in
    lab) want=${_pf_lab_hex-};;
    home) want=${_pf_home_hex-};;
    *) return 1;;
  esac
  [ -n "$want" ] || return 1
  got=$(ws_hex "${2-}")
  [ -n "$got" ] || return 1
  [ "$got" = "$(printf '%s' "$want" | tr 'A-F' 'a-f')" ]
}
# Log text: ssid=<lab>, ssid=(home), or ssid=(other). The x-prefixed hex is not logged.
ws_show() {
  local line=${1-} pre rest val after repl
  case " $line " in
    *" ssid_hex="*) ;;
    *) printf '%s\n' "$line"; return 0;;
  esac
  if ws_is lab "$line"; then
    repl="ssid=$PF_FLOWS_LAB_SSID"
  elif ws_is home "$line"; then
    repl='ssid=(home)'
  else
    repl='ssid=(other)'
  fi
  pre=${line%%ssid_hex=*}
  rest=${line#*ssid_hex=}
  val=${rest%% *}
  after=${rest#"$val"}
  printf '%s%s%s\n' "$pre" "$repl" "$after"
}
# hold that sends nothing else on serial (the UI blocks in the priv request until privack answers)
holdq() { local p; CUR=$(scr); p=$(xy "$1") || { WHY="no target $1 on $CUR"; log "$WHY"; return 1; }; fsh "$(pf_hook_sh "$S" "hold $p $2")" >/dev/null; log "hold $1 ($p) $2 ms (no query)"; }
WS0=""
wguard() { local w show; w=$(wsnap); show=$(ws_show "$w"); log "wifi $1: $show"; echo "$(date +%T) $F $1: $show" | redact >> "$LOG/wifi-guard.log"
  [ -z "$w" ] && { echo "!!! WIFI GUARD: no wpa_cli reading ($F $1); stopping" >&2; exit 3; }
  [ -z "$WS0" ] && WS0=$w
  # REALAP: lab SSID always ok. Non-empty PF_FLOWS_HOME_SSID is ok only before the frame has been seen on the lab.
  if [ "${REALAP:-0}" = 1 ]; then [ "${RA_DOWN:-0}" = 1 ] && case " $w " in *" ssid_hex="*) ;; *) return 0;; esac
    if ws_is lab "$w"; then RA_ONLAB=1; return 0; fi
    if [ -n "$PF_FLOWS_HOME_SSID" ] && ws_is home "$w" && [ "${RA_ONLAB:-0}" = 0 ]; then return 0; fi
    if [ -n "$PF_FLOWS_HOME_SSID" ]; then
      echo "!!! WIFI GUARD (REALAP): frame not on $PF_FLOWS_LAB_SSID ($PF_FLOWS_HOME_SSID only allowed pre-run) at $F $1: '$show'; stopping" >&2
    else
      echo "!!! WIFI GUARD (REALAP): frame not on $PF_FLOWS_LAB_SSID at $F $1: '$show'; stopping" >&2
    fi
    exit 3; fi
  [ "$w" = "$WS0" ] || { echo "!!! WIFI GUARD: live Wi-Fi changed at $F $1: '$(ws_show "$WS0")' -> '$show'; stopping" >&2; exit 3; }; }
# hook 8360bea: PF_DEV_SEED=firstboot at startup reaches 01
firstboot() { uistart firstboot "${1:-}"; }
settings() { key long; want 12 || return 1; tap pm.settings || return 1; want 30; }
add06a() { settings || return 1; tap set.sources && want "05*" || return 1; tap add && want 06a || return 1
  tap link && want 06k || return 1; txt "${1:-smithphotos.quickconnect.to/mo/sharing/Xk4pR2mQe}"; tap key.Next; want 06a || return 1
  tap password && want 06kp || return 1; txt "example-share-pw"; tap key.Done; want 06a; }
tbd() { case $1 in F1[6-9]|F2[016]) return 1;; esac; awk -v f="## $1 " 'index($0,f)==1{p=1;next} /^## F/{p=0} p&&/TBD-spec|\[v6\.9\]/{n++} END{exit !n}' "$FL"; }
pend() { WHY="$1"; return 2; }
# ---- flows: 0 pass, 1 fail (WHY), 2 pending (WHY)
# Release, poll for 01-welcome, tap start, then read the burst. Each hookc
# runs as the UI user. $1 and $2 are the start-button coordinates.
f02_hook_body() {
  local x=$1 y=$2 rel qry tapq
  rel=$(pf_hook_sh "$S" release)
  qry=$(pf_hook_sh "$S" query)
  tapq=$(pf_hook_sh "$S" "tap $x $y")
  cat <<EOF
$rel
i=0
r=
while [ "\$i" -lt 150 ]; do
r=\$( $qry )
printf '%s\n' "\$r"
printf '%s\n' "\$r" | grep -q '"screen":"01-welcome"' && break
sleep 0.1
i=\$((i+1))
done
ok=0
printf '%s\n' "\$r" | grep -q '"screen":"01-welcome"' && ok=1
[ "\$ok" = 1 ] && echo F02""POST
[ "\$ok" = 1 ] && $tapq
k=0
while [ "\$k" -lt 20 ]; do
[ "\$ok" = 1 ] && $qry
[ "\$ok" = 1 ] && sleep 0.15
k=\$((k+1))
done
[ "\$ok" = 0 ] && echo F02""NO01
unset i r ok k
EOF
}
# F02 (R23): step 1 02-looking optional (list may fill first); step 2 scanning optional; step 3 list stays off -scanning; step 6 rescan may show -scanning then exact 02-wifi-list; 7-9 secured pf-test-net row; empty hook query fails at once
f_F02() {
  # Boothold keeps the boot splash up so a passive pass should not have run, but
  # a real scan can still fill the list before the first query. Step 1 accepts
  # 02-wifi-list-looking, 02-wifi-list, or 02-wifi-list-scanning in both modes
  # and does not fail when looking was not observed. Release, tap start on the
  # first 01-welcome, and read that burst here. is() treats 02-wifi-list-* as
  # 02-wifi-list, so step 3 compares the id exactly. An empty dev-hook query
  # means the UI is not answering; the step-3 poll and the step-6 rescan fail
  # at once instead of looping.
  # The tty echoes every sent line into the pfsh output; the "" split keeps
  # the echoed marker lines from matching F02POST / F02NO01.
  local p="" x="" y="" body="" out="" post="" raw="" name="" s="" w="" first="" saw=0 st="" bg="" prev="" n=0 bgfail=0
  uistart "firstboot,boothold" || return 1
  case "$CUR" in
    B0*|B1*|01*) log "held $CUR";;
    *) WHY="held screen $CUR (want B0*, B1*, or 01*)"; log "$WHY"; return 1;;
  esac
  cmd "$SCAN"
  cmd "fault wifi connect ok"
  CUR=01-welcome
  p=$(xy start) || { WHY="no target start on $CUR"; log "$WHY"; return 1; }
  read -r x y <<<"$p"
  case "$x$y" in
    ''|*[!0-9]*) WHY="no target start on $CUR (xy '$p')"; log "$WHY"; return 1;;
  esac
  log "start xy $x $y (no query)"
  body=$(f02_hook_body "$x" "$y")
  out=$(fsh "$body" 60) || { WHY="fsh release/tap failed"; log "$WHY"; return 1; }
  case "$out" in
    *F02NO01*) WHY="release did not reach 01-welcome"; log "$WHY"; return 1;;
  esac
  case "$out" in
    *F02POST*) ;;
    *) WHY="release/tap did not run"; log "$WHY"; return 1;;
  esac
  post=${out#*F02POST}
  raw=$(printf '%s\n' "$post" | grep -ao "$q" | cut -d'"' -f4 || true)
  while IFS= read -r name; do
    [ -n "$name" ] || continue
    s+=" $name"
    [ -z "$first" ] && first=$name
    [ "$name" = 02-wifi-list-scanning ] && saw=1
  done <<<"$raw"
  [ -n "$first" ] || { WHY="no screen after tap start"; log "$WHY"; return 1; }
  log "02 states:$s"
  if [ "$first" = 02-wifi-list-looking ]; then
    log "step 1: 02-wifi-list-looking"
  else
    log "step 1: 02-looking not observed (first $first)"
  fi
  if [ "$saw" = 1 ]; then log "step 2: 02-wifi-list-scanning seen"
  else log "step 2: 02-wifi-list-scanning absent"; fi
  want 02-wifi-list 20 || return 1
  if [ "$CUR" != 02-wifi-list ]; then
    for n in $(seq 1 20); do
      sleep 1
      CUR=$(scr)
      [ "$CUR" = 02-wifi-list ] && break
    done
  fi
  [ "$CUR" = 02-wifi-list ] || { WHY="step 3: got $CUR"; log "$WHY"; return 1; }
  for n in $(seq 0 24); do
    st=$(scr)
    if [ -z "$st" ]; then
      WHY="step 3: dev hook query empty (UI not answering; process exited?)"
      log "$WHY"
      return 1
    fi
    [ "$st" = 02-wifi-list-scanning ] && bgfail=1
    [ "$st" != "$prev" ] && bg+=" $st"
    prev=$st
    [ "$n" -lt 24 ] && sleep 0.5
  done
  log "02 states:$bg"
  if [ "$bgfail" = 1 ]; then
    log "background pass returned to 02-wifi-list-scanning"
    if [ -n "$w" ]; then w="$w; background pass returned to 02-wifi-list-scanning"
    else w="background pass returned to 02-wifi-list-scanning"; fi
  fi
  # Still-looking row is only in the 02-wifi-list-scanning layout (query JSON has no row text); exact 02-wifi-list means that row is gone.
  if [ -z "$CUR" ]; then
    WHY="step 6: dev hook query empty before Scan again (UI not answering)"
    log "$WHY"
    return 1
  fi
  tap scan 0.3 || return 1
  saw=0
  [ "$CUR" = 02-wifi-list-scanning ] && saw=1
  for n in $(seq 1 40); do
    if [ -z "$CUR" ]; then
      WHY="step 6: dev hook query empty (UI not answering; process exited?)"
      log "$WHY"
      return 1
    fi
    [ "$CUR" = 02-wifi-list ] && break
    sleep 0.5
    CUR=$(scr)
    [ "$CUR" = 02-wifi-list-scanning ] && saw=1
  done
  if [ "$saw" = 1 ]; then log "step 6: 02-wifi-list-scanning seen"
  else log "step 6: 02-wifi-list-scanning absent"; fi
  [ "$CUR" = 02-wifi-list ] || { WHY="step 6: rescan ended on $CUR"; log "$WHY"; return 1; }
  netrow "$NETSSID"; want 03 || return 1; tap show; want 03 || return 1; txt example-pass-123; tap key.Connect 0.3; is "$CUR" 04 || is "$CUR" 04s || { WHY="Connect -> $CUR (spec 04)"; return 1; }
  want 04s 20 || return 1; [ -n "$w" ] && { WHY="$w; steps 7-9 ok"; return 1; }; return 0; }
f_F05() { uistart || return 1; cmd "fault syno ok"; add06a || return 1; tap connect; want 06s 30 || return 1; cmd "fault clear"; tap continue; want "05*"; }
f_F06() { uistart || return 1; cmd "fault syno wrong_password"; add06a || return 1; tap connect; want 06aw 30 || return 1
  cmd "fault syno ok"; tap password; want 06kp || return 1; txt "example-share-pw"; tap key.Done; want "06a*" || return 1; tap connect; want 06s 30; }
f_F07() { uistart || return 1; cmd "fault syno unreachable"; add06a || return 1; tap connect; want 06e 30 || return 1
  tap retry 0.3; is "$CUR" 06c || is "$CUR" 06e || { WHY="retry on 06e -> $CUR (spec 06c)"; return 1; }; want 06e 30 || return 1
  cmd "fault clear"; tap skip; want "05*"; }
f_F08() { uistart || return 1; cmd "fault clock not_set"; add06a || return 1; tap connect; sleep 5; want 06c 1 || { WHY="clock not set -> $CUR (spec 06c stays busy)"; return 1; }; }
f_F09() { uistart || return 1; cmd "fault syno unreachable"; add06a || return 1; tap connect; want 06e 30 || return 1
  tap edit; want 06a || return 1; tap link; want 06k || return 1; tap back; want 06a; }
f_F10() { uistart || return 1; key long; want 12 || return 1; tap pm.cancel; want 20 || return 1
  key long; want 12 || return 1; sleep 31; want 20 || return 1; key long; want 12 || return 1; key short; want 20 || return 1
  key long; want 12 || return 1; tap pm.settings; want 30 || return 1; WHY="steps 1-6 ok; 7-9 power off not run"; return 2; }
f_F13() { uistart "source synology" || return 1; cmd "fault clear"; settings || return 1; tap set.sources && want 05s || return 1; tap 'src[0]' && want 07 || return 1
  tap check; sleep 3; cmd "fault clear"; tap "done" && want 05s || return 1; tap add && want 06a || return 1; tap back && want 05s || return 1; tap back && want 30; }
f_F15() { uistart || return 1; settings || return 1; tap set.slideshow && want 31 || return 1; tap interval.plus; want 31 || return 1
  tap interval.minus; tap 'shuffle[1]'; tap 'captions[2]'; want 31 || return 1; tap back; want 30; }
f_F22() { uistart || return 1; want 20 || return 1; cmd "hold2 640 399 700 420 1000" 0.4; is "$CUR" 10 || { WHY="two fingers down -> $CUR (spec 10)"; return 1; }
  sleep 1; want 20 || return 1; cmd "hold2 640 399 700 420 3000" 3.6; want 30 || return 1; tap "done"; want 20; }
f_F23() { firstboot || return 1; want 01 || return 1; cmd "fault wifi empty"; tap start 3; want "02*" 10 || return 1
  is "$CUR" 02e || { tap scan 4; }; want 02e 15 || return 1; cmd "fault wifi radio"; tap rescan 4; want 02e 10 || return 1
  cmd "fault clear"; tap rescan 4; want "02*" 10 || return 1; want 02-wifi-list 20 || return 1; tap type-name; is "$CUR" 02 && { WHY="type-name stays on 02 (spec NAME)"; return 1; }; return 0; }
f_F24() { uistart || return 1; add06a "smithphotos.quickconnect"; is "$CUR" 06a-synology-form && tap connect; want 06av 5 || return 1
  local st sc; for st in link_expired:06x relay_down:06r cert_invalid:06f no_wifi:06w self_signed:06t; do
    uistart || return 1; cmd "fault syno ${st%%:*}"; add06a || return 1; tap connect; sc=${st##*:}
    want "$sc" 30 || { WHY="fault ${st%%:*} -> $CUR (spec $sc)"; return 1; }; done; }
f_F25() { uistart "source synology" || return 1; cmd "fault syno cert_invalid"; settings || return 1; tap set.sources; sleep 8; want 05b 10 || return 1; }
f_F26() { firstboot || return 1; want 01 || return 1; tap start 3; want "02*" 10; WHY="08 is only reachable after a Wi-Fi join with a password (on $CUR)"; return 2; }
f_F27() { uistart || return 1; want 20 || return 1; tap zone.centre; want 20t || return 1; tap tap.pause; sleep 9; want 20p 3 || return 1
  tap zone.centre; tap tap.pause; sleep 9; tap zone.next 1; want "20*" || return 1
  cmd "fault wifi down" 3; want 20w 15 || return 1; cmd "fault clear"; cmd "fault syno unreachable"; want 20s 120 || return 1
  cmd "fault clear"; cmd "fault clock night"; tap zone.centre; want 20d 5 || return 1; }
# ---- batch 2 (e162df2): flows the host runner now drives. Join = `fault wifi joined pf-test-net` (status only).
# be_wifi_connect / be_wifi_forget still go to the live wpa_supplicant on frame-dev, so no step taps Connect/Join/Forget.
JOIN="fault wifi joined pf-test-net"
# e23895c: deterministic scan. `fault wifi hidden` injects exactly one WPA2 row (ssid "hidden"); the UI has no hidden-row special case.
SCAN="fault wifi secured pf-test-net"
# a2aaa59 hook: `fault wifi secured <ssid>` = one visible WPA2 row; `query` on 02/36 adds "wifi":[{"i":0,"ssid":"..","sec":1}] (display order).
NETSSID=pf-test-net
# netidx SSID: row index of SSID from the query "wifi" list (empty if absent)
netidx() { fsh "$(pf_hook_sh "$S" query)" | grep -ao '"i":[0-9]*,"ssid":"[^"]*"' | awk -F'"' -v s="$1" '$6==s{sub(/^:/,"",$3); sub(/,$/,"",$3); print $3; exit}'; }  # aic-port: tolerate truncated query JSON
# netrow [SSID]: tap the row whose ssid matches (default $NETSSID); 03 expected for a secured row
netrow() { local s=${1:-$NETSSID} i; i=$(netidx "$s"); [ -n "$i" ] || { CUR=$(scr); WHY="no wifi row ssid=$s on $CUR"; log "$WHY"; return 1; }; log "row ssid=$s -> net[$i]"; tap "net[$i]" 1.5; }
# sec: tap the pf-test-net (REALAP: pf1007-lab) row by query ssid; ok if 03 opens
sec() { netrow "$NETSSID" && is "$CUR" 03; }
# Wi-Fi flows arm `fault wifi connect <mode>` before any Connect/Forget; the password is only example-pass-123 or a wrong one.
WIFI_FLOWS="F01 F02 F03 F04 F14 F26"
# ---- REALAP=1 (opt-in, default off): Wi-Fi join flows use the real AP (./realap.sh, SSID pf1007-lab) instead of fake-wifi hooks.
# `fault wifi connect ok|wrong|unreachable` and $SCAN are not sent; mode is remembered and applied at key.Connect:
#   ok -> type PSK from secrets/realap.conf (logged "<psk>"), wrong -> fixed wrong-pass-999, unreachable -> realap.sh down before Connect, up after.
# REALAP=1 implies RA_DOWN=1 unless RA_DOWN is already set. Explicit RA_DOWN=0 stays 0,
# and the no-ssid Wi-Fi guard stays strict. Unset RA_DOWN becomes 1 (a pre-step may leave no ssid).
REALAP=${REALAP:-0}; RA_MODE=ok; RA_PSK=""
if [ "$REALAP" = 1 ]; then
  RA_DOWN=${RA_DOWN-1}
  : # aic-port copy: no rotate (frame already joined with current PSK)
  RA_PSK=$(sed -n 's/^PSK=//p' "$PF_FLOWS_REALAP_CONF"); [ -n "$RA_PSK" ] || { echo "!!! REALAP: no PSK in realap.conf" >&2; exit 3; }
  log "realap: rotated, $("$PF_FLOWS_REALAP_SH" status)"; SCAN="true"
  _cmd0() { CUR=$(hk "$1" "${2:-0.8}"); log "$1 -> $CUR"; }
  cmd() { case "$1" in "fault wifi connect "*) RA_MODE=${1#"fault wifi connect "}; RA_MODE=${RA_MODE%% *}; log "realap: mode $RA_MODE (fake hook skipped)";; true) log "realap: real scan (no fake row)";; *) _cmd0 "$@";; esac; }
  # password typing: the example password becomes the real PSK; run.log never sees it
  txt() { local t=$1 l=$1; if [ "$t" = example-pass-123 ] && [ "$RA_MODE" = ok ]; then t=$RA_PSK; l="<psk>"; fi
    CUR=$(hk "text $t" "$(awk -v n=${#t} 'BEGIN{print 1+n*0.15}')")
    # shellcheck disable=SC2015 # both arms only log; the redacted arm must stay the true case
    [ "$l" = "<psk>" ] && log "text <psk> -> $CUR" || log "text <${#t} chars> -> $CUR"; }
  _tap0() { local p; CUR=$(scr); p=$(xy "$1") || { WHY="no target $1 on $CUR"; log "$WHY"; return 1; }; CUR=$(hk "tap $p" "${2:-0.8}"); log "tap $1 ($p) -> $CUR"; }
  NETSSID="$PF_FLOWS_LAB_SSID"
  # aic-port rerun2: 4 rows/page; query "i" is the global display index. Page with page.next/prev to i/4, re-check i (list can re-sort), tap net[i%4].
  PG=0; labrow() { local i k=0; while [ $k -lt 6 ]; do i=$(netidx "$PF_FLOWS_LAB_SSID"); [ -n "$i" ] || return 1; local w=$((i/4))
      [ "$w" = "$PG" ] && { echo $((i%4)); return 0; }; if [ "$w" -gt "$PG" ]; then _tap0 page.next 1.2 >/dev/null; PG=$((PG+1)); else _tap0 page.prev 1.2 >/dev/null; PG=$((PG-1)); fi; log "realap: page -> $PG (lab i=$i)"; k=$((k+1)); done; return 1; }
  RA_ROW=""; RA_GUARD=""
  # 0 only for the lab SSID. A household SSID is refused wherever this is asked.
  ra_allowed() { [ "$1" = "$PF_FLOWS_LAB_SSID" ] && return 0; if [ -n "$PF_FLOWS_HOME_SSID" ] && [ "$1" = "$PF_FLOWS_HOME_SSID" ]; then log "realap: $PF_FLOWS_HOME_SSID refused"; fi; return 1; }
  # net[] -> pf1007-lab only on screen 02 or 36. Any other net[] tap (F18's city row) goes to _tap0.
  tap() {
    local r j
    case "$1" in
      'net['*) is "$CUR" 02 || is "$CUR" 36 || { _tap0 "$@"; return; };;
    esac
    case "$1" in
      'net['*) PG=0; j=$(labrow) || { WHY="REALAP: no $PF_FLOWS_LAB_SSID row reachable in query wifi list"; log "$WHY"; CUR=$(scr); return 1; }
        log "realap: $1 -> net[$j] after paging (ssid $PF_FLOWS_LAB_SSID)"; RA_ROW=$PF_FLOWS_LAB_SSID; set -- "net[$j]" "${@:2}";;
    esac
    if [ "$1" = key.Connect ] && ! ra_allowed "$RA_ROW"; then WHY="REALAP guard: Connect refused for ${RA_ROW}"; RA_GUARD=$WHY; log "$WHY"; return 1; fi
    if [ "$1" = key.Connect ] && [ "$RA_MODE" = unreachable ]; then "$PF_FLOWS_REALAP_SH" down >/dev/null; RA_DOWN=1; log "realap: AP down"
      _tap0 "$@"; r=$?; sleep 20; "$PF_FLOWS_REALAP_SH" up >/dev/null; log "realap: AP up"; return $r; fi
    _tap0 "$@"
  }
  # no Forget in v1: disable saved networks only. Never enable, select, or rejoin here.
  # Idle is exactly DISCONNECTED or INACTIVE. SCANNING/ASSOCIATING/COMPLETED keep the row from opening 03.
  ra_disc() { local w end st; fsh "wpa_cli -p /run/wpa_supplicant -i wlan0 disable_network all" >/dev/null
    end=$(( $(date +%s) + 20 )); w=""
    while [ "$(date +%s)" -le "$end" ]; do w=$(wsnap)
      case " $w " in
        *" wpa_state=DISCONNECTED "*|*" wpa_state=INACTIVE "*) log "realap: disconnected (disable_network all) ($(ws_show "$w"))"; return 0;;
      esac
      sleep 1; done
    case " $w " in *" wpa_state="*) st=${w##*wpa_state=}; st=${st%% *};; *) st=${w:-no status};; esac
    WHY="realap: wpa_state=$st after disable_network all ($(ws_show "${w:-no status}"))"; log "$WHY"; return 1; }
  # A saved row is not tappable (ui/app.c row_saved / begin_connect), so the retry needs an unsaved row.
  # RAM /tmp/pfcfg/secrets/wifi.conf only, never /config. Rewrite in place; print counts only.
  ra_unsave() {
    local out lab
    out=$(fsh "$(cat <<'RA_UNSAVE'
(
umask 077
C=/tmp/pfcfg/secrets/wifi.conf
T=$(mktemp /tmp/wc.XXXXXX) || exit 1
trap 'rm -f "$T"' EXIT INT TERM HUP
awk '
function fl() { if (b != "" && !l) printf "%s", b; b="" }
/^network$/ { fl(); b=$0 "\n"; l=0; n=1; next }
n { b=b $0 "\n"; if (tolower($0) == "ssid_hex=7066313030372d6c6162") l=1; next }
{ print }
END { fl() }
' "$C" > "$T" && cat "$T" > "$C"
rm -f "$T"
nets=$(grep -c "^network$" "$C" || true)
lab=$(LC_ALL=C grep -ci "^ssid_hex=7066313030372d6c6162$" "$C" || true)
echo "UNSAVE nets=$nets lab=$lab"
)
RA_UNSAVE
)" 30) || { WHY="realap: unsave failed"; log "$WHY"; return 1; }
    out=$(printf '%s\n' "$out" | grep -a '^UNSAVE ' | tail -1)
    if [[ ! "$out" =~ ^UNSAVE\ nets=[0-9]+\ lab=[0-9]+$ ]]; then
      WHY="realap: unsave failed"; log "$WHY"; return 1
    fi
    log "realap: unsave lab in /tmp/pfcfg: $out"
    lab=${out##*lab=}
    [ "$lab" = 0 ] && return 0
    WHY="realap: lab entry still in RAM wifi.conf ($out)"; log "$WHY"; return 1
  }
  # Post-disconnect lab row: refresh the list, wait until pf1007-lab is queried, tap through net[] (labrow), require 03.
  # 36: Back, 30, set.wifi, 36. 02: re-query only. No enable/select/reconnect.
  ra_labtap_03() { local n=4 a i end
    for a in $(seq 1 $n); do
      CUR=$(scr)
      if is "$CUR" 36; then
        # shellcheck disable=SC2015 # the || arm is the retry, not an else for a failed want
        tap back && want 30 && tap set.wifi && want 36 || { log "realap: labtap $a refresh -> $CUR ($WHY)"; [ "$a" -lt "$n" ] && sleep 2; continue; }
      elif is "$CUR" 02; then
        log "realap: labtap $a re-query on $CUR"
      else
        log "realap: labtap $a on $CUR (not 36 or 02)"; [ "$a" -lt "$n" ] && sleep 2; continue
      fi
      i=""; end=$(( $(date +%s) + 10 ))
      while [ "$(date +%s)" -le "$end" ]; do i=$(netidx "$PF_FLOWS_LAB_SSID"); [ -n "$i" ] && break; sleep 1; done
      if [ -z "$i" ]; then log "realap: labtap $a no $PF_FLOWS_LAB_SSID row on $CUR"; [ "$a" -lt "$n" ] && sleep 2; continue; fi
      tap "net[$i]" 1.5 || { log "realap: labtap $a tap net[$i] -> $CUR ($WHY)"; [ "$a" -lt "$n" ] && sleep 2; continue; }
      is "$CUR" 03 && { log "realap: lab row -> 03 (try $a)"; return 0; }
      log "realap: lab row -> $CUR (try $a, spec 03)"; [ "$a" -lt "$n" ] && sleep 2
    done
    WHY="no 03 on lab row after $n tries (-> $CUR)"; log "$WHY"; return 1; }
  # Exact lab ssid_hex (snapshot value is x then hex), and wpa_state=COMPLETED.
  ra_onlab() { ws_is lab "$1" && case " $1 " in *" wpa_state=COMPLETED "*) return 0;; esac; return 1; }
  # i, ssid, sec from query "wifi" (netidx's truncated-JSON grep, plus sec)
  ra_wifi_rows() { fsh "$(pf_hook_sh "$S" query)" | grep -ao '"i":[0-9]*,"ssid":"[^"]*","sec":[01]' | awk -F'"' '{
      i=$3; sub(/^:/,"",i); sub(/,$/,"",i); sec=$9; sub(/^:/,"",sec); printf "%s\t%s\t%s\n", i, $6, sec}'; }
  ra_other() { local i ssid sec
    while IFS=$'\t' read -r i ssid sec; do
      [ "$ssid" = "$PF_FLOWS_LAB_SSID" ] && continue
      if [ -n "$PF_FLOWS_HOME_SSID" ] && [ "$ssid" = "$PF_FLOWS_HOME_SSID" ]; then ra_allowed "$ssid"; continue; fi
      [ "$sec" = 1 ] || continue
      printf '%s\t%s\n' "$i" "$ssid"; return 0
    done < <(ra_wifi_rows); return 1; }
  # F03 precondition is connected. UI join (txt wrapper types the real PSK); then the F03 steps run.
  ra_f03_join() { local w end; RA_MODE=ok
    uistart || return 1; settings || return 1; tap set.wifi || return 1; want 36 || return 1
    netrow "$NETSSID" || return 1
    is "$CUR" 03 || { WHY="realap: $PF_FLOWS_LAB_SSID row -> $CUR (spec 03)"; log "$WHY"; return 1; }
    txt example-pass-123; tap key.Connect 0.3 || return 1
    end=$(( $(date +%s) + 25 ))
    while [ "$(date +%s)" -le "$end" ]; do CUR=$(scr); if is "$CUR" 04s || is "$CUR" 36; then break; fi; sleep 1; done
    if ! is "$CUR" 04s && ! is "$CUR" 36; then WHY="realap: lab join -> $CUR (spec 04s or 36)"; log "$WHY"; return 1; fi
    # 04s from Settings returns to 36 on its own (no Continue); Back from 36 reaches 30.
    if ! is "$CUR" 36; then want 36 10 || { tap back || return 1; want 36 || return 1; }; fi
    tap back || return 1; want 30 || return 1
    end=$(( $(date +%s) + 30 )); w=""
    while [ "$(date +%s)" -le "$end" ]; do w=$(wsnap); if ra_onlab "$w"; then log "realap: joined $PF_FLOWS_LAB_SSID ($(ws_show "$w"))"; return 0; fi; sleep 1; done
    WHY="realap: $PF_FLOWS_LAB_SSID not COMPLETED ($(ws_show "${w:-no status}"))"; log "$WHY"; return 1; }
  # step 4 once connected: lab row does not open 03. Page like labrow, tap with _tap0, Back, no Connect.
  ra_f03_step4() { local line i ssid k=0 w slot; PG=0
    while [ $k -lt 6 ]; do
      line=$(ra_other) || line=""
      if [ -z "$line" ]; then log "realap: F03 step 4-5 skipped (no other secured row)"; return 0; fi
      i=${line%%$'\t'*}; ssid=${line#*$'\t'}; w=$((i/4))
      if [ "$w" = "$PG" ]; then slot=$((i%4)); RA_ROW=$ssid; log "realap: F03 other row ssid=$ssid -> net[$slot]"
        _tap0 "net[$slot]" 1.5 || return 1
        is "$CUR" 03 || { WHY="realap: other row $ssid -> $CUR (spec 03)"; log "$WHY"; return 1; }
        tap back || return 1; want 36 || return 1; return 0; fi
      if [ "$w" -gt "$PG" ]; then _tap0 page.next 1.2 >/dev/null; PG=$((PG+1)); else _tap0 page.prev 1.2 >/dev/null; PG=$((PG-1)); fi
      log "realap: page -> $PG (other i=$i)"; k=$((k+1)); done
    WHY="REALAP: other secured row not reachable"; log "$WHY"; return 1; }
  ra_f03_done() { local w; w=$(wsnap)
    if ra_onlab "$w"; then log "realap: F03 still $PF_FLOWS_LAB_SSID ($(ws_show "$w"))"; return 0; fi
    WHY="realap: F03 end not $PF_FLOWS_LAB_SSID COMPLETED ($(ws_show "${w:-no status}"))"; log "$WHY"; return 1; }
  # 0 when this flow's pre-step snapshot is acceptable.
  ra_pre_good() {
    local kind=$1 st=$2 lease=$3 ok=$4
    if [ "$kind" = wifi ]; then
      case " $st " in
        *" wpa_state=INACTIVE "*|*" wpa_state=DISCONNECTED "*) return 0;;
      esac
      return 1
    fi
    case " $st " in *" no-gen "*) return 1;; esac
    [ "$ok" -ge 3 ] && [ "$lease" = yes ] || return 1
    # shellcheck disable=SC2254 # validated SSID; the stars are the intended glob
    case " $st " in
      *" wpa_state=COMPLETED "*) case " $st " in *" ssid=$PF_FLOWS_LAB_SSID "*) return 0;; esac;;
    esac
    return 1
  }
  # Stale wpa-reapply is removed here, then 8 s (> 5 s hold-off + 1 s poll) so the watcher
  # reconfigures before the link wait, never inside the flow. One PRE line per call.
  # No argument: wifi when F is in WIFI_FLOWS, otherwise nonwifi (unchanged).
  # $1 forces the kind. `ra_pre nonwifi` is the lab rejoin (lab-append +
  # wpa-gen-lab.sh, which enables only the lab block).
  ra_pre() {
    local kind=nonwifi m=no-marker out rc wpa st lease wsec okn join
    if [ $# -gt 0 ]; then kind=$1
    else grep -qw "$F" <<<"$WIFI_FLOWS" && kind=wifi
    fi
    RA_PRE=""
    out=$(fsh 'if [ -f /tmp/pf1007-run/wpa-reapply ]; then rm -f /tmp/pf1007-run/wpa-reapply; echo MARKER cleared; else echo MARKER none; fi' 20) || rc=$?
    if [ "${rc:-0}" != 0 ] || ! printf '%s\n' "$out" | grep -q '^MARKER '; then
      log "PRE $F $kind no-marker state=fsh-failed lease=no wait=0s"; RA_PRE=fsh-failed; return 1
    fi
    if printf '%s\n' "$out" | grep -q '^MARKER cleared'; then m=marker-cleared; sleep 8; fi
    rc=0
    if [ "$kind" = wifi ]; then
      # Drop lab-append, disable every network, remove pf1007-lab, flush, wait until idle.
      out=$(fsh "$(cat <<'RA_PRE_WIFI'
(
W='wpa_cli -p /run/wpa_supplicant -i wlan0'
rm -f /tmp/lab-append
$W disable_network all >/dev/null
ids=$($W list_networks | awk 'BEGIN{FS="\t"} NR>1 && $2=="pf1007-lab" {print $1}')
for id in $ids; do $W remove_network "$id" >/dev/null; done
ip addr flush dev wlan0
i=0
while [ "$i" -lt 20 ]; do
s=$($W status)
printf '%s\n' "$s" | grep -qx 'wpa_state=INACTIVE' && break
printf '%s\n' "$s" | grep -qx 'wpa_state=DISCONNECTED' && break
sleep 1
i=$((i+1))
done
s=$($W status)
printf '%s\n' "$s" | awk '/^wpa_state=(INACTIVE|DISCONNECTED|SCANNING|COMPLETED|ASSOCIATING|ASSOCIATED|AUTHENTICATING|4WAY_HANDSHAKE|GROUP_HANDSHAKE|INTERFACE_DISABLED)$/ { print "PRESTAT wpa=" substr($0, 11); f=1 } END { if (!f) print "PRESTAT wpa=other" }'
printf '%s\n' "$s" | grep -qFx 'ssid=pf1007-lab' && echo PRESTAT ssid=lab
if ip -4 addr show dev wlan0 | grep -q ' inet '; then echo PRESTAT lease=yes; else echo PRESTAT lease=no; fi
echo PRESTAT wait=$i
)
RA_PRE_WIFI
)" 60) || rc=$?
    else
      # lab-append on. If not COMPLETED on pf1007-lab, regenerate only when wpa-gen-lab.sh
      # is on the frame (it disables every non-lab block). Then a lease stable for 3 s.
      out=$(fsh "$(cat <<'RA_PRE_LINK'
(
W='wpa_cli -p /run/wpa_supplicant -i wlan0'
touch /tmp/lab-append
onlab() {
s=$($W status)
printf '%s\n' "$s" | grep -qFx 'ssid=pf1007-lab' && printf '%s\n' "$s" | grep -qx 'wpa_state=COMPLETED'
}
join=already
if ! onlab; then
if [ -f /tmp/wpa-gen-lab.sh ]; then
/tmp/wpa-gen-lab.sh /config/secrets/wifi.conf /run/wpa/wpa.conf >/dev/null
$W reconfigure >/dev/null
join=rejoined
else
join=no-gen
fi
fi
i=0
ok=0
if [ "$join" != no-gen ]; then
while [ "$i" -lt 60 ]; do
sleep 1
i=$((i+1))
if onlab && ip -4 addr show dev wlan0 | grep -q ' inet '; then
ok=$((ok+1))
[ "$ok" -ge 3 ] && break
else
ok=0
fi
done
fi
s=$($W status)
printf '%s\n' "$s" | awk '/^wpa_state=(INACTIVE|DISCONNECTED|SCANNING|COMPLETED|ASSOCIATING|ASSOCIATED|AUTHENTICATING|4WAY_HANDSHAKE|GROUP_HANDSHAKE|INTERFACE_DISABLED)$/ { print "PRESTAT wpa=" substr($0, 11); f=1 } END { if (!f) print "PRESTAT wpa=other" }'
printf '%s\n' "$s" | grep -qFx 'ssid=pf1007-lab' && echo PRESTAT ssid=lab
if ip -4 addr show dev wlan0 | grep -q ' inet '; then echo PRESTAT lease=yes; else echo PRESTAT lease=no; fi
echo PRESTAT wait=$i
echo PRESTAT ok=$ok
echo PRESTAT join=$join
)
RA_PRE_LINK
)" 130) || rc=$?
    fi
    if [ "${rc:-0}" != 0 ]; then
      log "PRE $F $kind $m state=fsh-failed lease=no wait=0s"; RA_PRE=fsh-failed; return 1
    fi
    wpa=$(printf '%s\n' "$out" | sed -n 's/^PRESTAT wpa=//p' | tail -1)
    case "$wpa" in
      INACTIVE|DISCONNECTED|SCANNING|COMPLETED|ASSOCIATING|ASSOCIATED|AUTHENTICATING|4WAY_HANDSHAKE|GROUP_HANDSHAKE|INTERFACE_DISABLED|other) ;;
      *) wpa=other;;
    esac
    st="wpa_state=$wpa"
    printf '%s\n' "$out" | grep -qx 'PRESTAT ssid=lab' && st="$st ssid=$PF_FLOWS_LAB_SSID"
    join=$(printf '%s\n' "$out" | sed -n 's/^PRESTAT join=//p' | tail -1)
    [ "$join" = no-gen ] && st="$st no-gen"
    lease=$(printf '%s\n' "$out" | sed -n 's/^PRESTAT lease=//p' | tail -1)
    [ "$lease" = yes ] || lease=no
    wsec=$(printf '%s\n' "$out" | sed -n 's/^PRESTAT wait=//p' | tail -1)
    wsec=${wsec%%[!0-9]*}
    [[ "$wsec" =~ ^[0-9]+$ ]] || wsec=0
    okn=$(printf '%s\n' "$out" | sed -n 's/^PRESTAT ok=//p' | tail -1)
    okn=${okn%%[!0-9]*}
    [[ "$okn" =~ ^[0-9]+$ ]] || okn=0
    log "PRE $F $kind $m state=$st lease=$lease wait=${wsec}s"
    ra_pre_good "$kind" "$st" "$lease" "$okn" && return 0
    RA_PRE=$st
    return 1
  }
fi
# REALAP: net[] redirects to the pf1007-lab row only on screen 02 or 36. Other net[] taps are not redirected.
# exit trap (REALAP only): frame stays on the lab SSID. Nothing rejoins a household
# network and nothing restores Wi-Fi afterwards. No PSK redaction (a rotating test
# PSK may be logged). Only brings the AP back up and records the final Wi-Fi state.
# MACs are scrubbed on the way out for REALAP (here) and for every other run (EXIT trap below).
ra_exit() { [ "$REALAP" = 1 ] || return 0; local w
  # nmcli con up on an active connection re-activates it (AP bounce, frame exits SCANNING): only bring it up when not activated.
  "$PF_FLOWS_REALAP_SH" status 2>/dev/null | grep -q '^active=activated ' || { "$PF_FLOWS_REALAP_SH" up >/dev/null 2>&1; log "realap: AP was down, brought up"; }; w=$(wsnap); log "wifi exit: $(ws_show "$w")"; echo "$(date +%T) exit: $(ws_show "$w")" | redact >> "$LOG/wifi-guard.log"
  ra_scrub; }
trap 'ra_exit; [ "${REALAP:-0}" = 1 ] || ra_scrub' EXIT
# F01 steps 1-9 (fresh firstboot UI, empty RAM photo dir) -> 09
f01to09() { firstboot || return 1; want 01 || return 1; cmd "$SCAN"; cmd "fault wifi connect ok"; tap start 3; want "02*" 10 || return 1; want 02-wifi-list 20 || return 1
  netrow "$NETSSID"; is "$CUR" 03 || { WHY="pf-test-net row -> $CUR (spec 03)"; return 1; }
  txt example-pass-123; tap key.Connect 0.3; is "$CUR" 04 || is "$CUR" 04s || { WHY="Connect -> $CUR (spec 04)"; return 1; }; want 04s 20 || return 1
  tap continue; want 05 10 || return 1; tap continue; want 08 10 || return 1; tap continue; want 09 10; }
f_F01() { local PHD=/tmp/pf01ph UICWD=/tmp/pf01 w=""; f01to09 || return 1
  # step 10: no photo cached yet -> start must stay disabled; on a violation note it, redo 1-9 and still check 11-12
  tap start 2; is "$CUR" 09 || { w="step 10: 09 start with no photo -> $CUR (spec disabled, stays 09)"; log "$w; redo 1-9 for 11-12"; f01to09 || return 1; }
  # step 11: #23 hook `seed photo` caches one photo into the RAM photo dir (wide.jpg from UICWD/out/test-photos)
  local e0; e0=$(grep -c "hook err: seed" "$LOG/run.log"); cmd "seed photo" 2; sleep 0.5; [ "$(grep -c "hook err: seed" "$LOG/run.log")" = "$e0" ] || { WHY="${w:+$w; }step 11: seed photo replied err"; return 1; }
  sleep 5; local i; for i in $(seq 1 12); do tap start 2; is "$CUR" 20 && break; is "$CUR" 20e && { want 20 30 && break; WHY="${w:+$w; }step 12: 09 start after seed photo -> 20e, still $CUR after 30 s (spec 20)"; return 1; }; is "$CUR" 09 || { WHY="${w:+$w; }step 12: 09 start -> $CUR (spec 20)"; return 1; }; sleep 2; done
  is "$CUR" 20 || { WHY="${w:+$w; }step 11: start never enabled after seed photo (got $CUR)"; return 1; }
  [ -n "$w" ] && { WHY="$w; steps 11-12 ok (seed photo -> 09 start -> $CUR)"; return 1; }; return 0; }
f_F03() {
  # REALAP only, before the steps below: join pf1007-lab (frame is INACTIVE otherwise, so step 7 ends 20w).
  [ "${REALAP:-0}" = 1 ] && { ra_f03_join || return 1; }
  uistart || return 1; cmd "$SCAN"; cmd "fault wifi connect ok"; settings || return 1; tap set.wifi; want 36 || return 1; tap back; want 30 || return 1
  tap set.wifi; want 36 || return 1
  if [ "${REALAP:-0}" = 1 ]; then ra_f03_step4 || return 1
  else sec || { WHY="pf-test-net row -> $CUR (spec 03)"; return 1; }; tap back; want 36 || return 1; fi
  tap back; want 30 || return 1; want 20 140 || return 1
  if [ "${REALAP:-0}" = 1 ]; then ra_f03_done || return 1; fi; }
f_F04() { firstboot || return 1; want 01 || return 1; cmd "$SCAN"; cmd "fault wifi connect wrong"; tap start 3; want 02-wifi-list 20 || return 1
  netrow "$NETSSID"; is "$CUR" 03 || { WHY="pf-test-net row -> $CUR (spec 03)"; return 1; }
  txt wrong-pass-999; tap key.Connect; want 04e 25 || return 1; tap retry; want 03 || return 1
  cmd "fault wifi connect ok"; local i; for i in $(seq 1 14); do tap key.backspace 0.3; done; txt example-pass-123; tap key.Connect 0.3; want 04s 20 || return 1
  cmd "fault wifi connect wrong"; tap continue; CUR=$(scr); log "after 04s continue -> $CUR"
  # REALAP: second firstboot reopens the list while associated; the connected row would not open 03.
  [ "${REALAP:-0}" = 1 ] && { ra_disc || return 1; }
  firstboot || return 1; cmd "$SCAN"; cmd "fault wifi connect wrong"; tap start 3; want 02-wifi-list 20 || return 1
  if [ "${REALAP:-0}" = 1 ]; then ra_labtap_03 || return 1
  else netrow "$NETSSID"; want 03 || return 1; fi
  txt wrong-pass-999; tap key.Connect; want 04e 25 || return 1; tap other-net; want "02*" || return 1
  netrow "$NETSSID"; want 03 || return 1; txt wrong-pass-999; tap key.Connect; want 04e 25 || return 1; tap back; want "02*"; }
f_F14() { uistart || return 1; cmd "$SCAN"; cmd "fault wifi connect ok 3000"; settings || return 1; tap set.wifi; want 36 || return 1
  tap page.next; tap page.prev; want 36 || return 1; sec || { WHY="pf-test-net row -> $CUR (spec 03)"; return 1; }
  # step 4a: fake keeps 04 for 3 s, Cancel -> 36; REALAP join may finish before Cancel (04 or 04s, then 04s or 36)
  if [ "${REALAP:-0}" = 1 ]; then
    txt example-pass-123; tap key.Connect 0.3
    is "$CUR" 04 || is "$CUR" 04s || is "$CUR" 36 || { WHY="step 4a: Connect -> $CUR (spec 04, 04s or 36)"; return 1; }
    # tap cancel re-queries first: a join done by then leaves no Cancel (04s or 36), which is accepted
    if is "$CUR" 04; then
      tap cancel || { is "$CUR" 04s || is "$CUR" 36 || return 1; WHY=""; }
      is "$CUR" 04s || is "$CUR" 36 || { WHY="step 4a: cancel on 04 -> $CUR (spec 04s or 36)"; return 1; }
    fi
    log "realap: step 4a cancel -> $CUR (join may complete before Cancel)"
    # 04s from Settings returns to 36 on its own; Back only if it does not.
    want 36 10 || { tap back || return 1; want 36 || return 1; }
  else
    txt example-pass-123; tap key.Connect 0.3; is "$CUR" 04 || { WHY="step 4a: Connect -> $CUR (spec 04 for 3 s)"; return 1; }; tap cancel; want 36 5 || { WHY="step 4a: cancel on 04 -> $CUR (spec 36)"; return 1; }
  fi
  sleep 3; want 36 2 || { WHY="step 4a: after cancel + 3 s -> $CUR (spec stays 36)"; return 1; }
  if [ "${REALAP:-0}" = 1 ]; then
    ra_disc || return 1; ra_unsave || return 1
    cmd "fault wifi connect ok"; ra_labtap_03 || { WHY="step 3: no 03 after cancel (-> $CUR)"; return 1; }
  else
    cmd "fault wifi connect ok"; sec || { WHY="step 3: no 03 after cancel (-> $CUR)"; return 1; }
  fi
  # REALAP: a join done within the 0.3 s may already be back on 36 (04s from Settings returns on its own)
  txt example-pass-123; tap key.Connect 0.3; { [ "${REALAP:-0}" = 1 ] && is "$CUR" 36 && log "realap: step 3 Connect -> 36 (join done)"; } || want "04*" 5 || return 1; want 36 15 || return 1
  # REALAP: retry only once idle. ra_unsave drops the saved lab row; ra_labtap_03 opens 03.
  [ "${REALAP:-0}" = 1 ] && { ra_disc || return 1; ra_unsave || return 1; }
  cmd "fault wifi connect wrong"
  if [ "${REALAP:-0}" = 1 ]; then ra_labtap_03 || return 1
  else sec || { WHY="no 03 on retry (-> $CUR)"; return 1; }; fi
  txt wrong-pass-999; tap key.Connect; want 04e 25 || return 1; tap back; want 36 || return 1
  tap back; want 30; }
f_F26() { firstboot "--screen 08-preferences" || return 1; cmd "$JOIN"; cmd "fault wifi connect ok"; want 08 || return 1; tap 'sleep.mode[1]'; want 08n || return 1
  tap 'sleep.mode[0]'; want 08 || return 1; tap sleep.change; want 38u || return 1; local i
  for i in $(seq 1 64); do tap off.plus 0.3; is "$CUR" 38e && break; done; want 38e 2 || { WHY="off never met on (got $CUR)"; return 1; }
  tap off.plus; want 38u || return 1; tap "done"; want 08 || return 1; tap skip; want 09; }
f_F10() { uistart || return 1; key long; want 12 || return 1; tap pm.cancel; want 20 || return 1
  key long; want 12 || return 1; sleep 31; want 20 || return 1; key long; want 12 || return 1; key short; want 20 || return 1
  key long; want 12 || return 1; tap pm.settings; want 30 || return 1; tap "done"; want 20 || return 1
  key long; want 12 || return 1; hold pm.off 300; sleep 0.5; CUR=$(scr); is "$CUR" 12 || { WHY="short hold pm.off -> $CUR (spec stays 12)"; return 1; }
  holdq pm.off 2200 || return 1; local v; v=$(privack); log "priv: $v"; grep -q 'verb=poweroff' <<<"$v" || { WHY="pm.off 2 s hold wrote no poweroff request ($v)"; return 1; }
  # shellcheck disable=SC2119 # defaults are intentional
  uirelaunch || return 1; want 20 10 || return 1; key short; sleep 1; key short; want 20; }
f_F11() { uistart || return 1; key long; want 12 || return 1; tap pm.restart 0.3; local v; v=$(privack); log "priv: $v"
  grep -q 'verb=reboot' <<<"$v" || { WHY="pm.restart wrote no reboot request ($v)"; return 1; }
  # shellcheck disable=SC2119 # defaults are intentional
  uirelaunch || return 1; want 20 15 || return 1; settings || return 1; tap page.next; want 30p2 || return 1; tap set.power; want 35 || return 1
  tap rr.restart 0.3; v=$(privack); grep -q 'verb=reboot' <<<"$v" || { WHY="rr.restart wrote no reboot request ($v)"; return 1; }
  # shellcheck disable=SC2119 # defaults are intentional
  uirelaunch || return 1; want 20 15 || return 1
  pend "steps 1-4 ok (reboot requests acked in RAM, fake reboot = UI relaunch); step 5 needs 3 real boots within 30 s of uptime each (quick_restarts clears at CLOCK_BOOTTIME >= 30 s)"; }
f_F21() { uistart || return 1; settings || return 1; tap page.next; want 30p2 || return 1; tap set.power; want 35 || return 1
  tap back; want 30p2 || return 1; tap set.power; want 35 || return 1; holdq rr.off 2200 || return 1; local v; v=$(privack); log "priv: $v"
  grep -q 'verb=poweroff' <<<"$v" || { WHY="rr.off 2 s hold wrote no poweroff request ($v)"; return 1; }; }
# Boot-hold snippet for F28. hookc runs as the UI user. Paths stay the
# default literals so fsh can rewrite them.
f28_boot_script() {
  local qry hold
  qry=$(pf_hook_sh "$S" query)
  hold=$(pf_hook_sh "$S" "hold2 640 399 700 420 10400")
  cat <<EOF
rm -rf /tmp/pf1007-run/priv-* /tmp/pf28ph
mkdir /tmp/pf28ph
chown $PF_FLOWS_UI_USER /tmp/pf28ph
su -s /bin/sh $PF_FLOWS_UI_USER -c 'PF_RUN_DIR=/tmp/pf1007-run PF_DEV_SEED=boothold exec /tmp/pf1007-ui-dev --config-dir /tmp/pfcfg --photo-dir /tmp/pf28ph' >> /tmp/pfdev.log 2>&1 < /dev/null &
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
[ -S $S ] && $qry | grep -q B1 && break
sleep 0.2
done
$qry
$hold
sleep 11
$qry
EOF
}
f_F28() { uistart || return 1; fsh "mkdir -p /tmp/pfcfg/ui; printf 'valid=1\\nslot=b\\n' > /tmp/pfcfg/ui/other_slot; chown -R $PF_FLOWS_UI_USER:$PF_FLOWS_UI_USER /tmp/pfcfg/ui" >/dev/null
  # the splash drops a recovery hold that is still running 15 s after the splash began, so the hold starts as soon as the socket is up
  uikill || return 1
  fsh "$(f28_boot_script)" 60 | grep -ao "$q" | tr '\n' ' ' >&3; echo >&3
  CUR=$(scr); log "boot hold -> $CUR"; want 11 5 || { WHY="B1 10 s two-finger hold -> $CUR (spec 11)"; return 1; }
  # boot-path rollback is in place on 11 (11v copy, same screen id). The photo dir is a RAM dir, so a reset path could not touch /data.
  tap rec.prev; want "11*" || return 1; holdq prev.hold 2200 || return 1; local v; v=$(privack); log "priv: $v"
  grep -q 'verb=rollback' <<<"$v" || { WHY="prev.hold after rec.prev sent ($v), not a rollback"; return 1; }; }
f_F16() { uistart || return 1; settings || return 1; tap set.screen; want 33 || return 1; tap 'brightness[3]'; tap 'theme[2]'; want 33 || return 1
  tap 'sleep.mode[1]'; want 33 || return 1; tap 'sleep.mode[0]'; want 33 || return 1; tap sleep.change; want 38 || return 1
  tap off.plus; tap 'dark[1]'; want 38 || return 1; tap back; want 33 || return 1; tap back; want 30; }
f_F17() { uistart || return 1; settings || return 1; tap set.rotation; want 34 || return 1; tap 'rot[0]'; want 34 || return 1
  tap 'rot[2]' 2; want 34 || return 1; PORT=1; tap back 2; want 30; }
f_F18() { uistart || return 1; settings || return 1; tap page.next; want 30p2 || return 1; tap set.timezone; want 37 || return 1
  tap 'tz[4]'; want 30p2 || return 1; tap set.timezone; want 37 || return 1; tap page.next; want 37p2 || return 1; tap tz.other; want 37r || return 1
  tap 'region[i]'; want 37c || return 1; tap 'net[0]'; want 30p2 || return 1; tap set.timezone; want 37 || return 1; tap back; want 30p2; }
f_F19() { uistart || return 1; settings || return 1; tap page.next; want 30p2 || return 1; tap 'clockfmt[1]'; want 30p2 || return 1
  tap 'clockfmt[0]'; want 30p2; }
f_F20() { uistart || return 1; cmd "$JOIN"; settings || return 1; tap page.next; want 30p2 || return 1; tap set.about; want 32 || return 1
  tap update.check 5; want 32 || return 1; tap back; want 30p2; }
declare -A WHYP=(
 [F01]="joins a real AP with a password ('Smith Home' absent); would change live Wi-Fi" [F02]="join needs a Wi-Fi password; scan-state faults don't cover 02-scanning" [F03]="needs 'Smith Home' join"
 [F04]="wrong-password join would disturb live Wi-Fi"
 [F11]="reboots the frame" [F12]="factory reset wipes Wi-Fi" [F14]="changes network: wipes Wi-Fi" [F16]="v6.9 (38) not built" [F17]="TBD-spec; rotation changes hook layout"
 [F18]="v6.9 (37) not built" [F19]="v6.9 not built" [F20]="30p2 not built" [F21]="30p2 not built" [F28]="boot-hold recovery: hardware boot path" )
# Host test only (PF_FLOWS_HOOK_PROBE=1). One sample of each hook client,
# then ONLY skips the flows. The exit fault clear below still runs.
pf_flows_hook_probe() {
  local nasty=${PF_FLOWS_HOOK_PROBE_ARG:-}
  if [ -z "$nasty" ]; then
    nasty='a'"'"'b"c;$(id)'
  fi
  hk "$nasty" 0 >/dev/null || true
  scr >/dev/null || true
  holdq start 15 || true
  uistart || true
  uirelaunch 0 || true
  netidx pf-test-net >/dev/null || true
  fsh "$(f02_hook_body 10 20)" 60 >/dev/null || true
  fsh "$(f28_boot_script)" 60 >/dev/null || true
  if declare -F ra_wifi_rows >/dev/null 2>&1; then
    ra_wifi_rows >/dev/null || true
  fi
  return 0
}
if [ "${PF_FLOWS_HOOK_PROBE:-}" = 1 ]; then
  pf_flows_hook_probe
  ONLY=ZZZ
fi
KNOWN=$(awk '/^F[0-9][0-9]/{print $1}' "$KF"); kn() { grep -qx "$1" <<<"$KNOWN"; }
np=0; nm=0; nk=0; nu=0; nf=0; UNEXP=""
for n in $(seq -w 1 28); do
  F=F$n; WHY=""; RA_GUARD=""
  [ -n "${ONLY:-}" ] && ! grep -qw "$F" <<<"$ONLY" && continue
  log "== $F"
  wf=0; grep -qw "$F" <<<"$WIFI_FLOWS" && wf=1
  ran=1
  # Pre-step failure is this flow's FAIL; the flow is not run. Wi-Fi leaves no ssid (RA_DOWN=1 allows that).
  if [ "${REALAP:-0}" = 1 ] && ! ra_pre; then WHY="pre-step: ${RA_PRE:-no-status}"; r=1; ran=0; fi
  if [ "$ran" = 1 ]; then
    [ "$wf" = 1 ] && wguard before
    if declare -f "f_$F" >/dev/null; then "f_$F"; r=$?; else pend "${WHYP[$F]:-not automated}"; r=$?; fi
    [ "$r" = 0 ] && tbd "$F" && { r=2; WHY="ran OK; end state TBD-spec/v6.9"; }
    [ -n "${RA_GUARD:-}" ] && { WHY=$RA_GUARD; r=1; }
    # REALAP F02's wifi pre-step leaves no lab link. Rejoin on the non-wifi path
    # after the flow. A failed rejoin stops the run (exit 3); the EXIT trap
    # still runs ra_exit. Fake mode does not call this.
    if [ "${REALAP:-0}" = 1 ] && [ "$F" = F02 ]; then
      log "realap: F02 end rejoin"
      if ! ra_pre nonwifi; then
        echo "!!! REALAP: F02 end rejoin to $PF_FLOWS_LAB_SSID failed (${RA_PRE:-no-status}); stopping" >&2
        exit 3
      fi
    fi
  fi
  WHY=$(printf '%s' "$WHY" | redact)
  if [ "$r" = 0 ] && kn "$F"; then nu=$((nu+1)); UNEXP+=" $F"; echo "!!! KNOWN-FAILING FLOW NOW PASSES: $F -- remove it from tests/flows/known-failing.txt !!!" | redact >&2; echo "$F UNEXPECTED-PASS" | redact
  elif [ "$r" = 0 ]; then np=$((np+1)); echo "$F PASS" | redact
  elif [ "$r" = 2 ]; then nm=$((nm+1)); echo "$F PENDING ($WHY)" | redact
  elif kn "$F"; then nk=$((nk+1)); echo "$F KNOWN-FAILING ($WHY)" | redact
  else nf=$((nf+1)); echo "$F FAIL ($WHY)" | redact; shot "$F"; fi
  [ "$wf" = 1 ] && [ "$ran" = 1 ] && { fsh "$(pf_hook_sh "$S" "fault clear")" >/dev/null; wguard after; }
  log "$F r=$r $WHY"
done
fsh "$(pf_hook_sh "$S" "fault clear")" >/dev/null; log "fault clear (exit)"
[ -n "$UNEXP" ] && echo "!!! KNOWN-FAILING FLOWS NOW PASS:$UNEXP !!!" | redact
echo "flows: $np pass, $nm pending, $nk known-failing, $nu unexpected-pass, $nf fail" | redact
# shellcheck disable=SC2015 # both arms only print the verdict; the following test is the exit status
[ "$nf" = 0 ] && echo "VERDICT: PASS" | redact || echo "VERDICT: FAIL" | redact; [ "$nf" = 0 ]
