#!/bin/sh
# Static checks for the one-way release patch and its build wiring.
# Apply is dry-run only, and only when the prepared tree does not already
# contain the patch. image-kernel is the full apply.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
PATCH=$ROOT/image/kernel/patches/pf1007-mmc-rw-release.patch
SERIES=$ROOT/image/kernel/patches/series
KPATCH=$ROOT/image/kbuild-patch.sh
KBUILD=$ROOT/image/kbuild.sh
HDR=$ROOT/image/kernel/pf1007_rw_release.h

fail() {
    printf '%s\n' "test_rw_release_patch: $*" >&2
    exit 1
}

if [ ! -f "$PATCH" ]; then
    fail "missing $PATCH"
fi
if [ ! -f "$HDR" ]; then
    fail "missing header"
fi
if ! grep -F -x -q 'pf1007-mmc-rw-release.patch' "$SERIES"; then
    fail "series does not list pf1007-mmc-rw-release.patch"
fi

# Only drivers/mmc/core/block.c.
paths=$(grep -E '^(--- |\+\+\+ |diff --git )' "$PATCH" || true)
if [ -z "$paths" ]; then
    fail "patch has no file headers"
fi
printf '%s\n' "$paths" | while IFS= read -r line; do
    case $line in
        *drivers/mmc/core/block.c*) ;;
        *) fail "patch touches another file: $line" ;;
    esac
done

added=$(grep -E '^\+' "$PATCH" | grep -v -E '^\+\+\+' || true)
if printf '%s\n' "$added" | grep -E 'atomic_(dec|sub|xchg|and|or|fetch)' >/dev/null; then
    fail "patch clears or mutates the release flag"
fi
if ! printf '%s\n' "$added" | grep -F -q '0600'; then
    fail "attribute mode 0600 missing"
fi
if ! printf '%s\n' "$added" | grep -F -q 'pf1007_md_force_ro(md)'; then
    fail "released helper is not used"
fi
if printf '%s\n' "$PATCH" | grep -F -q 'power_ro_lock'; then
    fail "patch touches power_ro_lock"
fi
if printf '%s\n' "$PATCH" | grep -E 'MMC_IOC' >/dev/null; then
    fail "patch touches MMC_IOC paths"
fi
if ! grep -F -q 'pf1007_card_force_ro' "$ROOT/image/kernel/pf1007-mmc-readonly.patch"; then
    fail "card-level force-ro helper missing from the readonly patch"
fi
# The readonly patch is what still blocks these. The release patch must
# not replace those call sites.
for needle in 'blocked power_ro_lock' 'blocked MMC_IOC_CMD' 'blocked MMC_IOC_MULTI_CMD'; do
    if ! grep -F -q "$needle" "$ROOT/image/kernel/pf1007-mmc-readonly.patch"; then
        fail "readonly patch lost: $needle"
    fi
done

if ! grep -F -q 'pf1007_rw_release.h' "$KPATCH"; then
    fail "kbuild-patch.sh does not copy the header"
fi
if grep -F -q 'are not applied' "$KPATCH"; then
    fail "kbuild-patch.sh still says the mmc patches are not applied"
fi
awk '
    /pf1007_rw_release\.h/ { if (!copy) copy = NR }
    /patches\/series/ { series = NR }
    END {
        if (!copy || !series || copy > series) exit 1
    }
' "$KPATCH" || fail "header is not copied before the series"

if ! grep -F -q 'image/kernel/pf1007_rw_release.h' "$KBUILD"; then
    fail "kbuild.sh stamp does not include the header"
fi

python3 - "$PATCH" << 'PY' || fail "release patch wiring"
import re, sys
patch = open(sys.argv[1], encoding="utf-8").read()
added = []
for line in patch.splitlines():
    if line.startswith("+") and not line.startswith("+++"):
        added.append(line[1:])
text = "\n".join(added)

def die(msg):
    sys.stderr.write("test_rw_release_patch: %s\n" % msg)
    sys.exit(1)

if "static atomic_t" in text or "&pf1007_rw_released" in text:
    die("module-global pf1007_rw_released remains")
if "ATOMIC_INIT" in text:
    die("patch still uses ATOMIC_INIT")
if re.search(r"pf1007_rw_released\s*=", text):
    die("patch assigns pf1007_rw_released")
