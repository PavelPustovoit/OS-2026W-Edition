# Review A1 – 2026-12-05 – Verdict: PASS

Round 2. Reviewed commit `ce343d6` (fixes for round 1 at `f43acf5`) on branch `blatt-PavelPustovoit`: `src/counter.c`,
`src/common.c`, `tests/run_tests.sh`, `tests/run_sanitizers.sh`, `docs/PLAN.md` (Deviations).

## Summary (3 lines)
F1 (MAJOR) is fixed. The `local` hot loop is now a register-only add loop (checked in the disassembly) and its time scales with N (T=8: 0.7 ms / 2.9–4.8 ms / 0.58–0.67 s for N = 1e3 / 1e6 / 1e9). F2, F4, F5 and F6 are also fixed and verified.
Build has 0 warnings, `make test` gives 27/27, `make sanitize` gives 17/17. TSan is clean at T=2/8/32 (≥3 runs each) and flags the intended race. Helgrind and DRD now both detect the race (negative control) and stay clean on mutex/local.
There are no BLOCKER/MAJOR items. The remaining items are NITs: lost CSV lines after `_exit` (R2-1), untracked duplicates inside `blatt1/` (R2-2, corrects round-1 F8) and a report wording note on `local` (R2-3).

## Findings (round 2)

| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | closed | src/counter.c:98-106 | Verified. The `V_LOCAL` loop in `objdump -d build/release/counter.o` is now `e0: add $0x1,%rbp; add $0x1,%rax; cmp %rax,%r12; jne e0`. That is one add on `local` (`%rbp`), one on `i`, and no memory operand, so it has **no shared-memory access** and no fence. The empty asm emits no instruction. Afterwards comes exactly one `add %rbp,(%rbx)` between `pthread_mutex_lock`/`unlock`. The comment (counter.c:101-104) and the PLAN bullet (PLAN.md:259-265) describe it correctly as an optimisation barrier, not synchronization. | – |
| F2 | closed | tests/run_sanitizers.sh:45-56, 64, 104-105 | Verified. DRD uses `--check-stack-var=yes`. Negative controls: helgrind rc=9 "Possible data race … size 8", drd rc=9 "Conflicting load/store … size 8"; drd local rc=0 with 0 errors. | – |
| F3 | accepted | src/counter.c:63-67 | Not changed. The coder's reason is valid: `spin` uses a different lock, and the layout is correct. It belongs in the E1 explanation. | Mention it in the report. |
| F4 | closed | src/common.c:60-62 | `0x10`, `0X10`, `" 10"`, `"10 "`, `inf`, `nan`, `1e-1`, `1e19`, `9.3e18` → exit 2. `1e3`, `1E3`, `+5`, `1.5e1` (=15) → accepted. Because of MAX_N = 1e12, the `(long)as_double` cast is always in range. | – |
| F5 | closed | src/common.c:15-27 | Checked with an `LD_PRELOAD` shim that makes `pthread_mutex_unlock` return EPERM in a worker. The message `src/counter.c:93: pthread_mutex_unlock(&s->lock) failed: Operation not permitted` appears on stderr (unbuffered, so `fprintf` writes immediately), and the process exits with rc=1 at once, without hanging even though other workers are blocked on the still-held mutex. `<unistd.h>` is included. See R2-1 for the one side effect. | – |
| F6 | closed | tests/run_tests.sh:55 | `|| true` with `2>&1`, and the grep decides. | – |
| F7 | info | – | Unchanged: an environment note for os-experimenter (CPU-clock granularity on WSL2). | – |
| F8 | corrected → R2-2 | – | Round 1 wrongly said "repo root `../PLAN.md`". The untracked files are `blatt1/PLAN.md` and `blatt1/EXPERIMENTS.md`, **inside** the submission folder (repo top level is `OS-2026W-Edition/`). | see R2-2 |
| R2-1 | NIT | src/common.c:20, src/counter.c:292 | `_exit` skips stdio flushing. When stdout is a pipe or file (which is how benchmark scripts run it), the CSV lines of reps that **already finished** are lost if a later rep dies. Shim test: `--reps 3 --csv > out.txt` with a failure in rep 1 → rc=1, 0 lines in out.txt (rep 0 was done). This does not affect correctness because the exit code is 1 and the run would be discarded anyway, and losing stderr is not an issue. | Optional: `fflush(stdout)` after each rep's output line in main (outside the timed region), so finished reps survive a later fatal error. Do **not** add `fflush` in `die_pt`. |
| R2-2 | NIT | blatt1/PLAN.md, blatt1/EXPERIMENTS.md (untracked) | These are untracked duplicates inside the submission folder that differ from `docs/`. A later `git add .`/`git add -A` in `blatt1/` would commit them into the submission. | Delete them (the user decides), or add them to a local `.git/info/exclude`. Always stage with explicit paths. |
| R2-3 | NIT (report) | docs/PLAN.md:263 ("same N increments as the other variants") | This is true as a count, but the per-increment cost differs: `local` is one register add, `race` is load/add/store on memory (disassembly 0x148-0x154), and mutex/spin add two calls. "ns per increment" of `local` is therefore a lower bound for "work without sharing", not "the same work without the lock". | State this in the E1 interpretation in the report. |

