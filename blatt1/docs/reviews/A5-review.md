# Review A5 – 2026-12-06 – Verdict: PASS

Reviewed commit: f9ff064 (blatt-PavelPustovoit). Scope: A5-A spinlock (unchanged since M1), A5-B spin barrier,
`--barrier spin` in `barrier_test`/`grid`, `tests/spin_race_control.c`, plus re-check of A4 findings F1/F2.

## Summary (3 lines)
TTAS spinlock and generation-based spin barrier are correct for every interleaving; acquire/release pairs give the
required happens-before for the grid; reset-before-publish is right, and the mutants show it is needed.
Build is warning-free, `make test` 236/236, `run_sanitizers.sh all` 108/108, my own TSan runs 3x each are clean, and
the stress, oversubscription and taskset loops all pass. A4 F1 and F2 are fixed. Only NITs are open.

## Findings
| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | NIT (experiments) | src/spin_barrier.c:54, tests/run_tests.sh (A5-B block) | Spin runs are very sensitive to background load. My first 200-loop of `barrier_test --barrier spin` ran at the same time as the sanitizer suite (TSan `grid --threads 23` spinning, load avg 24 on 8 CPUs). 5 of the first 19 iterations (T = 6..8, R = 2000) hit the 20 s `timeout`. The identical parameters and seeds then passed 200/200 on an idle machine. This is the expected cost of spinning when oversubscribed, not a bug. | os-experimenter: never run spin benchmarks in parallel with other jobs, and record the load (`uptime`) in RUNLOG. The report can use this as a qualitative E5 observation. |
| F2 | NIT | src/spin_barrier.c:42 / src/spin_barrier.h:87 | Every arriver reads `b->n` from the generation line, which the last arriver invalidated in the previous round. That costs one extra shared miss per crossing; the effect is negligible. | Optional: none needed. Possibly mention it in the report's cache-line discussion. |
| F3 | NIT (report) | src/spinlock.h:11-12 | The TTAS lock is unfair: starvation is possible in theory. The header documents this. | Mention it in the report next to the mutex comparison (E5). |

No BLOCKER, no MAJOR, no MINOR.

### A4 findings re-check
- **A4 F1 fixed.** `src/barrier_test.c:365` now uses `parse_long(optarg, 1, …)`. `--spurious-us 0` exits 2 with
  "must be in 1..1000000", and `--barrier spin --spurious-us 5` exits 2. Tests and sanitizer runs moved to `--spurious-us 1`.
  A cond run with U=1 gives 3049 injections, OK.
- **A4 F2 fixed.** `src/grid.c:316` is `if (isnan(d) || d > md) md = d;`. Once md is NaN, `d > NaN` is always false, so
  the NaN sticks (a later NaN d writes NaN again). `res.max_diff <= cfg.tol` (grid.c:483) is then false, so the check
  fails. The comment is accurate.

## Correctness argument

### Compliance
- `grep -nE 'pthread_barrier|pthread_spin|pthread_rwlock|sem_(init|wait|post)|#pragma omp|<thread>|atomic_wait|futex|sched_yield'`
  on src/ finds comments only. The `volatile` hits are `__asm__ __volatile__` optimisation barriers (grid.c:129, 221),
  the ARM `yield` asm (spinlock.h:52), and the documented racy counter (counter.c:67, race variant only).
  None of them is used for synchronization.
- Atomics: `grep stdatomic|atomic_|_Atomic` outside `spinlock.*`/`spin_barrier.*` finds nothing in src/ (counter.c,
  barrier_test.c and grid.c only call the primitives). The only other user is tests/spin_race_control.c, a TSan control
  that is not part of `make`.
- The spin primitives use no mutex, no cond, no futex, no atomic_wait and no sleep (spinlock.c:25-35,
  spin_barrier.c:38-55).
- **PAUSE hint** (`cpu_relax`, spinlock.h:47-54): `__builtin_ia32_pause` / ARM `yield` is a pipeline hint. It does
  not block, does not enter the kernel, gives up no CPU to the scheduler and creates no memory ordering, and correctness
  does not depend on it (an empty `cpu_relax` would be equally correct). Compliant. No `sched_yield`, which is consistent
  with the sheet ("pure busy waiting") and is what E5 measures.
- Alignment: both structs use `_Alignas(64)` members. The instances live on the stack inside `struct test_state`
  (barrier_test.c:204) and `struct grid_state` (grid.c:245), or are static (spin_race_control.c), so the alignment is
  honoured. No `malloc` of these structs.

