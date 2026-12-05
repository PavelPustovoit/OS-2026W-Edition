# Design of experiments (DoE) – OS Übungsblatt 1

Owner: `os-experimenter`. Input: release binaries (`make`) that passed `os-checker`.
Output: `results/raw/E*.csv`, `results/summary/E*.csv|md`, `results/plots/E*.png`, `results/env.txt`,
`results/RUNLOG.md`.

Notation: **P** = logical processors (`nproc`), **C** = physical cores (`lscpu`: cores/socket × sockets).
Thread levels are computed at run time from P, so the design works on any machine.
`T_set = {1, 2, P/2, P, P+1, 2P}`, deduplicated, all ≥ 1 (add `4P` where marked).

---

## 0. Measurement protocol (applies to every experiment)

1. **Environment record** (`scripts/env_info.sh` → `results/env.txt`): CPU model, P, C, SMT on/off, caches,
   RAM, OS + kernel, `gcc --version`, exact CFLAGS, CPU governor (if readable), virtualization (WSL/VM),
   `uptime` load before and after, date.
2. **Builds**: timing only with the release build (`-O2`, no `-march=native` unless documented).
   Never time TSan, debug or valgrind builds.
3. **Correctness gate**: each experiment first runs every configuration once with verification on.
   Any `ok=0` stops the experiment and is reported. During timed runs verification stays on but happens
   *outside* the timed region (`ok` column).
4. **Timed region**: only the parallel phase (after all threads exist; start released by a start barrier or
   start flag; end = the last join / the final barrier). Wall = `CLOCK_MONOTONIC`, CPU =
   `CLOCK_PROCESS_CPUTIME_ID` delta over the same region. No console output inside the region.
5. **Replication**: 1 warm-up run (discarded) + **R = 10** timed repetitions per configuration
   (minimal mode: R = 5). Separate process per repetition (cold-start effects then count as noise, not bias).
6. **Randomization**: the order of (configuration, repetition) pairs is shuffled with a fixed seed (logged),
   so slow drift (thermal throttling, background load) does not bias one variant. Paired variants
   (cond vs spin, mutex vs local) are interleaved.
7. **Timeouts**: every run has a timeout (default 60 s, `--timeout` in `bench.py`). A timeout is recorded
   as `wall_s = NaN, ok = TIMEOUT` and is reported as a finding (it is expected for spin + oversubscription).
8. **Statistics**: per configuration report **median**, **IQR (Q1–Q3)**, min, max, n. Derived:
   throughput, speed-up `S = median(T_seq) / median(T_par)`, efficiency `S/T`,
   CPU utilization `cpu_s / wall_s` (≈ number of busy cores). Rough significance criterion:
   non-overlapping IQRs (optionally a Mann-Whitney U test in `analyze.py`).
9. **Hygiene**: AC power, close other apps, no other heavy jobs, no pinning by default (the OS scheduler is
   part of what A5 studies). Optional extra: pinned runs via `taskset` as a sensitivity check.

---

## E1 – A1: mutex vs local counter (correct variants only)

| Item | Value |
|------|-------|
| Question | How does the per-increment lock cost scale with contention, compared with local counting? |
| Factors | variant ∈ {mutex, local}; T ∈ T_set ∪ {4P} |
| Fixed | N = 1 000 000 increments per thread (weak scaling, "jeweils N-mal") |
| Responses | wall_s, cpu_s, throughput = T·N / wall_s, ns per increment |
| Hypothesis | `local` is ≈ T× faster than one thread and almost independent of contention; `mutex` gets *slower* per op as T grows (cache-line ping-pong, futex syscalls when contended), with a jump at T > P |
| Plot | throughput vs T (log y), one line per variant, IQR whiskers, vertical lines at C and P |

**E1-race (demonstration, not timing):** variant=race, T ∈ {2, 4, 8}, N = 1e6, 20 runs each. Record
`expected`, `actual`, `lost = expected − actual`. Report min/median/max of lost updates and how often the
result was "correct by chance". **No timing comparison with this variant.**

## E2 – A2: bounded buffer (functional matrix, small optional throughput study)

Functional (os-checker runs it as well; the experimenter logs the outcomes for the report table):
C ∈ {1, 2, 16}, (P,K) ∈ {(1,1), (1,4), (4,1), (4,4), (8,2), (2,8)}, M = 10 000 items/producer,
jitter ∈ {0, 50 µs}. Response: pass/fail of exactly-once + count + termination; post-close put rejected.

Optional throughput (only if time permits): C ∈ {1, 16, 256} × (P,K) ∈ {(1,1), (4,4)}, jitter 0 →
items/s. Hypothesis: C=1 forces strict alternation (≈ 2 context switches per item), so throughput is lowest.

## E3 – A3: bank

