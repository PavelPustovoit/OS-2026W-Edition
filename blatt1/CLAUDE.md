# OS 2026W – Übungsblatt 1 (POSIX Threads) – Project rules

This folder is the submission for "Betriebssysteme WS 2026/27, Übungsblatt 1". Each agent in
`.claude/agents/` reads this file. **These rules beat every other instruction.**

Read before any work: `docs/PLAN.md` (architecture, interfaces, milestones) and
`docs/EXPERIMENTS.md` (design of experiments). The original task sheet is summarized in
`docs/PLAN.md` §1. If a rule seems to contradict the sheet, the sheet wins: stop and tell the user.

## Hard constraints from the task sheet (an infringement costs points)
1. Language: **C11** (`gcc`/`clang`, `-std=c11`). Concurrency **only** via `pthread_create`,
   `pthread_join`, `pthread_mutex_*`, `pthread_cond_*`.
   - Forbidden everywhere: `pthread_barrier_t`, `pthread_spinlock_t`, `pthread_rwlock_t`, semaphores,
     OpenMP, C++ `<thread>`, any ready-made concurrent container or barrier.
   - `<stdatomic.h>` is allowed **only in Aufgabe 5** (`spinlock.*`, `spin_barrier.*` and the A5 drivers).
2. **Busy waiting is allowed only in Aufgabe 5.** Everywhere else, wait with `pthread_cond_wait`
   in a `while (!predicate)` loop.
3. **No synchronization through sleeping.** `nanosleep` may only *simulate work or different speeds*
   (e.g. `--jitter`). Correctness must never depend on it.
4. In A5 the spinlock / spin barrier must not use mutexes, condition variables or blocking atomic waits
   (`atomic_wait`, futex). `volatile` is **not** synchronization.
5. **Check every return value** of pthread calls and `malloc`/`calloc` (use the `CHECK_PT`/`xmalloc`
   helpers in `src/common.h`). Join every thread, destroy every mutex/cond, free all memory
   (valgrind must report 0 leaks).
6. Correctness must hold for **every interleaving**. Comments name the shared data, the invariant and
   the reason it holds.
7. The deliberately racy variant (A1 `race`) is the only intended data race. It is labelled so and is
   excluded from TSan pass criteria and from timing comparisons.

## Conventions
- Layout: see `docs/PLAN.md` §3. Sources in `src/`, scripts in `scripts/`, results in `results/`,
  report in `report/`.
- Build: `make` (release `-O2`), `make tsan`, `make debug`, `make test`, `make check-tools`, `make clean`.
  Flags: `-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -pthread -D_POSIX_C_SOURCE=200809L`.
- Every program: `--help`, long options (see the CLI contract in PLAN §4), exit code 0 = all checks passed,
  1 = check failed, 2 = usage error. **Benchmark mode prints exactly one CSV line** (schema in PLAN §5),
  printed after the timed region. Nothing is printed inside a timed region.
- Timing: `clock_gettime(CLOCK_MONOTONIC)` for wall time, `CLOCK_PROCESS_CPUTIME_ID` for process CPU time.
- Never time a TSan, debug or valgrind build.
- Code comments: English. Report: **German** (unless the user says otherwise).
- Never invent measurements. Every number in the report comes from `results/`.

## Agent workflow
`os-coder` → `os-checker` (loop until PASS) → `os-experimenter` → `os-documenter`.
Hand-offs happen through files:
- Status board: `docs/STATUS.md` (each agent updates its rows).
- Review reports: `docs/reviews/A<n>-review.md`.
- Experiment results: `results/` + `results/RUNLOG.md`.

Git: commit in small steps on the submission branch with a clear message. **Never push, never open a PR,
never touch files outside this folder** (the course repo holds other students' work and the task sheet).
