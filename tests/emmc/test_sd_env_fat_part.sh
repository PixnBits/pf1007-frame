#!/bin/sh
# SD FAT env partition. Resolves the committed SD fragment the way U-Boot
# does, against the committed MBR. A missing fragment is the live default
# ":auto" (first bootable partition). No U-Boot build, no block device.
set -eu
export PYTHONDONTWRITEBYTECODE=1
ROOT=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
# shellcheck disable=SC1091
. "$ROOT/image/installer/lib/mbr-layout.env"
layout=$(pf_sfdisk_script)
python3 - "$ROOT" "$layout" "$PF_P4_START" "$PF_P4_SIZE" << 'PY'
import os
import re
import sys

root, layout, p4_start_s, p4_size_s = sys.argv[1:5]
p4_start = int(p4_start_s, 0)
p4_size = int(p4_size_s, 0)
PIN = "5ec2cdd96ca54378f55a161a6a59626de926ee8dcec18c565162c4b8490a3f6b"

# v2025.10 ARCH_SUNXI defaults. Used only when the SD fragment omits the symbol.
DEFAULTS = {
    "CONFIG_ENV_IS_IN_FAT": "y",
    "CONFIG_ENV_FAT_INTERFACE": "mmc",
    "CONFIG_ENV_FAT_DEVICE_AND_PART": ":auto",
    "CONFIG_ENV_FAT_FILE": "uboot.env",
    "CONFIG_ENV_SIZE": "0x10000",
}


def fail(msg):
    sys.stderr.write("test_sd_env_fat_part: %s\n" % msg)
    sys.exit(1)


def read_text(path):
    with open(path, "r", encoding="utf-8") as fh:
        return fh.read()


pin_path = os.path.join(root, "image/uboot/boot0.sha256")
pin = read_text(pin_path).strip()
if pin != PIN:
    fail("eMMC boot0 pin is %s" % pin)

emmc = read_text(os.path.join(root, "image/uboot/emmc.config"))
if 'CONFIG_ENV_FAT_DEVICE_AND_PART=":4"' in emmc:
    fail("emmc.config sets the SD FAT partition")
if "# CONFIG_ENV_IS_IN_FAT is not set" not in emmc:
    fail("emmc.config does not unset ENV_IS_IN_FAT")

vals = dict(DEFAULTS)
frag_path = os.path.join(root, "image/uboot/sd.config")
if os.path.isfile(frag_path) and not os.path.islink(frag_path):
    for raw_line in read_text(frag_path).splitlines():
        line = raw_line.strip()
        unset = re.match(r"# (CONFIG_[A-Z0-9_]+) is not set$", line)
        if unset and unset.group(1) in vals:
            vals[unset.group(1)] = "n"
            continue
        got = re.match(r"(CONFIG_[A-Z0-9_]+)=(.*)$", line)
        if not got or got.group(1) not in vals:
            continue
        value = got.group(2).strip()
        if len(value) >= 2 and value[0] == '"' and value[-1] == '"':
            value = value[1:-1]
        vals[got.group(1)] = value

fw_name = None
fw_off = None
fw_size = None
fw_path = os.path.join(root, "image/installer/lib/sd-fw_env.config")
for raw_line in read_text(fw_path).splitlines():
    line = raw_line.split("#", 1)[0].strip()
    if not line:
        continue
    parts = line.split()
    if len(parts) < 3:
        fail("sd-fw_env.config line %r" % line)
    fw_name = parts[0]
    fw_off = int(parts[1], 0)
    fw_size = int(parts[2], 0)
    break
if fw_name != "uboot.env" or fw_off != 0 or fw_size != 0x10000:
    fail("sd-fw_env.config is %s %s %s" % (fw_name, fw_off, fw_size))

env_size = int(vals["CONFIG_ENV_SIZE"], 0)
if vals["CONFIG_ENV_FAT_FILE"] != fw_name or env_size != fw_size:
    fail(
        "ENV_FAT_FILE/ENV_SIZE %s/%s disagree with sd-fw_env.config %s/%s"
        % (vals["CONFIG_ENV_FAT_FILE"], env_size, fw_name, fw_size)
    )
if vals["CONFIG_ENV_IS_IN_FAT"] != "y":
    fail("ENV_IS_IN_FAT is %s" % vals["CONFIG_ENV_IS_IN_FAT"])
if vals["CONFIG_ENV_FAT_INTERFACE"] != "mmc":
    fail("ENV_FAT_INTERFACE is %s" % vals["CONFIG_ENV_FAT_INTERFACE"])

parts = []
for raw_line in layout.splitlines():
    match = re.match(r"img(\d+)\s*:\s*(.*)$", raw_line.strip())
    if not match:
        continue
    body = match.group(2)
    fields = {}
    bootable = False
    for item in body.split(","):
        item = item.strip()
        if item == "bootable":
            bootable = True
            continue
        if "=" not in item:
            continue
        key, value = item.split("=", 1)
        fields[key.strip()] = value.strip()
    parts.append(
        {
            "num": int(match.group(1)),
            "start": int(fields["start"], 0),
            "size": int(fields["size"], 0),
            "type": fields["type"].lower(),
            "bootable": bootable,
        }
    )
if not parts:
    fail("MBR layout has no partitions")

raw = vals["CONFIG_ENV_FAT_DEVICE_AND_PART"]
spec = raw
if vals["CONFIG_ENV_FAT_INTERFACE"] == "mmc" and spec.startswith(":"):
    spec = "0" + spec
if ":" not in spec:
    fail("%s has no partition" % raw)
dev, part_s = spec.split(":", 1)
if dev != "0":
    fail("%s resolves to mmc %s on SD boot; want mmc 0" % (raw, spec))

