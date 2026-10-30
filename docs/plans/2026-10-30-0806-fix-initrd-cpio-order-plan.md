# Parent-first initrd cpio list order

## Decisions

- `tools/frame/cpio-order.sh` is a build-host filter (POSIX `sh` + `awk`, mawk and BusyBox). It reads a `gen_init_cpio` list on stdin or from one file argument and writes the same lines parent-first.
- Archive paths are the name field and any `file` hard-link names. Each must be absolute and must not contain an empty, `.`, or `..` component or a trailing slash. The file location and the symlink target are not archive paths.
- Entry types are `file`, `dir`, `nod`, `slink`, `pipe`, and `sock`. Field counts match `gen_init_cpio`, except extra fields are rejected on every type other than `file` (where they are hard-link names). `nod` device type is `b` or `c`.
- A comment is a line whose first byte is `#`. A blank line is empty or spaces only. Both stay with the following entry and move with it. Lines after the last entry stay at the end. Tabs, CR, NUL, and other bytes below space, plus DEL, are rejected.
- Order is input order, except a directory that appears after a descendant is emitted immediately before the earliest descendant that needs it, after that directory's own ancestors. Two existing ancestor directories needed by the same line keep their input order. Inserted directories are created at that same moment, shallowest first, then by path. An already parent-first list is unchanged, including a missing final newline. Reordered output is newline-terminated.
- A missing parent is exit 2 and the message names the path. `--add-parents MODE UID GID` inserts `dir <path> <MODE> <UID> <GID>` instead. A non-dir parent, a duplicate path, a bad path, a bad field, an unknown type, or a control character is exit 2. Success is exit 0 and no stderr.
- `--check` does not reorder and writes nothing on success. On a valid list that is not parent-first it exits 1 and names the first offending line. Invalid input is still exit 2. `--check` with `--add-parents` is exit 2.
- No `install.manifest` converter. A row has path, mode, owner, and group, and has no entry type and no host location for a `file` line.
- Tests stay on the list. Nothing builds `gen_init_cpio`. `tools/frame/CPIO-ORDER.md` records the script sha256.

## Files

- `tools/frame/cpio-order.sh`
- `tools/frame/CPIO-ORDER.md`
- `tools/frame/tests/cpio-order/run.sh`
- `tools/frame/tests/cpio-order/fixtures/sample-shaped.txt`
- `Makefile` (`make test` runs the new runner the same way as the other `tools/frame/tests/*` runners)
- this plan

## Tests

- An already parent-first list, including comments, a blank line, a symlink target `..`, and a host location `..`, is byte-identical. The sample-shaped fixture is byte-identical, including from stdin.
- A child before its parent is reordered, and an unrelated directory that already followed the child stays after it. Deep nesting and a `file` line with two parents (`/bin` and `/sbin`) follow the same rule. Two runs `cmp` equal.
- A missing parent exits 2 and names the path. `--check` on that input is also exit 2. `--add-parents` inserts the missing chain and keeps an existing directory line as written.
- Duplicates, `..`, `.`, a relative path, a trailing slash, `//`, a file used as a parent (including when the file line is later), a short field count, CR, a tab, NUL, and an unknown type are rejected.
- `--check` on a parent-first list exits 0 with empty stdout. On a child-first list it exits 1 and names that line. It does not write a reordered list.
- Each case runs under host `sh`/`awk` and under BusyBox `sh`/`awk`.

## Out of scope

Device trees, `~/pf1007`, `adb`, `fastboot`, `sunxi-fel`, building `gen_init_cpio`, third-party code, and any growth of `tests/flows/known-failing.txt`.