## Correctness argument

The synchronization code has not changed since round 1 except in the `local` loop body. The full argument is in the round-1 section below and still holds. Delta for round 2:

- **local (counter.c:98-110):** shared data is `s->counter`, protected by `s->lock`. `local` and `i` are automatic variables of each worker and live in registers `%rbp`/`%rax`. The asm statement has only a register `+r` operand and no `"memory"` clobber, so it neither reads nor writes memory and creates no ordering. It only stops gcc from seeing the value of `local` after each iteration, which prevents the closed-form fold. Nothing shared is touched in the loop, so there is no data race and no false sharing for any interleaving. The single `counter += local` runs under `lock`, so the mutex invariant from round 1 applies (counter = sum of merged locals after each CS, and T·N after all joins). TSan on `local` at T=2/8/32 is clean, and so are helgrind and drd (with stack vars).
- **The asm is not a sheet violation.** It is neither a concurrency API nor busy waiting nor an atomic. It is a GCC/Clang extension that is accepted under `-std=c11 -Wpedantic -Werror` (spelled `__asm__`). The sheet requires gcc/clang, so this is acceptable.
- **die_pt/_exit:** `_exit` is async-signal-safe and may be called from any thread while others run. It ends the whole process at once, and no atexit handler or stdio flush is required for correctness. stderr is unbuffered, so the diagnostic is out before `_exit`. The only loss is buffered stdout (R2-1).
- **Timed region:** unchanged (counter.c, `run_once`). The work in `local` now lies inside it.

**Timing test (run_tests.sh:63-73), is it flaky?** T=1, min of 3 reps, requires wall(1e9) ≥ 10·wall(1e6). The ideal ratio is about 1000. Measured ratios: idle 30 iterations, min ratio 325, 0 failures; under 16 CPU hogs (2× oversubscription) 20 iterations, min 231, 0 failures; `taskset -c 0` plus 4 hogs pinned to CPU 0, 8 samples, 1e6: 0.43–0.80 ms vs 1e9: 2.09–2.37 s (ratio ≈ 2700–5400). A false failure needs all 3 reps of N=1e6 to be delayed by > 40 ms (or 1e9 to run 25× faster than physically possible), so it is **not flaky in practice**. It catches the regression reliably: a folded loop gives a ratio of ≈ 1. It costs ≈ 1.3 s per `make test`. It is not run on debug or TSan binaries (`make test` → `build/release` only), so -O0 cost does not matter.

## Tool results (round 2)

| Command | Result |
|---------|--------|
| `make clean && make` | 0 warnings (`grep -ci warning` = 0) |
| `make test` | **27 passed, 0 failed**. `local time grows with N (1e6: 0.000496s, 1e9: 0.425s)`. race lost = 954 772 / 2 798 667 / 5 680 883 (T=2/4/8, info) |
| `setarch x86_64 -R make sanitize` | **17 passed, 0 failed** (TSan 6 configs × 3 + race detected exit 66; memcheck ×4; helgrind/drd mutex+local clean; helgrind/drd race detected) |
| TSan `--variant {mutex,local,spin} --threads 32 --n 5000 --reps 2`, 3 runs each | 0 failures, 0 warnings |
| TSan `--variant race --threads 4 --n 10000` | `WARNING: ThreadSanitizer: data race` at `worker src/counter.c:86` (intended, confirms the tool works) |
| `valgrind --tool=drd --check-stack-var=yes` race / local | rc=9 "Conflicting load/store … size 8" / rc=0, 0 errors |
| `valgrind --tool=helgrind` race | rc=9 "Possible data race during read/write of size 8" |
| memcheck `--leak-check=full` local T=4 N=1000 reps 3 | `in use at exit: 0 bytes`, 0 errors |
| `objdump -d build/release/counter.o` (worker) | local: register-only loop at 0xe0-0xeb, then one locked `add %rbp,(%rbx)`. race: memory load/add/store 0x148-0x154. mutex/spin: calls each iteration |
| Forbidden-API grep | comment hits only (spinlock.c:3, spinlock.h:24). Atomics only in spinlock.{h,c} |
| LD_PRELOAD fault injection (unlock → EPERM) | stderr message + rc=1, no hang. Finished-rep CSV lost on stdout redirect (R2-1) |

