# cpio-order

`tools/frame/cpio-order.sh` is a build-host filter for a Linux `gen_init_cpio` list. `gen_init_cpio` writes archive entries in list order. The kernel unpacker drops a child, or creates it with default permissions, when its parent directory is not already in the archive. The filter puts every entry after its parent directory. An already parent-first list is left byte for byte, including a missing final newline. Reordered output is newline-terminated. It does not run `gen_init_cpio` and it does not open the host files named on `file` lines.

```sh
tools/frame/cpio-order.sh list.txt > list.ordered
tools/frame/cpio-order.sh --check list.txt
tools/frame/cpio-order.sh --add-parents 0755 0 0 list.txt > list.ordered
```

With no file argument, or with `-`, it reads stdin. `--check` and `--add-parents` together are an error.

## Order

The output follows the input. A directory that appears after something inside it is moved to immediately before the earliest descendant that needs it, after that directory's own ancestors. An unrelated entry that already sat after that descendant stays after it. Two existing ancestor directories required by one line keep the order they had in the input. Hard-link names on a `file` line are archive paths on that same line, so every one of their parent directories is emitted before the line.

`--add-parents MODE UID GID` inserts a missing directory as `dir <path> <MODE> <UID> <GID>` at that same point. Several inserted directories come out shallowest first, then in byte order of the path (`LC_ALL=C`). `MODE` is 1 to 7 octal digits. `UID` and `GID` are decimal, from 0 through 4294967295. An existing directory line is kept as written.

## Lines that are kept

A comment is a line whose first byte is `#`. A blank line is empty or contains only spaces. Those lines stay with the following entry and move with it. Lines after the last entry stay at the end. A `#` after a leading space is not a comment.

## What is rejected

Exit 2, one line on stderr, and no stdout. Success is exit 0 and no stderr.

Archive paths are the name field and any hard-link names. The `file` location and the `slink` target are not archive paths: a location may be a relative host path, and a symlink target may be `..`. An archive path must start with `/` and must not contain an empty component, a `.` component, a `..` component, or a trailing slash.

| type | fields after the type word |
|---|---|
| `file` | name, location, mode, uid, gid, then zero or more hard-link names |
| `dir`, `pipe`, `sock` | name, mode, uid, gid |
| `slink` | name, target, mode, uid, gid |
| `nod` | name, mode, uid, gid, `b` or `c`, major, minor |

Any other type is rejected. Any other field count is rejected. Mode is 1 to 7 octal digits. uid, gid, major, and minor are decimal 0 through 4294967295. A duplicate archive path is rejected. A parent that exists as something other than `dir` is rejected. A missing parent is rejected unless `--add-parents` is set; the message names the path.

A byte below space, CR, a tab, NUL, or DEL is a control character and is rejected. The NUL message names the line that contains it.

## `--check`

`--check` does not reorder and writes nothing to stdout. Exit 0 means every entry's parent directory is already earlier in the file. Exit 1 names the first line that appears before its parent directory. Invalid input is still exit 2.

## install.manifest

There is no converter from `tools/frame/install.manifest`. A manifest row is `path mode owner group`. It does not say whether the path is a directory, and a `file` line also needs a host location. Merging manifest rows into a list still has to supply that.

## sha256

| repo file | role | sha256 |
|---|---|---|
| tools/frame/cpio-order.sh | build host | `7facb855b4220999a5eb3a92e6953c724a2881062bf17be812a2a3f5b34ee1e2` |

`make test` runs `tools/frame/tests/cpio-order/run.sh`. The tests compare list text. They do not build `gen_init_cpio`.
