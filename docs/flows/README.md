# Flow harness

`make test` runs `out/bin/pf1007-flow`, which reads `docs/flows/FLOWS.md` and drives F01–F28. A cell or end_state line that contains `TBD-spec`, a `[v6.9]` title or step, or a screen this tree does not render (`30p2`, `37`, `38` and their legend suffixes) is pending. Pending is not a failure. The runner does not invent an expectation for those cells.

`tap X Y` on the dev hook is a layout point of the current orientation: 1280×800 in landscape and 800×1280 in portrait. It is not a raw panel pixel. Landscape (LVGL rotation 270) stores `pf_lvgl_rot270_pixel` of that point. Portrait (rotation 0) stores the point as given. `query` reports the live screen, including `10` while the settings-hold panel is up and `20d` while the night note is up. Details are in `docs/HOOKS.md`.

## Known-failing (Nick, 2026-10-20)

`tests/flows/known-failing.txt` lists flows the product does not implement. One entry per line:

```
F08  clock-closed check goes to 06tm-clock-closed; spec says 06c stays busy
```

`#` comments and blank lines are allowed. The parser rejects a malformed line, an unknown flow id, and a duplicate. That rejection fails the run.

A run passes when every flow that is not on the list passes. Pending stays pending, including a listed flow that is still pending. A listed flow that fails is reported as `known-failing` and does not fail the run. A listed flow that passes is not silent. The runner prints this on stderr and again in the summary:

```
!!! KNOWN-FAILING FLOW NOW PASSES: F08 -- remove it from tests/flows/known-failing.txt !!!
```

That unexpected pass does not fail the run. Remove the line.

The summary line is:

```
flows: N pass, M pending, K known-failing, U unexpected-pass, F fail
```

`N + M + K + U + F` is 28. `make test` exits non-zero when `F > 0` or a list check fails.

`tests/check_known_failing.sh` compares the working tree to the file at `git merge-base HEAD origin/main`. A missing file there is an empty list. If the list gains an entry, the check fails. Shrinking or staying equal is fine. A larger list is approved by CODEOWNERS review: `.github/CODEOWNERS` names `@PixnBits` for `tests/flows/known-failing.txt`, `tests/check_known_failing.sh`, and `.github/CODEOWNERS`. There is no commit-message phrase and no environment variable that skips the check. If git is unavailable, `origin/main` is missing, or merge-base fails, the script exits nonzero. `make test` runs `--self-test`: a PATH without git fails, a directory that is not a repository fails, a repository without `origin/main` fails, an unrelated history fails merge-base, a malformed list fails, growth fails even when a commit message contains the old approval phrase, an equal list passes, and shrinking passes.