## Tests run (round 2)

| Test | Config | Iterations | Result |
|------|--------|-----------|--------|
| Functional suite | `make test` | 1 × 27 | 27/27 PASS |
| Sanitizer suite | `make sanitize` | 1 × 17 | 17/17 PASS |
| Stress (oversubscribed T=4P) | mutex, local, spin; T=32, N=2000, release | 200 each | 0 failures |
| Single CPU `taskset -c 0` | mutex, local; T=8, N=2000 | 200 each | 0 failures |
| Single CPU `taskset -c 0` | spin; T=8, N=500, timeout 60 s | 200 | 0 failures, 0 timeouts |
| Timing test robustness | idle / 16 hogs / taskset -c 0 + 4 hogs | 30 / 20 / 8 | 0 failures, min ratio 231 (threshold 10) |
| Timing sanity | local T=8 N ∈ {1e3,1e6,1e9}, 3 reps | 3 each | wall 0.74–0.87 ms / 2.9–4.8 ms / 0.58–0.67 s (cpu 4.1–4.8 s at 1e9); matches the coder's claim |

**For os-coder:** no BLOCKER/MAJOR. Optional NITs: R2-1 (flush stdout per rep), R2-2 (keep the untracked duplicates out of commits), R2-3 (report wording).

---

# Round 1 (history, commit f43acf5) – Verdict: FAIL

### Summary (3 lines)
Synchronization is correct for every interleaving: mutex, local and spin always give T·N. TSan is clean (mutex/local/spin at T=2, 8 and 32, each config ≥ 3 runs) and flags the intended race. The build has 0 warnings, `make test` passes 24/24 and `make sanitize` passes 15/15.
**One MAJOR item:** `-O2` folds the `local` hot loop into a single addition (verified in the disassembly). The `local` timed region then holds no increments, and its time does not depend on N (≈0.4 ms for N = 1e3 … 1e9). That makes E1 (throughput, ns per increment, "≈T× faster") invalid.
There is also one MINOR tooling gap: DRD ignores stack variables by default, so the DRD runs in the suite never inspect the shared state.

### Findings

