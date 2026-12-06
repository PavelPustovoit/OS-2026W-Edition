# Run log – experiments (M6)

| Item | Value |
|------|-------|
| Date | 2026-12-06, bench 13:45:01 – 14:05:50 (1249 s = 20.8 min wall for the whole run) |
| Git commit (code measured) | d2aaf0c (`A5: review round 1 – PASS`); `src/` unchanged since |
| Build | `make clean && make` (release, `-std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -pthread -D_POSIX_C_SOURCE=200809L`), binaries `build/release/*` only |
| Command | `nohup python3 scripts/bench.py --mode minimal --reps 10 > results/logs/bench.log 2>&1 &`, then `python3 scripts/analyze.py` |
| Mode / R | **minimal matrix, R = 10** (user's choice: minimal mode with the full-mode replication instead of R = 5) |
| Seed (order shuffle) | 20261206 (orders in `results/logs/E*_order_seed20261206.txt`) |
| Timeout per process | 60 s (deadlock demo script: 200 s) |
| Protocol | per config: 1 correctness gate run, 1 warm-up (both in `results/raw/E*_gate.csv`), 10 timed reps, each a separate process with `--csv --reps 1`; paired variants run as shuffled blocks |
| Machine | i7-1185G7, P = 8 logical, C = 4 cores (SMT on), 7.6 GiB, WSL2 (Hyper-V), Ubuntu 22.04.5, kernel 6.18.58.1-microsoft-standard-WSL2, gcc 11.4; details `results/env.txt` |
| Power | AC online, battery full; no CPU governor visible inside WSL2 |
| Load before | `13:45:01 load average: 0.16, 0.10, 0.54` (idle; `results/logs/uptime_before.txt`) |
| Load after | `14:06:03 load average: 5.33, 5.20, 3.71`, `14:06:50: 2.51, 4.46, 3.53` (decaying) |

**Load during the run** (`results/logs/load.csv`) rose to 3–9.6 (1-min). That is the benchmark itself: Linux
counts runnable threads of the measured processes (up to 16 busy spinning threads) in the load average. No other
job was started during the run (the agent only polled the log file). The load values are therefore not evidence
of foreign load, but they also cannot prove its absence.

## Failed / timed-out runs
None. All 60 gate runs passed (ok=1), all 520 timed rows have ok=1 (E1 80, E4a 120, E4b 100, E5a 60, E5b 240),
no TIMEOUT, no non-zero exit. Demos: E2 36/36 OK, E3a 10/10 OK, E3b 4/4 rc=0, deadlock demo script 3 PASS / 0 FAIL.
The absence of spin timeouts at T > P is a consequence of deviation 4 (iterations reduced), not evidence that
spin is robust when oversubscribed.

## Deviations from docs/EXPERIMENTS.md
1. **R = 10 instead of 5** in minimal mode (user decision; more statistical power, ~21 min).
2. **E1/E5a N per thread:** 1e6 as designed, except T = 1 for mutex/spin (N = 1e7) and every `local` run
   (N = 2e8). With N = 1e6 those regions last only 0.5–17 ms, and CLOCK_PROCESS_CPUTIME_ID under-reports short
   regions on this kernel (A1 review F7; HZ = 250, tick-based accounting). Responses are normalised (ns/op,
   throughput). `local` ns/op is a lower bound (one register add per increment), not "the same work without a lock".
   The design's optional N = 2e5 for spin at T > P was not needed (spin T = 16 takes 2.5 s at N = 1e6).
3. **E4a rounds** per (barrier, T) for ~0.1–1 s per run instead of a fixed 1e5: cond T=1 1e7, T=2 2e4,
   3 ≤ T ≤ P 4000, T > P 2000; spin T=1 1e7, 2 ≤ T ≤ P 1e6, T > P 100. With 1e5 rounds, cond would take
   20–43 s per run at T = 8/16 and spin ~14 min at T = 16. All results are normalised to ns per round.
   Gate runs use the verify mode with rounds capped at 1e5 for T ≥ 2 (the verify mode's test mutex made the spin
   gate at T = P with 1e6 rounds take 23 s in the smoke test).
4. **E5b iterations:** short phase (N = 128) uses 20 000 iters for T ≤ P (design 5 000) so that the fast spin runs
   last ≥ 100 ms (A1 F7); for T > P both barriers use 200 (short) and 50 (long, design 200) iters, because one
   spin crossing then costs ~8 ms and 5 000 iters would exceed the 60 s timeout. cond and spin always share the
   identical workload inside a pair; comparisons across T use µs per iteration.
5. **E4b:** iters exactly from the formula `round(4e8/(N−2)²)` (N=128 → 25 195; the table's "~24 400" is
   4e8/128²). No reduction. Grid timed runs keep the sequential reference check on (outside the timed region).
6. **E3d:** reported as hit rate and watchdog S = 5 s; time to deadlock is not measured (A3 review F5), only ≤ S.
7. Minimal-matrix levels as in the EXPERIMENTS table: E1 T ∈ {1,2,8,16}, E4a T_set = {1,2,4,8,9,16},
   E4b N ∈ {128,1024} × T ∈ {1,2,8,16}, E5a T ∈ {1,8,16}, E5b T ∈ {4,8,16}. In particular E5a has **no T = C = 4**
   level, so "spin wins at T ≤ C" is only tested at T = 1.

## Measurement notes
* CPU time comes from tick accounting (HZ = 250); regions below ~100 ms carry a few ticks of error. Shortest
  regions used: E1 local T=1 76 ms, E5a spin T=1 71 ms, E5b T=16 long cond 80 ms (wall clock is unaffected).
* E4b compute/sync split is an estimate (compute ≈ T_seq/iters/min(T,P)); at N=1024, T=1 it gives a slightly
  negative sync share (−30 µs/iter), i.e. the estimate is only accurate to a few %.
* WSL2: the cond barrier is slow here (25 µs at T=2, 413 µs at T=16 per crossing, E4a). This dominates E4b/E5b
  and is a property of this virtualised machine (futex wake-ups through the hypervisor), not necessarily of Linux
  on bare metal. Do not generalise the absolute numbers.

## Findings for the documenter

Notation: median [Q1–Q3] over n = 10 runs; MWU = exact two-sided Mann-Whitney U p value. Sources in
`results/summary/` (tables) and `results/plots/`.

**E1 (A1 mutex vs local)** – `summary/E1.md`, `plots/E1_throughput.png`, `plots/E1_ns_per_op.png`
* `local` scales: 0.380 [0.374–0.393] ns/op at T=1 → 0.193 [0.188–0.219] at T=2 → 0.0698 [0.0676–0.0778] at T=8
  (5.4× the T=1 throughput with 4 cores/8 SMT threads) → 0.0743 [0.0733–0.0756] at T=16 (flat beyond P).
  "≈ T× faster up to P" **confirmed up to T=2, sub-linear (5.4×) at T=8** (SMT), flat beyond P as expected.
* `mutex`: 18.2 [17.1–20.7] ns/op at T=1, 84.2 [79.1–90.1] at T=2, 64.8 [63.4–65.6] at T=8, 85.5 [84.3–85.9] at T=16.
  "Slower per op with T" **confirmed for the step 1→2 (4.6×)**; between T=2 and T=16 it stays at 65–86 ns/op
  (non-monotonic: T=8 is faster than T=2). The predicted "jump at T>P" is **small**: +32 % from T=8 to T=16.
  Mutex cpu/wall = 4.86 (T=8) and 7.49 (T=16): contended mutex threads burn CPU (futex syscalls + glibc lock path).
* mutex/local ns ratio: 47.8 (T=1), 436 (T=2), 928 (T=8), 1150 (T=16); MWU p = 1.1e-5 at every T.

**E4a (barrier crossing cost)** – `summary/E4a.md`, `plots/E4a_ns_per_barrier.png`
* cond: 19.8 ns (T=1), 24.9 µs [24.6–25.1] (T=2), 81.4 µs [80.7–82.5] (T=4), 191 µs [190–193] (T=8),
  221 µs [219–222] (T=9), 413 µs [411–417] (T=16); cpu/wall 0.8–1.46 (threads sleep).
* spin: 19.6 ns (T=1), 112 ns [95–116] (T=2), 206 ns [195–213] (T=4), 430 ns [361–483] (T=8);
  oversubscribed 4.20 ms [4.10–4.27] (T=9) and 8.30 ms [7.61–8.54] (T=16); cpu/wall ≈ 7.8–8 = P.
  spin/cond = 0.0045 (T=2) … 0.0023 (T=8), but 19.0 (T=9) and 20.1 (T=16). MWU p = 1.1e-5 for T ≥ 2
  (T=1: p = 0.44, no difference).

**E4b (grid speed-up, cond barrier)** – `summary/E4b.md`, `plots/E4b_speedup.png`, `plots/E4b_time_per_iter.png`
* "S grows with N" **confirmed**: N=128: S = 0.213 [0.212–0.214] (T=2), 0.0310 [0.0309–0.0312] (T=8),
  0.0145 [0.0144–0.0145] (T=16). N=1024: 1.20 [1.12–1.31] (T=2), 1.12 [1.10–1.19] (T=8), 0.899 [0.868–0.927] (T=16).
* "For small N S saturates or drops below 1" **confirmed, much more strongly than expected**: at N=128 the
  parallel run is up to 69× slower; sync ≈ 393 µs/iter vs ≈ 1.5 µs compute at T=8. Even N=1024 barely gains
  (best S = 1.20 at T=2, efficiency 0.60) because the WSL2 cond crossings (2 per iteration) cost about as much
  as the compute (sync est. 1155 µs vs compute 189 µs per iteration at T=8).
* Oversubscription hurts: T=16 < T=8 for both N (**confirmed**). Memory-bandwidth limit: **inconclusive**
  (not isolated; the barrier cost dominates).
* T=1 cond vs none: 0.963 [0.91–1.03] (N=128), 1.02 [1.00–1.05] (N=1024): no measurable single-thread overhead.

**E5a (spinlock vs mutex)** – `summary/E5a.md`, `plots/E5a_ns_per_op.png`, `plots/E5a_cpu_per_wall.png`
* T=1: spin 7.15 [6.94–7.60] vs mutex 18.7 [17.8–19.5] ns/op (ratio 0.382, p = 1.1e-5): spin faster uncontended.
* T=8 (=P): spin 72.4 [68.2–75.4] vs mutex 66.1 [64.0–67.6] ns/op: **spin 1.10× slower** (IQRs disjoint, p = 0.0021),
  at 1.67× the CPU per op (cpu/wall 7.47 vs 4.90).
* T=16 (2P): spin 155 [149–156] vs mutex 86.0 [85.5–86.7] ns/op: **spin 1.80× slower** (p = 1.1e-5), cpu/wall 7.76.
* Hypothesis "spin wins at T ≤ C": **inconclusive** (only T=1 tested in minimal mode; it wins there; at T=P it
  already loses slightly). "Spin collapses for T > P, cpu/wall ≈ T": **partially confirmed**: 1.8× slower, not a
  collapse at this short critical section; cpu/wall saturates at ≈ P = 8 (it cannot exceed the CPU count).

**E5b (spin vs cond barrier, grid)** – `summary/E5b.md`, `plots/E5b_bars.png`, `plots/E5b_ratio_heatmap.png`
* **H1** (short + balanced + T ≤ P: spin faster, at higher CPU cost): speed **confirmed**: spin/cond wall
  0.0379 (T=4: 0.126 [0.115–0.138] s vs 3.33 [3.33–3.34] s) and 0.0226 (T=8: 0.178 [0.098–0.186] s vs
  7.89 [7.73–7.98] s), p = 1.1e-5. CPU cost: higher **utilisation** (cpu/wall 3.93 vs 1.28 at T=4, 7.37 vs 1.40
  at T=8) but **lower total CPU** (spin/cond cpu 0.116 and 0.118), because the cond run lasts 26–44× longer.
  "Higher CPU cost" is therefore refuted in CPU seconds and only true per unit of wall time.
  Note the wide spin IQR at T=8 (Q1 0.098 vs median 0.178 s).
* **H2** (long phases: wall nearly equal, spin burns CPU): **refuted for wall time**: spin is still faster,
  wall ratio 0.653 (T=4, balanced; p = 0.0021) and 0.625 (T=8; p = 2.2e-5), because a WSL2 cond crossing
  (~0.2–0.4 ms) is not small against ~1.4 ms compute per iteration. CPU: ratio 0.947 (T=4) and 1.15 (T=8);
  spin cpu/wall 3.94/7.69 vs cond 2.72/4.17, i.e. the CPU burning is **confirmed** as utilisation.
* **H3** (unbalanced: spin wastes CPU with cpu/wall ≈ T, cond sleeps): **confirmed**: imb=4, spin cpu/wall 3.97 (T=4)
  and 7.72–7.82 (T=8) ≈ T; cond 1.32/1.42 (short) and 2.03/3.59 (long). Spin/cond CPU ratio rises with imbalance
  in the long phase (T=4: 0.947 → 1.03; T=8: 1.15 → 1.22). Wall: imbalance doubles cond long T=4
  (0.253 → 0.511 s). At T=8 long imb=4 the wall difference is **not significant** (0.207 [0.181–0.377] vs
  0.369 [0.324–0.411] s, ratio 0.56, IQRs overlap, p = 0.11).
* **H4** (T > P: spin collapses, cond robust): **confirmed**: T=16 spin/cond wall 15.7 / 16.7 (short, imb 1/4) and
  10.7 / 10.5 (long); spin 13.0–17.2 ms per iteration vs cond 0.83–1.64 ms; spin/cond CPU 22.6–88.5; spin cpu/wall
  ≈ 7.9. No timeouts only because iters were reduced to 200/50 (deviation 4). E4a: 4.2 ms (T=9), 8.3 ms (T=16)
  per spin crossing ≈ a scheduler time slice.
* **H5** (coherence: spin ns/round grows with T): **consistent / confirmed qualitatively**: 112 → 206 → 430 ns per
  round for T = 2 → 4 → 8 (E4a), roughly linear in T. No hardware counters were used, so attributing the growth
  to cache-line misses is an interpretation, not a measurement.

**Demonstrations** – `summary/demos.md`, `logs/`
* E1-race: lost updates in 20/20 runs; T=2 lost median 949 850 of 2e6 (47.5 %, range 835 908–991 398);
  T=8 median 6 044 050 of 8e6 (75.6 %, range 5 487 051–6 527 765); correct by chance 0/20.
* E2: 36/36 functional configurations OK (exactly once, FIFO per producer, put after close → BB_CLOSED).
* E3a: 10/10 OK at T=8 (sum preserved, no negative balance, ok+rejected = 800 000); with identical proposals the
  ok count varied: 635 538 / 637 050 / 637 601 (min/median/max), 10 distinct values in 10 runs.
* E3b: same seed → identical proposal list (sha256 equal, also T=2 vs T=8); seed 2 differs.
* E3d/E3e: naive deadlock hit rate 10/10 with watchdog S = 5 s (time to deadlock not measured, ≤ S); ordered
  control 10/10 complete; gdb backtrace shows both workers in `bank_transfer` (0→1 and 1→0) blocked in
  `__lll_lock_wait` (`logs/E3d_deadlock_bt.txt`).
