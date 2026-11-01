# Slow accel rotation

## Goal

Automatic commits from two consecutive samples of a new pose when the sc7a20 stays at its 1 Hz boot rate (about 6.8 s between publishes).

## Wrong if

- A fixed 2000 ms gap still drops that candidate.
- A fast read (well under 1 s) no longer turns in about 1.5–2 s.
- The main loop blocks, the 25 Hz write becomes fatal, or root/stage2/init changes appear.
- A disagreeing, flat, tied, weak, failed, or blocked sample can commit.

## Decisions

- The reader publishes how long the blocking 3-axis read took (`read_ms`). That is the measured period. It is not the gap being judged.
- Freshness limit is `max(2000 ms, read_ms * 5 / 2)`, and never more than 30 s. `read_ms` of 0 keeps the 2000 ms floor, so scripted 1 s samples stay as they are.
- The 1500 ms span stays. Two samples about 1 s apart still need a third. Two samples 6.8 s apart commit on the second.
- A repeated seq inside the limit does not cancel. Past the limit, it does.
- At 1 Hz the read is about 6 s, the limit is 15 s, and the worst case is two periods: about 13.6 s.

## Files

- `platform/accel.h`, `platform/accel.c` — limit, measured read, classifier.
- `ui/app.c` — poller uses the same limit.
- `tests/test_accel.c`, `tests/test_touch_asan.c` — scaled unit cases and `slow_*`.
- `docs/HOOKS.md`, `docs/OPEN_QUESTIONS.md` — the 1 Hz sentence that said Automatic does not rotate.

## Out of scope

Root, stage2, init, PB06, and any change to the best-effort rate write.

Lesson: `~/.grok/lessons/pf1007-autorot/slow-accel-gap.md`.