| ID | Severity | file:line | Problem | Suggested fix |
|----|----------|-----------|---------|---------------|
| F1 | **MAJOR** | src/counter.c:95-98 (and docs/PLAN.md "Deviations", last bullet) | gcc -O2 folds `for (i<n) local++` into `local = max(n,0)`. In `objdump -d build/release/counter.o` the `V_LOCAL` case is `cmovs %rax,%r12` followed by one `add %r12,(%rbx)` under the lock, with no loop. Measured with `--threads 8 --reps 3`: N=1e3 → 0.38–0.49 ms, N=1e6 → 0.41–0.50 ms, N=1e9 → 0.41–0.42 ms; `--threads 1 --n 1e12` → 0.08 ms. In E1 (docs/EXPERIMENTS.md, E1 table) this gives `local` an "ns per increment" of ≈5·10⁻⁵ ns and a throughput of ≈2·10¹³/s. The hypothesis "local ≈ T× faster than one thread" cannot be tested, because T=8 is actually *slower* than T=1 (thread wake-up/exit dominates). E1 would then compare "N·T lock operations" against "no work at all", and the report would explain the speed-up wrongly (compiler deletion instead of avoided contention). The PLAN deviation calls this "legitimate … part of why local is fast", which is the wrong argument for the presentation. | Keep the private per-iteration work without sharing anything. Option 1 is an empty compiler barrier in the loop body: `local++; __asm__ __volatile__("" : "+r"(local));`, which compiles under `-std=c11 -Wpedantic` and keeps `local` in a register, giving one add per iteration. Option 2 is `volatile long local` (a private stack slot, the same per-iteration cost as `race`), with a comment that volatile is only an anti-optimisation here and not synchronization. Add a check that `local` wall time grows with N, e.g. N=1e9 at least 10× N=1e6 at T=1. Rewrite the PLAN deviation to match. |
| F2 | MINOR | tests/run_sanitizers.sh:50, 85-88 (state on the stack: src/counter.c:125) | DRD's default is `--check-stack-var=no`, and `struct counter_state` lives on main's stack. So the "PASS drd counter mutex/local" results are vacuous. Evidence: `drd … --variant race --threads 4 --n 100000` gives `ERROR SUMMARY: 0 errors`. With `--check-stack-var=yes` DRD reports `Conflicting load/store … size 8` on the race, while mutex/local stay at 0 errors. | Pass `--check-stack-var=yes` when `tool == drd`. Add a negative control: helgrind/drd on `--variant race` **must** report (the same pattern as the TSan race check). |
| F3 | NIT | src/counter.c:63-67 | `counter` and `lock` are on separate cache lines, so every contended critical section moves two lines between cores (mutex word + counter). The code is correct; this only matters for the explanation of E1. | Keep it as is but mention it in the report, or put `counter` on the lock's line (it is protected by that lock, so this causes no false sharing). |
| F4 | NIT | src/common.c:152-175 | `parse_long` accepts hex through the strtod fallback (`--n 0x10` → 16) and leading whitespace. This is harmless. | Reject inputs that contain `x`/`X`, or document the behaviour. |
| F5 | NIT | src/common.c:113-117 | `die_pt` calls `exit()` from a worker while other threads run. Two threads failing at the same time would call `exit` concurrently (not thread-safe). This only happens on an error path. | Accept it, or `fflush(stderr); _exit(EXIT_CHECK_FAILED)` in `die_pt`/`die_errno`. |
| F6 | NIT | tests/run_tests.sh:55 | Under `set -e` a crash in the text-mode check aborts the script before the summary line. | `out=$(...) \|\| true`, then the grep decides. |
| F7 | NIT (info for os-experimenter) | src/common.c:149-150 (environment) | On this WSL2 kernel (HZ=250, `CONFIG_TICK_CPU_ACCOUNTING=y`), `CLOCK_PROCESS_CPUTIME_ID` under-reports short regions. `--variant race --threads 1 --n 1e7` → wall 5.2–6.9 ms, cpu 1.5–4.2 ms, which is impossible for one busy thread. `--threads 2 --n 1e6` once gave cpu 0.06 ms against wall 2.4 ms. This is not a code defect. | E1/E5 should use timed regions ≥ ~100 ms (the default N = 1e6 for mutex is fine at ≈0.5 s), and RUNLOG should note the clock granularity. |
| F8 | NIT | `blatt1/PLAN.md`, `blatt1/EXPERIMENTS.md` (untracked; round 1 wrongly said "repo root", corrected in round 2) | Untracked copies inside `blatt1/` that differ from `docs/`. | Never commit them. Delete them or keep them ignored locally. |

### Correctness argument

**Shared data and protection (counter.c:63-71)**
| Data | Writers/readers while workers run | Protection |
|------|-----------------------------------|-----------|
| `counter` | all workers (mutex/local/spin) | `lock` (mutex, local) or `spin` (spin) |
| `racy_counter` | all workers (race) | none: the **intended** race, labelled at counter.c:7-11, 65, 82 |
| `variant`, `n` | read-only | written by main before `pthread_create`, which is a happens-before edge |
| `gate.{ready,open}` | workers + main | `gate.m`; waits in `while` loops (common.c:252, 260) |

**Invariant:** after every completed critical section, `counter` equals the number of completed increments (or the sum of merged `local` values).