| Run | Config | Response |
|-----|--------|----------|
| E3a invariants | A=16, B=1000, T ∈ {2, 8, 2P}, X=100 000, M=500, ordered; 10 runs each, seeds fixed | sum preserved, min balance ≥ 0, ok+rejected = T·X, distribution of ok-count across runs (shows nondeterministic order with identical proposals) |
| E3b reproducibility | same seed twice, `--dump-proposals` for thread 0 | identical proposal lists (diff = empty) |
| E3c audit | E3a + `--audit` | number of snapshots, all equal to A·B |
| E3d deadlock demo | A=2, T=2, X=1 000 000, naive, watchdog 5 s; 10 runs | deadlock hit rate (k/10), time to deadlock; one gdb backtrace excerpt in `results/logs/` |
| E3e control | same as E3d with ordered | 10/10 complete |

## E4 – A4: barrier cost and grid speed-up

**E4a barrier micro-benchmark** (`barrier_test --rounds 100000`, no work):
factors barrier ∈ {cond, spin}, T ∈ T_set; response = ns per barrier round (wall/rounds) and CPU/wall.
(Spin is shown here as well because E5 reuses the same data.)

**E4b speed-up** (`grid --barrier cond`):

| Factor | Levels |
|--------|--------|
| size N | 128, 512, 1024, 2048 (optional 4096) |
| T | T_set (sequential baseline = `--barrier none`) |
| iters | constant total work: `iters = round(4e8 / (N−2)²)`, at least 20 (128→~24 400, 512→~1 540, 1024→~384, 2048→~96) |

Response: wall_s, speed-up S(N,T), efficiency.
Hypothesis: S grows with N. For small N, per-iteration compute (≈ µs) is in the same order as 2 barrier
crossings (several µs with cond/futex), so S saturates or drops below 1. Beyond P, oversubscription adds
context switches. Memory bandwidth limits S for large N.
Plots: S vs T per N (with ideal line), and "time per iteration" split into compute (≈ T_seq/iters/T) and
synchronization overhead (measured − compute).

## E5 – A5-C: busy waiting vs blocking

**E5a lock**: `counter --variant {mutex, spin}`, T ∈ T_set ∪ {4P}, N = 1e6 (for T > P with spin, use
N = 2e5 if needed and normalise to ns/op; document this). Responses: wall, cpu, ns/op, cpu/wall.
Hypothesis: spin wins at low T ≤ C (short critical section, no syscalls); for T > P the lock holder can
be preempted while others spin for a whole time slice, so spin collapses and cpu/wall ≈ T.

**E5b barrier, full factorial** (`grid --barrier {cond, spin}`):

| Factor | Levels | How |
|--------|--------|-----|
| barrier | cond, spin | `--barrier` |
| work distribution | balanced, unbalanced | `--imbalance 1` vs `--imbalance 4` (thread 0 does 4× its block) |
| phase length | short, long | short: N=128, iters=5 000; long: N=1024, iters=200 (and/or `--work`) |
| threads | P/2, P, 2P (+ optional P+1, 4P) | `--threads` |

2 × 2 × 2 × 3 = **24 configurations × R = 10** (+ optional levels). Identical workload per pair
(cond/spin differ only in the barrier). Responses: wall_s, cpu_s, cpu/wall, wall ratio
`spin/cond`, CPU ratio `spin/cond`.

Hypotheses to confirm or refute (a slower spin variant is a valid result if it is explained):
* H1: short + balanced + T ≤ P: spin is faster (wake-up latency of futex/cond avoided), at a higher CPU cost.
* H2: long phases: wall nearly equal (sync is a small share); spin burns CPU ≈ (T−1)·wait time.
* H3: unbalanced: waiting time grows for everyone. Spin turns it into wasted CPU (cpu/wall ≈ T), cond
  sleeps (cpu/wall ≈ 1 + work share).
* H4: T > P: spinning threads occupy CPUs that the last (descheduled) participant needs, so each barrier
  may cost up to a scheduler time slice (ms). Expect a large slowdown or a timeout for spin; cond stays robust.
* H5: coherence traffic: all spinners read `generation`. With the TTAS/read-only spin the line stays Shared
  until the release write invalidates it once: O(T) misses per round, visible in E4a as ns/round growing
  with T.

Plots: grouped bars (wall and cpu) per configuration, cond vs spin side by side, log y; a heat map of
`spin/cond` wall ratio over (phase × balance) per T.

## Minimal vs full matrix

| Exp | Minimal (≈ 30–45 min unattended, R = 5) | Full (≈ 2–3 h, R = 10) |
|-----|-----------------------------------------|------------------------|
| E1 | T ∈ {1, 2, P, 2P} | T_set ∪ {4P} |
| E1-race | T ∈ {2, 8}, 10 runs | as specified |
| E2 | functional matrix only | + throughput |
| E3 | E3a (T=8), E3b, E3d, E3e | all |
| E4 | N ∈ {128, 1024}, T ∈ {1, 2, P, 2P}; E4a | all |
| E5 | E5a T ∈ {1, P, 2P}; E5b 24 configs | + P+1, 4P levels |

`scripts/bench.py --mode minimal|full --only E1,E5 --reps R --timeout 60` implements this table.
