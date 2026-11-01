# F13 and F27 host equals frame

Spec: `/tmp/pr8/FLOWS.md`, `/tmp/pr8/RULINGS-v6.9.md`. Head `b710c82`. Frame logs: `~/pf1007/logs/flows-b710c82/`.

Wrong outcome: production (non-`PF_DEV_HOOK`) chip or source status changes, `synology.c` / `wpa_ctrl.c` / wpa-gen / timeset are edited, the frame binary gains `pf_type_bounds_test` or a dev hook, or the host runner still passes F13/F27 while the frame fails them.

## Decisions

- Reproduce on the host runner before any product change. F13 seeds `source synology` and starts the real fetcher the frame starts, then waits for a non-`ok` `synology.state` before Settings. F27's slideshow "source unreachable" uses `fault syno unreachable` and does not write `fail_count=2`.
- A seeded Synology source with no explicit fault is healthy only under `PF_DEV_HOOK`. An armed non-ok syno fault forces the 20s chip on the next idle, including when the state file has `fail_count=0`. `pf_status_chip_problem` stays as it is. `storage_full` and `ok` do not force 20s.
- `out/sim-run` goes through `pf_dev_hook_prepare_run` (lstat, euid, mode 0700, not a symlink). A bad existing directory is refused.
- `pf_type_bounds_test` compiles only with `PF_TEST`. Test, asan, screenshot, and flow builds define it. Frame and frame-dev do not.

## Units

1. Runner only. Show F13 and F27 fail on the current product.
2. Hook-only health and chip override. F13 and F27 then pass. No production change.
3. Sim-run directory check. `PF_TEST` guard. `nm` the frame binary.
4. `make test` with a fresh `TMPDIR`: 9 pass, F02 known-failing, 0 fail.

## Tests

- Before unit 2: `pf1007-flow --flow F13` fails wanting 05s. `pf1007-flow --flow F27` fails wanting 20s.
- After unit 2: those two pass, and F25 still reaches 05b on an explicit cert fault.
- `nm out/frame/pf1007-ui` has no `pf_type_bounds_test`.