- **mutex (counter.c:88-92):** every `counter++` (a load/add/store sequence) runs between `lock` and `unlock` of the same mutex, so no two RMWs overlap. Unlock happens-before the next successful lock, so each RMW reads the latest value. Every return value is checked. After the last `pthread_join` (counter.c:144-145), all workers' writes happen-before main's read (counter.c:151), so main reads exactly T·N. No interleaving can lose an update because there is no window in which two threads hold a stale copy.
- **local (counter.c:95-102):** `local` is an automatic variable of the worker and is never shared. The only shared access is one `+=` under `lock`, and the same argument as for mutex applies. There is no false sharing in the hot loop: no per-thread array, nothing shared is written. (Correctness holds; F1 is only about measurement.)
- **spin (counter.c:105-110, spinlock.c):** TTAS lock. `atomic_exchange(…, true, acquire)` is a single RMW. All RMWs on `locked` lie in one modification order, so between two release stores exactly one exchange can read `false`, which gives mutual exclusion. The release store in unlock is read by the next successful acquire exchange (directly, or through the RMW chain of failed exchanges: a failed exchange writes `true` over `true` but does not take the lock, and the successful one reads the value from the release store, or from the release sequence headed by it), so unlock synchronizes-with the next lock and the previous critical section's write of `counter` is visible. The inner relaxed load is only a hint; ordering comes from the next acquire exchange. `volatile` is not used. There is no mutex/cond/futex in spinlock.c, and `atomic_init` runs before `pthread_create`. `struct spinlock` is `_Alignas(64)` and lives inside `counter_state` on main's stack (gcc realigns the frame), so it has its own line. No ABA or wrap issue exists for a boolean flag. Fairness is not guaranteed (documented).
- **race (counter.c:81-85):** `volatile long` forces one load and one store per iteration (disassembly at 0x130-0x13c: `mov 0x40(%rbx),%rax; add $1; mov %rax,0x40(%rbx)`). That keeps lost updates visible and is labelled correctly: "volatile gives NO atomicity and NO ordering". Nothing relies on volatile for synchronization, because main reads `racy_counter` only after the joins (counter.c:150-151), so the final read is ordered by `pthread_join`. TSan reports `data race … worker src/counter.c:84`, which confirms the tool works. Exit 0 plus `ok` in the CSV is a documented deviation and is acceptable.
- **start gate (common.c:236-278):** a worker increments `ready` and signals `all_ready` under `m`, *then* waits on `opened` while `!open`. Main waits on `all_ready` while `ready < expected`, then sets `open = true` and broadcasts under `m`. Both predicates change only under `m` and are re-checked in `while` loops. Main's predicate cannot be "consumed" by a worker because there are two separate cond vars. The case where the signal comes before main waits is safe because main checks the predicate first under the lock. Destroy runs only after all joins, so nobody is waiting. Not busy waiting, not sleep-based.

**Timed region (counter.c:138-148):** creation comes before it (workers are parked at the gate, and main waits until all are parked). `w0/c0` are read right before `gate_open`, and `w1/c1` right after the last join. The region therefore contains the gate wake-up (serialized re-acquire of `gate.m` in `cond_wait`), the work and thread exit/join. That is acceptable and matches EXPERIMENTS §0.4. Verification and printing happen after the region (counter.c:151, 269-280). Each repetition re-initializes all state (`run_once`), and every mutex/cond is destroyed and `tids` freed. The CSV is `counter,<v>,<T>,<N>,-,-,<rep>,<wall>,<cpu>,<ok>` and matches PLAN §5 (rep starts at 0, documented).

