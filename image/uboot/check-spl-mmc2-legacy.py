#!/usr/bin/env python3
"""Assert SPL/legacy sunxi MMC controller 2 is 4-bit, no HS, f_max <= 26 MHz.

Inspects the no-mmc-hs patch, patched drivers/mmc/sunxi_mmc.c, and/or a
U-Boot .config. Host-runnable. No docker, no network, no block device.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

MAX_F = 26000000
SDC0_F = 52000000

ENABLED = {
    "CONFIG_MACH_SUN8I": True,
    "CONFIG_MACH_SUN50I": False,
    "CONFIG_SUN50I_GEN_H6": False,
    "CONFIG_MACH_SUN55I_A523": False,
}

RE_IS_ENABLED = re.compile(r"IS_ENABLED\((\w+)\)")
RE_CAPS = re.compile(r"cfg->host_caps\s*(=|\|=)\s*(.+?);")
RE_FMAX = re.compile(r"cfg->f_max\s*=\s*(\d+)")
RE_IF = re.compile(r"^if\s*\(")
RE_SDC2_IF = re.compile(r"if\s*\(\s*sdc_no\s*==\s*2\s*\)")
RE_CAPS_4BIT = re.compile(r"cfg->host_caps\s*=\s*MMC_MODE_4BIT\s*;")
RE_FMAX_ASSIGN = re.compile(r"cfg->f_max\s*=\s*(\d+)\s*;")
RE_HS = re.compile(r"(?<![A-Z0-9_])MMC_MODE_HS(?![A-Z0-9_])")
RE_HS52 = re.compile(r"MMC_MODE_HS_52MHz")
RE_8BIT = re.compile(r"MMC_MODE_8BIT")


def note(problems: list[str], msg: str) -> None:
    problems.append(msg)


def strip_c_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//.*?$", "", text, flags=re.M)
    return text


def parse_patch_files(text: str) -> dict[str, str]:
    """Return added-line text per path (right-hand +++ name)."""
    files: dict[str, list[str]] = {}
    cur = None
    for line in text.splitlines():
        if line.startswith("+++ "):
            path = line[4:].strip()
            if path.startswith("b/"):
                path = path[2:]
            cur = path
            files.setdefault(cur, [])
            continue
        if cur is None:
            continue
        if line.startswith("+") and not line.startswith("+++"):
            files[cur].append(line[1:])
    return {k: "\n".join(v) for k, v in files.items()}


def check_patch(path: Path, problems: list[str]) -> None:
    text = path.read_text(encoding="utf-8", errors="replace")
    files = parse_patch_files(text)
    mmc = files.get("drivers/mmc/sunxi_mmc.c")
    if mmc is None:
        note(problems, "patch does not change drivers/mmc/sunxi_mmc.c")
        return
    body = strip_c_comments(mmc)
    if not RE_SDC2_IF.search(body):
        note(
            problems,
            "patch does not add an sdc_no == 2 override in sunxi_mmc.c "
            "(legacy sunxi_mmc_init / SPL path)",
        )
    if not RE_CAPS_4BIT.search(body):
        note(
            problems,
            "patch does not add cfg->host_caps = MMC_MODE_4BIT in sunxi_mmc.c",
        )
    fvals = [int(m.group(1)) for m in RE_FMAX_ASSIGN.finditer(body)]
    if not fvals:
        note(problems, "patch does not add cfg->f_max in sunxi_mmc.c")
    elif any(v > MAX_F for v in fvals):
        note(
            problems,
            "patch adds cfg->f_max > %d in sunxi_mmc.c: %s" % (MAX_F, fvals),
        )
    if RE_8BIT.search(body):
        note(problems, "patch adds MMC_MODE_8BIT in sunxi_mmc.c")
    if RE_HS52.search(body) or RE_HS.search(body):
        note(problems, "patch adds HS caps in sunxi_mmc.c")


def extract_func(src: str, name: str) -> str | None:
    m = re.search(r"struct mmc \*%s\s*\(\s*int sdc_no\s*\)\s*\{" % re.escape(name), src)
    if not m:
        return None
    i = m.end() - 1
    depth = 0
    for j in range(i, len(src)):
        if src[j] == "{":
            depth += 1
        elif src[j] == "}":
            depth -= 1
            if depth == 0:
                return src[i + 1 : j]
    return None


def paren_depth(s: str) -> int:
    d = 0
    for c in s:
        if c == "(":
            d += 1
        elif c == ")":
            d -= 1
    return d


def eval_cond(cond: str, sdc_no: int) -> bool:
    s = RE_IS_ENABLED.sub(
        lambda m: "True" if ENABLED.get(m.group(1), False) else "False", cond
    )
    s = re.sub(r"\bsdc_no\b", str(sdc_no), s)
    s = s.replace("&&", " and ").replace("||", " or ")
    s = re.sub(r"[^TrueFalsandor0-9=<>!() \t]", "", s)
    try:
        return bool(eval(s, {"__builtins__": {}}, {}))  # noqa: S307
    except Exception:
        return False


def parse_caps(expr: str) -> set[str]:
    flags: set[str] = set()
    for tok in re.findall(r"MMC_MODE_[A-Za-z0-9_]+", expr):
        flags.add(tok)
    if re.search(r"(^|[^\w])0([^\w]|$)", expr) and not flags:
        return set()
    return flags


def code_lines(body: str) -> list[str]:
    raw = strip_c_comments(body)
    out: list[str] = []
    for line in raw.splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        out.append(s)
    return out


def take_if(lines: list[str], i: int) -> tuple[str, list[str], int]:
    buf = lines[i]
    i += 1
    while paren_depth(buf) > 0 and i < len(lines):
        buf += " " + lines[i]
        i += 1
    m = re.match(r"if\s*\((.*)\)\s*(\{)?\s*$", buf)
    if not m:
        return "0", [], i
    cond = m.group(1)
    if m.group(2) == "{":
        body: list[str] = []
        depth = 1
        while i < len(lines) and depth:
            s = lines[i]
            depth += s.count("{") - s.count("}")
            if depth > 0:
                body.append(re.sub(r"[{}]", "", s).strip())
            i += 1
        body = [b for b in body if b]
        return cond, body, i
    if i < len(lines):
        stmt = lines[i]
        i += 1
        return cond, [stmt], i
    return cond, [], i


def apply_stmt(stmt: str, caps: set[str], f_max: int | None) -> tuple[set[str], int | None]:
    m = RE_CAPS.search(stmt)
    if m:
        op, expr = m.group(1), m.group(2)
        flags = parse_caps(expr)
        if op == "=":
            caps = set(flags)
        else:
            caps = set(caps)
            caps |= flags
        return caps, f_max
    m = RE_FMAX.search(stmt)
    if m:
        return caps, int(m.group(1))
    return caps, f_max


def simulate(body: str, sdc_no: int) -> tuple[set[str], int | None]:
    lines = code_lines(body)
    caps: set[str] = set()
    f_max: int | None = None
    i = 0
    while i < len(lines):
        s = lines[i]
        if RE_IF.match(s):
            cond, blk, i = take_if(lines, i)
            if eval_cond(cond, sdc_no):
                for stmt in blk:
                    if RE_IF.match(stmt):
                        continue
                    caps, f_max = apply_stmt(stmt, caps, f_max)
            continue
        caps, f_max = apply_stmt(s, caps, f_max)
        i += 1
    return caps, f_max


def check_source(path: Path, problems: list[str]) -> None:
    src = path.read_text(encoding="utf-8", errors="replace")
    body = extract_func(src, "sunxi_mmc_init")
    if body is None:
        note(problems, "sunxi_mmc_init not found in %s" % path)
        return
    caps2, f2 = simulate(body, 2)
    caps0, f0 = simulate(body, 0)
    if "MMC_MODE_8BIT" in caps2:
        note(problems, "sunxi_mmc_init sdc 2 host_caps still has MMC_MODE_8BIT: %s" % sorted(caps2))
    if "MMC_MODE_4BIT" not in caps2:
        note(problems, "sunxi_mmc_init sdc 2 host_caps missing MMC_MODE_4BIT: %s" % sorted(caps2))
    if "MMC_MODE_HS" in caps2 or "MMC_MODE_HS_52MHz" in caps2:
        note(problems, "sunxi_mmc_init sdc 2 host_caps still has HS: %s" % sorted(caps2))
    if f2 is None:
        note(problems, "sunxi_mmc_init sdc 2 f_max unset")
    elif f2 > MAX_F:
        note(problems, "sunxi_mmc_init sdc 2 f_max is %d, want <= %d" % (f2, MAX_F))
    if f0 != SDC0_F:
        note(
            problems,
            "sunxi_mmc_init sdc 0 f_max is %s, want %d (SD slot must stay 52 MHz)"
            % (f0, SDC0_F),
        )
    if "MMC_MODE_8BIT" in caps0:
        note(problems, "sunxi_mmc_init sdc 0 unexpectedly 8-bit: %s" % sorted(caps0))


def check_config(path: Path, problems: list[str]) -> None:
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    want = {
        "CONFIG_MMC_SUNXI_SLOT_EXTRA=2",
        "CONFIG_MMC_SUNXI=y",
        "CONFIG_SPL_MMC=y",
    }
    forbid_y = {
        "CONFIG_SPL_DM=y",
        "CONFIG_MMC_HS200_SUPPORT=y",
        "CONFIG_SPL_MMC_HS200_SUPPORT=y",
        "CONFIG_MMC_HS400_SUPPORT=y",
        "CONFIG_SPL_MMC_HS400_SUPPORT=y",
        "CONFIG_MMC_HS400_ES_SUPPORT=y",
        "CONFIG_SPL_MMC_HS400_ES_SUPPORT=y",
    }
    have = set(lines)
    for line in want:
        if line not in have:
            note(problems, "%s missing %s" % (path, line))
    for line in forbid_y:
        if line in have:
            note(problems, "%s has %s" % (path, line))
    if "# CONFIG_SPL_DM is not set" not in have and "CONFIG_SPL_DM=y" not in have:
        # Unset-without-comment still means off; only fail if it is y (above).
        pass


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--patch", action="append", default=[], type=Path)
    ap.add_argument("--source", action="append", default=[], type=Path)
    ap.add_argument("--config", action="append", default=[], type=Path)
    args = ap.parse_args(argv)
    if not args.patch and not args.source and not args.config:
        print(
            "usage: check-spl-mmc2-legacy.py --patch FILE | --source FILE | --config FILE",
            file=sys.stderr,
        )
        return 2
    problems: list[str] = []
    for p in args.patch:
        if p.is_symlink() or not p.is_file():
            note(problems, "need a regular file: %s" % p)
            continue
        check_patch(p, problems)
    for p in args.source:
        if p.is_symlink() or not p.is_file():
            note(problems, "need a regular file: %s" % p)
            continue
        check_source(p, problems)
    for p in args.config:
        if p.is_symlink() or not p.is_file():
            note(problems, "need a regular file: %s" % p)
            continue
        check_config(p, problems)
    if problems:
        for msg in problems:
            print("check-spl-mmc2-legacy: %s" % msg, file=sys.stderr)
        return 1
    print("check-spl-mmc2-legacy ok")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