if part_s == "auto":
    bootable = [item for item in parts if item["bootable"]]
    chosen = bootable[0] if bootable else parts[0]
else:
    try:
        part_num = int(part_s, 16)
    except ValueError:
        fail("%s partition %s is not auto or hex" % (raw, part_s))
    chosen = None
    for item in parts:
        if item["num"] == part_num:
            chosen = item
            break
    if chosen is None:
        fail("%s resolves to mmc %s, which is not in the MBR layout" % (raw, spec))

def describe(item):
    flag = " bootable" if item["bootable"] else ""
    return "p%s type %s start %s size %s%s" % (
        item["num"],
        item["type"],
        item["start"],
        item["size"],
        flag,
    )

want = (
    chosen["num"] == 4
    and chosen["type"] == "e"
    and chosen["start"] == p4_start
    and chosen["size"] == p4_size
    and chosen["num"] != 1
)
if not want:
    fail(
        "%s resolves to %s (mmc %s), not FAT type e partition 4 start %s size %s"
        % (raw, describe(chosen), spec, p4_start, p4_size)
    )
if raw != ":4":
    fail("committed DEVICE_AND_PART is %s; want :4" % raw)

inner = read_text(os.path.join(root, "image/ubuild-inner.sh"))
if "/src/image/uboot/sd.config" not in inner:
    fail("ubuild-inner.sh does not merge image/uboot/sd.config")
sd_at = inner.find("/src/image/uboot/sd.config")
emmc_at = inner.find("/src/image/uboot/emmc.config")
if sd_at < 0 or emmc_at < 0 or sd_at > emmc_at:
    fail("SD fragment is not merged before the eMMC fragment")
sd_window = inner[max(0, sd_at - 400):sd_at]
if "O_EMMC" in sd_window:
    fail("SD fragment merge is inside the eMMC build")


def code_lines(text):
    kept = []
    for line in text.splitlines():
        if line.strip().startswith("#"):
            continue
        kept.append(line)
    return "\n".join(kept)


frag_lines = [ln.strip() for ln in read_text(frag_path).splitlines()]
for sym in ("CONFIG_ENV_WRITEABLE_LIST=y", "CONFIG_ENV_APPEND=y"):
    if sym not in frag_lines:
        fail("sd.config missing %s" % sym)

hdr_path = os.path.join(root, "image/uboot/sd-env-flags.h")
if (not os.path.isfile(hdr_path)) or os.path.islink(hdr_path):
    fail("missing image/uboot/sd-env-flags.h")
header = read_text(hdr_path)
defines = re.findall(
    r'^\s*#define\s+CFG_ENV_FLAGS_LIST_STATIC\s+"(.*)"\s*$', header, re.M
)
if len(defines) != 1:
    fail("sd-env-flags.h CFG_ENV_FLAGS_LIST_STATIC count is %s" % len(defines))
raw_list = defines[0]
names = []
for item in raw_list.split(","):
    if not item or ":" not in item:
        fail("SD flags entry %r" % item)
    name, _attr = item.split(":", 1)
    names.append(name)
forbidden = (
    "bootcmd",
    "preboot",
    "bootargs",
    "boot_targets",
    "bootlimit",
    "altbootcmd",
    "pf_try",
    "pf_emmc_boot0_mod",
    "pf_emmc_boot0_pad",
    "pf_emmc_boot0_expect",
    "pf_emmc_boot0_bytes",
    "pf_emmc_boot0_over",
    "pf_emmc_boot0_blocks",
    "pf_emmc_boot0_request",
)
for name in names:
    if name in forbidden:
        fail("SD flags list contains %s" % name)
if raw_list != "pf_emmc_boot0:sw":
    fail("SD flags list is %r; want pf_emmc_boot0:sw" % raw_list)

mark = 'EMMC_KCFLAGS="$KCFLAGS -include /src/image/uboot/emmc-env-flags.h"'
if mark not in inner:
    fail("eMMC KCFLAGS lost emmc-env-flags.h")
pre, post = inner.split(mark, 1)
post = mark + post
loop_at = pre.find("for _sym in")
loop_end = pre.find("\ndone", loop_at)
if loop_at < 0 or loop_end < 0:
    fail("SD .config symbol loop missing")
loop = pre[loop_at:loop_end]
for sym in (
    'CONFIG_ENV_FAT_DEVICE_AND_PART=":4"',
    "CONFIG_ENV_WRITEABLE_LIST=y",
    "CONFIG_ENV_APPEND=y",
):
    if sym not in loop:
        fail("SD .config symbol loop missing %s" % sym)
pre_code = code_lines(pre)
post_code = code_lines(post)
if (
    'SD_KCFLAGS="$KCFLAGS -include /src/image/uboot/sd-env-flags.h"'
    not in pre_code
):
    fail("SD KCFLAGS does not -include sd-env-flags.h")
if 'KCFLAGS="$SD_KCFLAGS"' not in pre_code:
    fail("SD make does not use SD_KCFLAGS")
if "emmc-env-flags.h" in pre_code:
    fail("SD build compiles with the eMMC flags header")
if mark not in post_code:
    fail("eMMC KCFLAGS lost emmc-env-flags.h")
if "sd-env-flags.h" in post_code:
    fail("eMMC build compiles with the SD flags header")

ubuild = read_text(os.path.join(root, "image/ubuild.sh"))
if ubuild.count("$ROOT/image/uboot/sd-env-flags.h") != 2:
    fail("ubuild.sh stamp lists do not name sd-env-flags.h in both branches")

sys.stdout.write(
    "test_sd_env_fat_part ok %s -> %s\n" % (raw, describe(chosen))
)
PY