if not re.search(r"atomic_t\s+pf1007_rw_released\s*;", text):
    die("struct field pf1007_rw_released missing")

sets = re.findall(r"atomic_set\s*\([^;]*\)", text)
if sets != ["atomic_set(&md->pf1007_rw_released, 0)"]:
    die("store of 0 is not exactly the alloc init: %s" % sets)

def hunk_around(pred):
    lines = patch.splitlines()
    for i, line in enumerate(lines):
        body = line[1:] if line.startswith("+") and not line.startswith("+++") else ""
        if body and pred(body):
            start = i
            while start > 0 and not lines[start].startswith("@@"):
                start -= 1
            end = i + 1
            while end < len(lines) and not lines[end].startswith("@@"):
                end += 1
            return "\n".join(lines[start:end])
    return ""

field_hunk = hunk_around(lambda s: re.search(r"atomic_t\s+pf1007_rw_released\s*;", s))
if "ext_csd_dentry" not in field_hunk and "mmc_blk_data" not in field_hunk:
    die("release flag is not a field of struct mmc_blk_data")
alloc_hunk = hunk_around(lambda s: "atomic_set(&md->pf1007_rw_released, 0)" in s)
if "kzalloc" not in alloc_hunk and "mmc_blk_alloc_req" not in alloc_hunk:
    die("zero init is not in the alloc path")

def extract(name):
    lines = text.splitlines()
    for i, line in enumerate(lines):
        if name + "(" in line:
            depth = 0
            seen = False
            out = []
            for line2 in lines[i:]:
                out.append(line2)
                depth += line2.count("{") - line2.count("}")
                if "{" in line2:
                    seen = True
                if seen and depth <= 0:
                    return "\n".join(out)
    return ""

force = extract("pf1007_md_force_ro")
if "MMC_BLK_DATA_AREA_MAIN" not in force or "atomic_read(&md->pf1007_rw_released)" not in force:
    die("pf1007_md_force_ro does not combine MAIN with the per-md flag")
if not re.search(r"MMC_BLK_DATA_AREA_MAIN\s*&&", force):
    die("MAIN check in pf1007_md_force_ro is not the gate on the released state")

store = extract("pf1007_release_store")
key = "pf1007_rw_release_check("
at = store.find(key)
if at < 0:
    die("store does not call pf1007_rw_release_check")
end = store.find(");", at)
call = store[at:end if end >= 0 else len(store)]
need = [
    "saved_command_line",
    "pf1007_card_force_ro(md->queue.card)",
    "md->area_type == MMC_BLK_DATA_AREA_MAIN",
    "atomic_read(&md->pf1007_rw_released)",
    "capable(CAP_SYS_ADMIN)",
]
pos = 0
for item in need:
    nxt = call.find(item, pos)
    if nxt < 0:
        die("store check missing or reordered: %s" % item)
    pos = nxt + len(item)
if "atomic_cmpxchg(&md->pf1007_rw_released, 0, 1)" not in store or "-EALREADY" not in store:
    die("store does not commit with per-md cmpxchg")

show = extract("pf1007_release_show")
if "atomic_read(&md->pf1007_rw_released)" not in show:
    die("show does not read the per-md flag")

found_vis = False
start = 0
needle = "dev_attr_pf1007_release.attr"
while True:
    i = text.find(needle, start)
    if i < 0:
        break
    window = text[max(0, i - 180):i + 220]
    if ("mode = 0" in window and "MMC_BLK_DATA_AREA_MAIN" in window
            and "pf1007_card_force_ro(md->queue.card)" in window
            and "if" in window):
        found_vis = True
        break
    start = i + len(needle)
if not found_vis:
    die("is_visible does not hide unless force-ro host and MAIN")
PY

src=$ROOT/out/src/linux/drivers/mmc/core/block.c
if [ -f "$src" ] && ! grep -q 'pf1007_rw_released' "$src"; then
    log=$(patch -d "$ROOT/out/src/linux" -p1 --dry-run -F0 --forward -i "$PATCH" 2>&1) || {
        printf '%s\n' "$log" >&2
        fail "patch dry-run failed"
    }
    if printf '%s\n' "$log" | grep -E 'fuzz|offset|[Rr]ejected' >/dev/null; then
        printf '%s\n' "$log" >&2
        fail "patch needs fuzz or offset"
    fi
fi

printf '%s\n' "test_rw_release_patch ok"