**Sheet compliance:** grep for forbidden APIs: only comment hits (spinlock.c:3, spinlock.h:24). `stdatomic`/`atomic_` appear only in spinlock.{h,c} (counter.c includes spinlock.h as the A5-A driver, as PLAN §2 allows). The only busy waiting is spinlock.c:359-363 (A5). The only sleep is `simulate_work_ns`, which is unused in A1. Every `pthread_*` call in src/*.c is wrapped in `CHECK_PT`. `malloc` goes through `xmalloc`, and `clock_gettime`/`nanosleep` are checked. CLI per PLAN §4 is complete for `counter` (`--variant/--threads/--n/--reps/--csv/--help`; `--seed` is not applicable). Exit codes are 0/1/2.

### Tool results

| Command | Result |
|---------|--------|
| `make clean && make` | 3 objects + link, **0 warnings** (`-Werror`) |
| `make test` | **24 passed, 0 failed**. race INFO: lost = 956 648 (T=2), 2 845 549 (T=4), 6 289 492 (T=8) at N=1e6 |
| `make sanitize` | **15 passed, 0 failed** (TSan 6 configs × 3 runs + race detection; memcheck ×4; helgrind/drd mutex+local) |
| TSan `--variant {mutex,local,spin} --threads 32 --n 5000 --reps 2`, 3 runs each | rc=0, 0 warnings in all 9 runs |
| TSan `--variant spin --threads 8 --n 2000`, 50 runs | 0 failures |
| TSan `--variant race --threads 4 --n 10000` | `WARNING: ThreadSanitizer: data race` at `worker src/counter.c:84` (intended, confirms the tool works) |
| helgrind `--variant spin --threads 3 --n 200` | rc=9, "Possible data race" on a 1-byte read (`locked`) and the 8-byte `counter`. **False positive**: helgrind does not model the C11 acquire/release on `atomic_bool`, so it sees no happens-before. TSan (which models atomics) is clean. |
| drd `--check-stack-var=yes --variant spin` | rc=9, "Conflicting load … spinlock.c:25 / counter.c:108". The same **false positive** for the same reason. |
| drd default `--variant race --threads 4 --n 100000` | **0 errors**, so DRD is blind to the stack-resident state (F2) |
| drd `--check-stack-var=yes` race / mutex / local | race: Conflicting load/store size 8 (detected); mutex: 0 errors; local: 0 errors |
| memcheck `--leak-check=full --variant local --threads 4 --n 1000 --reps 3` | `in use at exit: 0 bytes`, 8 allocs / 8 frees, 0 errors |
| `objdump -d build/release/counter.o` (worker) | the local case is folded (F1), the race case has a per-iteration load/add/store, the mutex/spin cases call out of line each iteration |

### Tests run

| Test | Config | Iterations | Result |
|------|--------|-----------|--------|
| Functional suite | mutex/local/spin × T ∈ {1,2,8,32}, CLI errors, reps, text mode | 1 × 24 cases | 24/24 PASS |
| Stress (oversubscribed T=4P) | mutex, local, spin; T=32, N=2000, release | 200 each | 0 failures |
| Single CPU `taskset -c 0` | mutex, local; T=8, N=2000 | 200 each | 0 failures |
| Single CPU `taskset -c 0` | spin; T=8, N=500 (timeout 60 s) | 200 | 0 failures, no timeouts |
| Single CPU `taskset -c 0` | spin; T=32, N=20000 | 1 | OK, 0.04 s (holder preemption inside the 1-instruction CS is rare) |
| TSan | mutex/local/spin T=2, 8 (suite, 3×), T=32 (3×), spin T=8 (50×) | see above | clean |
| Timing sanity (release) | local T=8 N ∈ {1e3,1e6,1e9}; mutex T=8 N=1e6 | 3 / 2 reps | local ≈ 0.4 ms independent of N (F1); mutex 0.50–0.52 s wall, 2.07–2.10 s cpu |

**For os-coder (must fix for PASS):** F1. Recommended in the same round: F2 (one flag plus a negative control).

### Coder response

| ID | Status | What was done |
|----|--------|---------------|
| F1 | **fixed** | `src/counter.c` (V_LOCAL): the loop body is now `local++; __asm__ __volatile__("" : "+r"(local));`, commented as an optimisation barrier only (no instruction, no fence, no shared memory, no synchronization). `objdump` no longer shows the `cmovs` fold. Release timing at T=8: N=1e3 → 0.7 ms, 1e6 → 2.9 ms, 1e9 → 0.60 s (cpu 4.25 s), so the time scales with N. New test in `tests/run_tests.sh`: min wall of 3 reps at T=1, N=1e9 must be ≥ 10× N=1e6 (measured 0.41 s vs 0.48 ms). The PLAN "Deviations" bullet has been rewritten. |
| F2 | **fixed** | `tests/run_sanitizers.sh`: DRD now runs with `--check-stack-var=yes`. New negative control `valgrind_must_report`: helgrind and drd on `--variant race` must exit 9 and report "Possible data race" / "Conflicting load/store". `make sanitize`: 17/17 PASS (both tools detect the race, mutex/local stay clean). |
| F3 | not changed | The layout is correct. The two cache lines per contended critical section will be mentioned in the E1 explanation (report). Moving `counter` onto the mutex line would not help `spin`, which uses a different lock. |
| F4 | **fixed** | `parse_long` rejects input that contains `x`/`X` or starts with whitespace. Tests `counter hex rejected` and `counter leading space` (exit 2) were added. |
| F5 | **fixed** | `die_pt`/`die_errno` use `_exit(EXIT_CHECK_FAILED)` with a comment explaining why. stderr is unbuffered, so the message still appears. |
| F6 | **fixed** | The text-mode check now uses `out=$(... 2>&1) \|\| true`, so a crash reaches the summary line and the grep decides. |
| F7 | for os-experimenter | Not a code item. |
| F8 | n/a | The untracked duplicates (`blatt1/PLAN.md`, `blatt1/EXPERIMENTS.md`) were left out of the commit and not touched. |

Re-run (round 2): `make clean && make && make tsan && make test` → 27/27 PASS, 0 warnings; `make sanitize` → 17/17 PASS; TSan local T=32 N=5000 ×3 → 0 warnings.