### A5-A TTAS spinlock (spinlock.c)
Shared data: `locked` (atomic_bool). Invariant: `locked == true` exactly while one thread is between a successful lock
and its unlock.
- **Mutual exclusion:** a thread leaves `lock` only when its `atomic_exchange(&locked, true)` returns false
  (spinlock.c:25). All modifications of `locked` form one modification order. Each exchange reads the immediately
  preceding value in that order and writes `true`. So after a `false` (initial value or unlock store), exactly one
  exchange reads `false`, and every later exchange reads `true` until the next unlock. Two owners would need two
  exchanges reading the same `false` write, which is impossible for RMWs.
- **Synchronizes-with pair:** unlock = `store(false, release)` (spinlock.c:35), and the winning lock is
  `exchange(acquire)` (spinlock.c:25), which reads exactly that store. So release-store sw acquire-RMW, and every write
  of the previous critical section happens-before every access of the next one. The inner `load(relaxed)` (line 27) is
  only a hint. It never grants ownership, so it needs no ordering. Failed exchanges are harmless (they write `true` over
  `true`).
- Progress: after the unlock, some waiter's next exchange succeeds (lock-free, not starvation-free, see F3).

### A5-B spin barrier (spin_barrier.c)
Shared data: `count` (atomic_int, line 1), `generation` (_Atomic uint64_t, line 2), `n` (plain, written only before
pthread_create, then read-only: no race). Invariant: between rounds count = 0. During round g, count = number of
arrivals in round g < n and generation = g. Only the n-th arriver of round g writes generation (once: g -> g+1).

**First generation read (line 38) is correct, it cannot be stale and it cannot be "too new":**
- *Not stale:* when thread X calls wait for its k-th time (round g = k-1), it has already observed generation = g. Either
  it read g in its spin loop (line 54), or it wrote g itself as last arriver (line 48), or g = 0 is the initial value.
  The load at line 38 is sequenced after that read or write, so read-read / write-read coherence returns a value >= g.
- *Not too new:* generation can become g+1 only after n fetch_adds of round g, and X's own fetch_add (line 42) comes
  after its load. Each thread arrives exactly once per round, because it cannot start round g+1 before it has seen g+1.
  So the load returns exactly g. That is why the load must be **sequenced before** the fetch_add. My mutant `m_late`
  (load after the fetch_add) hung in 2/3 runs: the last arriver bumps g -> g+1 between the waiter's fetch_add and its
  load, the waiter takes my_gen = g+1 and waits for g+2, which never comes.
- *Not leaving early / not hanging:* a waiter exits only when it reads generation != my_gen, i.e. g+1, which is written
  after all n arrivals of round g. While a thread spins, generation is in {g, g+1}: round g+1 cannot complete without
  this thread. So no ABA is possible. A wrap-around would need 2^64 rounds, and only `==` is used. Once g+1 is written,
  coherence guarantees the spinner eventually reads it, and no wake-up can be lost because nobody sleeps.
- Exactly one last arriver per round: the n RMWs of a round return 0..n-1, each exactly once. n = 1: the fetch_add
  returns 0 == n-1, so the thread never spins (tested T=1).

**Why count must be reset BEFORE generation is published, with a trace of the reversed order (n = 2, threads A, B):**
```
round 0: A: my_gen=0; fetch_add(count) -> 0      (count=1) ; A spins on gen==0
         B: my_gen=0; fetch_add(count) -> 1 == n-1 (count=2) ; B is last
REVERSED B: fetch_add(gen) -> gen=1                          <- published first
         A: sees gen=1, leaves, enters round 1: my_gen=1; fetch_add(count) -> 2 (count=3), 2 != 1 -> spins on gen==1
         B: store(count, 0)                                  <- erases A's round-1 arrival
         B: enters round 1: my_gen=1; fetch_add(count) -> 0 (count=1), 0 != 1 -> spins on gen==1
         => nobody ever returns n-1 in round 1: A and B spin forever (deadlock).
```
(For any n >= 2 the erased arrival leaves only n-1 counted arrivals in round 1, so no fetch_add returns n-1.) In the
correct order, the relaxed reset (line 45) is sequenced before the release increment (line 48). Every thread that
acquires the new generation therefore has reset hb its next fetch_add, so by write-write coherence the reset precedes
that fetch_add in count's modification order, and the round starts at 0. Mutant `m_order` (swapped lines) hit the
`timeout` in 3/3 runs (T=4, R=20000).

