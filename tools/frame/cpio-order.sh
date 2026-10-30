#!/bin/sh
# Parent-first order for a Linux gen_init_cpio list.
#
# Usage: cpio-order.sh [--check] [--add-parents MODE UID GID] [file]
#
# Archive paths are the name field and any file hard-link names. The file
# location and the symlink target are not archive paths. A comment starts
# with # in column 1. A blank line is empty or spaces only. Both stay with
# the following entry. Details and the script sha256: tools/frame/CPIO-ORDER.md.
set -eu
LC_ALL=C
export LC_ALL

usage() {
  printf '%s\n' 'usage: cpio-order.sh [--check] [--add-parents MODE UID GID] [file]' >&2
  exit 2
}

check=0
add=0
file=
mode=
uid=
gid=

while [ $# -gt 0 ]; do
  case "$1" in
    --check)
      check=1
      ;;
    --add-parents)
      [ $# -ge 4 ] || usage
      [ "$add" -eq 0 ] || usage
      add=1
      mode=$2
      uid=$3
      gid=$4
      shift 3
      ;;
    --)
      shift
      break
      ;;
    -*)
      usage
      ;;
    *)
      [ -z "$file" ] || usage
      file=$1
      ;;
  esac
  shift
done
if [ $# -gt 1 ]; then
  usage
fi
if [ $# -eq 1 ]; then
  [ -z "$file" ] || usage
  file=$1
fi
if [ "$check" -eq 1 ] && [ "$add" -eq 1 ]; then
  printf '%s\n' 'cpio-order: --check does not take --add-parents' >&2
  exit 2
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/cpio-order.XXXXXX") || {
  printf '%s\n' 'cpio-order: cannot make temp dir' >&2
  exit 2
}
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

if [ -n "$file" ] && [ "$file" != "-" ]; then
  if [ ! -f "$file" ] || [ ! -r "$file" ]; then
    printf '%s\n' "cpio-order: cannot read $file" >&2
    exit 2
  fi
  data=$file
else
  data=$tmp/in
  cat > "$data" || {
    printf '%s\n' 'cpio-order: cannot read stdin' >&2
    exit 2
  }
fi

nul_rc=0
nul_line=$(od -An -tx1 -v "$data" | awk 'BEGIN { bad = 0; lines = 0 }
{
  for (i = 1; i <= NF; i++) {
    if ($i == "00") { bad = 1; exit }
    if ($i == "0a") lines++
  }
}
END {
  if (bad) { print lines + 1; exit 1 }
  exit 0
}') || nul_rc=$?
if [ "$nul_rc" -ne 0 ]; then
  printf '%s\n' "cpio-order: line ${nul_line}: control character" >&2
  exit 2
fi

endnl=0
if [ -s "$data" ]; then
  last=$(tail -c 1 "$data" | od -An -tx1 | awk '{ gsub(/[^0-9a-fA-F]/, ""); print tolower($0) }')
  if [ "$last" = "0a" ]; then
    endnl=1
  fi
fi

cat > "$tmp/order.awk" << 'END_AWK'
function is_ctrl(s,    i, c) {
  for (i = 1; i <= length(s); i++) {
    c = substr(s, i, 1)
    if (c < " " || c == "\177") return 1
  }
  return 0
}

function is_mode(s,    i, c) {
  if (s == "" || length(s) > 7) return 0
  for (i = 1; i <= length(s); i++) {
    c = substr(s, i, 1)
    if (c < "0" || c > "7") return 0
  }
  return 1
}

function is_u32(s,    t) {
  if (s !~ /^[0-9]+$/) return 0
  if (length(s) > 10) return 0
  t = s
  sub(/^0+/, "", t)
  if (t == "") return 1
  if (length(t) < 10) return 1
  return t <= "4294967295"
}

function path_kind(path,    n, parts, i, comp) {
  if (path !~ /^\//) return "relative"
  if (substr(path, length(path), 1) == "/") return "slash"
  if (index(path, "//") > 0) return "dslash"
  n = split(path, parts, "/")
  for (i = 2; i <= n; i++) {
    comp = parts[i]
    if (comp == "." || comp == "..") return "dot"
  }
  return "ok"
}

function parent_path(path) {
  if (path == "/") return "/"
  sub(/\/[^\/]+$/, "", path)
  if (path == "") return "/"
  return path
}

function depth_of(path,    t, n) {
  n = split(path, t, "/")
  return n - 1
}

function note_err(line, msg) {
  if (err_line == 0 || line < err_line) {
    err_line = line
    err_msg = "cpio-order: line " line ": " msg
    err_rc = 2
  }
}

function reg_path(p, kind, id, line,    knd) {
  knd = path_kind(p)
  if (knd == "relative") { note_err(line, "relative path " p); return 0 }
  if (knd == "slash") { note_err(line, "trailing slash " p); return 0 }
  if (knd != "ok") { note_err(line, "invalid path " p); return 0 }
  if (ptype[p] != "") { note_err(line, "duplicate path " p); return 0 }
  ptype[p] = kind
  if (kind == "dir") dir_of[p] = id
  return 1
}

function sort_ids(a, n,    i, j, v) {
  for (i = 2; i <= n; i++) {
    v = a[i] + 0
    j = i - 1
    while (j >= 1 && (a[j] + 0) > v) {
      a[j + 1] = a[j]
      j--
    }
    a[j + 1] = v
  }
}

function syn_before(p, q,    dp, dq) {
  dp = depth_of(p)
  dq = depth_of(q)
  if (dp < dq) return 1
  if (dp > dq) return 0
  if (p < q) return 1
  return 0
}

function sort_syn(a, n,    i, j, v) {
  for (i = 2; i <= n; i++) {
    v = a[i]
    j = i - 1
    while (j >= 1 && syn_before(v, a[j])) {
      a[j + 1] = a[j]
      j--
    }
    a[j + 1] = v
  }
}

function check_parents(id, n, parts, i, anc, p) {
  for (id = 1; id <= entry_n; id++) {
    if (apaths[id] == "") continue
    n = split(apaths[id], parts, "\n")
    for (i = 1; i <= n; i++) {
      p = parts[i]
      anc = parent_path(p)
      while (anc != "/") {
        if (ptype[anc] == "") {
          if (add + 0 != 1)
            note_err(lineno[id], "missing parent " anc " for " p)
        } else if (ptype[anc] != "dir") {
          note_err(lineno[id], "parent " anc " is not a directory")
          break
        }
        anc = parent_path(anc)
      }
    }
  }
}

function do_check(id, n, parts, i, anc, p) {
  for (id = 1; id <= entry_n; id++) {
    if (apaths[id] == "") continue
    n = split(apaths[id], parts, "\n")
    for (i = 1; i <= n; i++) {
      p = parts[i]
      anc = parent_path(p)
      if (anc != "/" && !seen_dir[anc]) {
        err_rc = 1
        err_msg = "cpio-order: line " lineno[id] ": before parent " anc ": " text[id]
        return
      }
    }
    if (etype[id] == "dir") seen_dir[apaths[id]] = 1
  }
}

function emit_real(id,    k) {
  for (k = 1; k <= pre_n[id]; k++) {
    out_n++
    out_line[out_n] = pre[id, k]
  }
  out_n++
  out_line[out_n] = text[id]
  em_n++
  em_id[em_n] = id
}

function emit_syn(path) {
  if (syn_out[path]) return
  syn_out[path] = 1
  syn_count++
  out_n++
  out_line[out_n] = "dir " path " " add_mode " " add_uid " " add_gid
}

function ensure(id,    parts, n, i, anc, p, req, reqn, syns, sn, seenreq, seensyn, ri) {
  if (emitted[id]) return
  if (visiting[id]) {
    note_err(lineno[id], "cycle")
    return
  }
  visiting[id] = 1
  n = 0
  reqn = 0
  sn = 0
  if (apaths[id] != "") n = split(apaths[id], parts, "\n")
  for (i = 1; i <= n; i++) {
    anc = parent_path(parts[i])
    while (anc != "/") {
      if (dir_of[anc]) {
        if (!seenreq[dir_of[anc]]) {
          reqn++
          req[reqn] = dir_of[anc] + 0
          seenreq[dir_of[anc]] = 1
        }
      } else if (ptype[anc] != "" && ptype[anc] != "dir") {
        note_err(lineno[id], "parent " anc " is not a directory")
      } else if (ptype[anc] == "") {
        if (add + 0 == 1) {
          if (!syn_out[anc] && !seensyn[anc]) {
            sn++
            syns[sn] = anc
            seensyn[anc] = 1
          }
        } else {
          note_err(lineno[id], "missing parent " anc " for " parts[i])
        }
      }
      anc = parent_path(anc)
    }
  }
  sort_ids(req, reqn)
  for (ri = 1; ri <= reqn; ri++) ensure(req[ri])
  sort_syn(syns, sn)
  for (ri = 1; ri <= sn; ri++) emit_syn(syns[ri])
  visiting[id] = 0
  emitted[id] = 1
  emit_real(id)
}

BEGIN {
  err_rc = 0
  err_line = 0
  entry_n = 0
  pend_n = 0
  ln = 0
  syn_count = 0
  out_n = 0
  em_n = 0
  if (add + 0 == 1) {
    if (!is_mode(add_mode)) {
      err_rc = 2
      err_line = -1
      err_msg = "cpio-order: bad --add-parents mode"
      exit
    }
    if (!is_u32(add_uid)) {
      err_rc = 2
      err_line = -1
      err_msg = "cpio-order: bad --add-parents uid"
      exit
    }
    if (!is_u32(add_gid)) {
      err_rc = 2
      err_line = -1
      err_msg = "cpio-order: bad --add-parents gid"
      exit
    }
  }
}

{
  ln++
  raw[ln] = $0
  if (is_ctrl($0)) {
    note_err(ln, "control character")
    next
  }
  if ($0 ~ /^#/ || $0 ~ /^[ ]*$/) {
    pend_n++
    pend[pend_n] = $0
    next
  }
  entry_n++
  id = entry_n
  lineno[id] = ln
  text[id] = $0
  pre_n[id] = pend_n
  for (k = 1; k <= pend_n; k++) pre[id, k] = pend[k]
  pend_n = 0
  nf = split($0, f, " ")
  ty = f[1]
  etype[id] = ty
  ok = 1
  ap = ""
  if (ty != "dir" && ty != "file" && ty != "nod" && ty != "slink" && ty != "pipe" && ty != "sock") {
    note_err(ln, "unknown type " ty)
    ok = 0
  } else if ((ty == "dir" || ty == "pipe" || ty == "sock") && nf != 5) {
    note_err(ln, "wrong field count")
    ok = 0
  } else if (ty == "slink" && nf != 6) {
    note_err(ln, "wrong field count")
    ok = 0
  } else if (ty == "nod" && nf != 8) {
    note_err(ln, "wrong field count")
    ok = 0
  } else if (ty == "file" && nf < 6) {
    note_err(ln, "wrong field count")
    ok = 0
  }
  if (ok) {
    if (ty == "slink" || ty == "file") {
      mode = f[4]
      uidf = f[5]
      gidf = f[6]
    } else {
      mode = f[3]
      uidf = f[4]
      gidf = f[5]
    }
    if (!is_mode(mode)) { note_err(ln, "bad mode"); ok = 0 }
    else if (!is_u32(uidf)) { note_err(ln, "bad uid"); ok = 0 }
    else if (!is_u32(gidf)) { note_err(ln, "bad gid"); ok = 0 }
  }
  if (ok && ty == "nod") {
    if (f[6] != "b" && f[6] != "c") { note_err(ln, "bad dev type"); ok = 0 }
    else if (!is_u32(f[7])) { note_err(ln, "bad major"); ok = 0 }
    else if (!is_u32(f[8])) { note_err(ln, "bad minor"); ok = 0 }
  }
  if (ok) {
    if (ty == "file") {
      if (reg_path(f[2], "file", id, ln)) ap = f[2]
      for (j = 7; j <= nf; j++) {
        if (reg_path(f[j], "file", id, ln)) {
          if (ap == "") ap = f[j]
          else ap = ap "\n" f[j]
        }
      }
    } else if (ty == "dir") {
      if (reg_path(f[2], "dir", id, ln)) ap = f[2]
    } else if (reg_path(f[2], ty, id, ln)) {
      ap = f[2]
    }
  }
  apaths[id] = ap
}

END {
  check_parents()
  if (err_rc == 2) {
    printf "%s\n", err_msg > "/dev/stderr"
    exit 2
  }
  if (check + 0 == 1) {
    do_check()
    if (err_rc == 1) {
      printf "%s\n", err_msg > "/dev/stderr"
      exit 1
    }
    exit 0
  }
  for (id = 1; id <= entry_n; id++) ensure(id)
  if (err_rc == 2) {
    printf "%s\n", err_msg > "/dev/stderr"
    exit 2
  }
  for (k = 1; k <= pend_n; k++) {
    out_n++
    out_line[out_n] = pend[k]
  }
  same = 1
  if (syn_count > 0) same = 0
  if (em_n != entry_n) same = 0
  for (id = 1; id <= entry_n; id++)
    if (em_id[id] + 0 != id) same = 0
  if (same) {
    for (i = 1; i <= ln; i++) {
      if (i < ln || endnl + 0 == 1) printf "%s\n", raw[i]
      else printf "%s", raw[i]
    }
  } else {
    for (i = 1; i <= out_n; i++) printf "%s\n", out_line[i]
  }
  exit 0
}
END_AWK

set +e
awk -v check="$check" -v add="$add" -v add_mode="$mode" -v add_uid="$uid" -v add_gid="$gid" -v endnl="$endnl" -f "$tmp/order.awk" "$data"
rc=$?
set -e
exit "$rc"