**Happens-before chain, grid barrier #1** (thread A writes its dst rows, thread B then reads A's boundary rows):
```
A: writes dst rows  --sb-->  A: fetch_add(count, acq_rel)          [release part]
     --rf/release sequence--> L: fetch_add(count, acq_rel) returns n-1   [acquire part]  (sw: A's RMW heads a release
                                                                          sequence of later RMWs on count, read by L)
L: --sb--> store(count,0,relaxed) --sb--> fetch_add(generation, 1, release)
     --sw--> B: load(generation, acquire) reads g+1  (line 54)
B: --sb--> reads A's rows after the barrier
```
So A's writes hb B's reads, by transitivity. If A == L or B == L, the corresponding link is just sequenced-before.
**Barrier #2 / `cur`:** thread 0 writes `s->cur = 1 - cur` (grid.c:225) between #1 and #2. The same chain through
barrier #2 (thread 0's fetch_add release, then L, then generation release/acquire) makes the write hb every thread's
`const int cur = s->cur` (grid.c:216) in the next iteration. The opposite direction (WAR) is covered as well: each
thread reads `cur` before barrier #1, and that read hb thread 0's write after barrier #1 via the same chain. So there
is no race on `cur` and no torn half-iteration. TSan confirms this: grid spin clean in 30+ runs. The relaxed mutants
`m_relgen` (generation increment relaxed) and `m_relcnt` (count fetch_add relaxed) are reported by TSan 3/3 each on the
grid, i.e. both links of the chain are necessary and TSan sees the difference.

**Cache lines:** `count` and `generation` are each `_Alignas(64)` (spin_barrier.h:85-86), so spinners read the
generation line in Shared state, and the arrivers' RMWs on count do not invalidate it. `volatile` is not used anywhere
in the primitives.
**SPIN_SEQCST:** `-DSPIN_SEQCST` switches every order to seq_cst (spinlock.c and spin_barrier.c). In my scratch build
with `-DSPIN_SEQCST` the generated code changes (seq_cst store becomes `xchg`/`mfence`: 1 vs 0 occurrences in
spin_barrier.s), so the macro is effective. The Makefile `EXTRA_CFLAGS` hook is present (Makefile:23-26).

### Timing / drivers
Same timed region as A4 (gate -> join). The spin barrier adds only a switch case. CSV columns are checked by tests
(`barrier_test,spin,3,10,2,verify=1;spur=off,0,1`, `grid,spin,3,10,5,imb=2;work=7,0,1`).

## Tool results (command -> result, short)
- `make clean && make` -> 0 warnings (-Werror), all 5 programs built. `make debug tsan` -> OK.
- `make test` -> `== summary: 236 passed, 0 failed ==` (1m35s).
- `bash tests/run_sanitizers.sh all` -> `== summary: 108 passed, 0 failed ==` (6m12s), including
  `tsan spin_race_control barrier-real/lock-real ... clean` and
  `tsan detects the intended race in spin_race_control barrier-relaxed/lock-relaxed (exit 66)`, so the tool works on the spin paths.
- Own TSan runs (`setarch -R`, `halt_on_error=1`), 3x each, all rc=0 with 0 warnings:
  `barrier_test --barrier spin` T=1 R=1000, T=2 R=5000, T=6 R=2000 jitter 5, T=9 (oversubscribed) R=10;
  `grid --barrier spin` T=5 N=34 K=40, T=4 N=6 K=30; `counter --variant spin` T=4 n=20000 (actual=80000, lost=0).
- Helgrind/DRD: deliberately not run on spin paths. They do not model C11 atomics, so every acquire/release hand-over
  would be a false positive. The suite skips them with an INFO line, and TSan (which models atomics, positive control
  above) is the tool of record. memcheck on spin paths: `barrier_test spin T=2 R=50` -> "All heap blocks were freed",
  0 errors. The suite's memcheck counter/barrier_test/grid spin runs pass.
- Mutants (scratch copies, src/ untouched):
  | mutant | result |
  |---|---|
  | m_order: publish generation before reset | timeout 3/3 (deadlock) |
  | m_late: read my_gen after fetch_add | timeout 2/3 |
  | m_relgen: generation increment relaxed | TSan race 3/3 (grid T=4) |
  | m_relcnt: count fetch_add relaxed | TSan race 3/3 (grid T=4) |
  | original | 3/3 OK, TSan clean 3/3 |

## Tests run (matrix + counts, loop iterations)
| run | iterations | failures |
|---|---|---|
| `barrier_test --barrier spin`, T = 1..8 (i%8+1), R=2000, jitter 0..2 us, seed i, timeout 20 s (idle machine) | 200 | 0 |
| (same loop during the sanitizer suite, load avg 24) | 19 before abort | 5 timeouts, see F1; same params later 0 fail |
| `grid --barrier spin`, T = 1..8, N = 3..42, K = 1..17 | 200 | 0 |
| oversubscribed T=32 (4P): `barrier_test` R=20 + `grid` N=40 K=5 | 40 | 0 |
| `taskset -c 0`: `barrier_test` T=4 R=20 (0.49 s, ~12 ms per barrier) + `grid` T=3 N=18 K=5 | 40 | 0 |
| TSan own runs (7 configs x 3) + suite (13 spin configs x 3 + 4 controls) | 64 | 0 |
| `make test` / `run_sanitizers.sh all` | 236 / 108 | 0 / 0 |
