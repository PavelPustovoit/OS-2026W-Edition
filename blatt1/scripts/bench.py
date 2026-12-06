#!/usr/bin/env python3
"""Benchmark driver for docs/EXPERIMENTS.md (Python 3 stdlib only).

    python3 scripts/bench.py --dry-run --mode minimal          # plan + estimated duration
    python3 scripts/bench.py --mode minimal                    # run everything (resumable)
    python3 scripts/bench.py --mode full --only E4b,E5b --reps 10 --timeout 60 --seed 20261206

Timing experiments (E1, E4a, E4b, E5a, E5b):
  per configuration: 1 correctness gate run -> 1 warm-up run (discarded) -> R timed repetitions.
  Every run is its own process (`subprocess.run(..., timeout=...)`) with `--csv --reps 1`.
  The (configuration, repetition) order is shuffled with a logged seed; paired variants (mutex/local,
  mutex/spin, cond/spin) are run back to back as a block, in random order inside the block.
  Timed rows -> results/raw/<EXP>.csv, gate + warm-up rows -> results/raw/<EXP>_gate.csv.
  Resumable: (config_id, bench_rep) pairs already in the raw CSV are skipped.
Demonstrations (E1race, E2, E3): run once per listed run in text mode, full output to results/logs/,
  parsed key=value fields to results/raw/<EXP>.csv (also resumable).

Progress goes to stderr only. Nothing is printed by this script while a measured process runs
(the measured process itself prints its CSV line after its timed region).
Deviations from EXPERIMENTS.md (sizes chosen for this WSL2 machine) are listed in DEVIATIONS below and
printed by --dry-run; os-experimenter copies them into results/RUNLOG.md.
"""
import argparse
import csv
import datetime as dt
import hashlib
import math
import os
import random
import re
import shlex
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, "build", "release")
RAW = os.path.join(ROOT, "results", "raw")
LOGS = os.path.join(ROOT, "results", "logs")

CSV_COLS = ["prog", "variant", "threads", "param1", "param2", "param3", "rep", "wall_s", "cpu_s", "ok"]
EXTRA_COLS = ["exp_id", "config_id", "pair_id", "bench_rep", "role", "timestamp", "cmd"]
HEADER = CSV_COLS + EXTRA_COLS

TIMING_EXPS = ["E1", "E4a", "E4b", "E5a", "E5b"]
DEMO_EXPS = ["E1race", "E2", "E3"]
ALL_EXPS = ["E1", "E1race", "E2", "E3", "E4a", "E4b", "E5a", "E5b"]
ALIASES = {"E4": ["E4a", "E4b"], "E5": ["E5a", "E5b"], "DEMOS": DEMO_EXPS, "TIMING": TIMING_EXPS}

DEVIATIONS = [
    "E1/E5a: N per thread is 1e6 as designed, except T=1 for mutex/spin (N=1e7) and every `local` run "
    "(N=2e8): with N=1e6 these regions last 0.5-17 ms, and CLOCK_PROCESS_CPUTIME_ID under-reports short "
    "regions on this WSL2 kernel (A1 review F7, HZ=250 tick accounting). Responses are normalised (ns/op, "
    "throughput), so N does not enter the comparison. `local` ns/op is a lower bound (one register add).",
    "E4a: rounds per (barrier, T) chosen for ~0.2-1 s per run instead of a fixed 1e5: cond T=1 1e7, T=2 2e4, "
    "3<=T<=P 4000, T>P 2000; spin T=1 1e7, 2<=T<=P 1e6, T>P 100 (a spin crossing costs a scheduler time "
    "slice, ~4-8 ms, when oversubscribed). The response is normalised to ns per round.",
    "E4a gate: barrier_test with verification (2 barriers + checks per round), rounds capped at 1e5 for T>=2 "
    "(the verify mode's test mutex made the spin gate take 23 s at T=P with 1e6 rounds); timed runs use "
    "--no-verify (one barrier per round), as EXPERIMENTS.md asks.",
    "E4b: iters = round(4e8/(N-2)^2) exactly as the formula (N=128 -> 25195, N=1024 -> 383); no reduction.",
    "E5b: phase length 'short' = N=128 with iters=20000 for T<=P (design: 5000) so that the spin runs last "
    ">=100 ms (A1 F7); for T>P iters=200 (short) and 50 (long, design: 200) for BOTH barriers, because a "
    "spin crossing then costs ~8 ms (5000 iters would take ~80 s > timeout). cond/spin pairs always share "
    "the same workload, so the spin/cond ratios stay paired; cross-T comparisons use per-iteration time.",
    "Grid timed runs keep the sequential reference check on (outside the timed region), as protocol §0.3 says.",
]


# ----------------------------------------------------------------------------------------------------
# machine parameters
# ----------------------------------------------------------------------------------------------------
def machine_params():
    p = os.cpu_count() or 1
    c = None
    env = os.path.join(ROOT, "results", "env.txt")
    note = ""
    if os.path.exists(env):
        txt = open(env, encoding="utf-8").read()
        m = re.search(r"^P \(logical CPUs, nproc\): (\d+)", txt, re.M)
        if m and int(m.group(1)) != p:
            note = f"WARNING: os.cpu_count()={p} but env.txt says P={m.group(1)}"
        m = re.search(r"^C \(physical cores\): (\d+)", txt, re.M)
        if m:
            c = int(m.group(1))
    if c is None:
        c = max(1, p // 2)
        note += " (C unknown, assumed P/2; run scripts/env_info.sh)"
    return p, c, note.strip()


def tset(p, extra4p=False):
    s = [1, 2, max(1, p // 2), p, p + 1, 2 * p] + ([4 * p] if extra4p else [])
    return sorted(set(x for x in s if x >= 1))


# ----------------------------------------------------------------------------------------------------
# cost model for --dry-run (calibrated on the WSL2 i7-1185G7, P=8, 2026-12-06; seconds)
# ----------------------------------------------------------------------------------------------------
PROC_OVERHEAD = 0.01


def cond_cross_us(t):
    return 0.025 if t == 1 else max(25.0, 24.0 * t)


def spin_cross_us(t, p):
    if t == 1:
        return 0.025
    if t <= p:
        return 0.3
    return 8000.0 * t / 16.0


def counter_est(variant, t, n, p):
    if variant == "local":
        return n * math.ceil(t / p) * 0.5e-9
    if variant == "mutex":
        c = 17e-9 if t == 1 else 85e-9
        return n * t * c
    if variant == "spin":
        c = {1: 7e-9, 2: 18e-9}.get(t, 80e-9 if t <= p else 160e-9 * t / 16)
        return n * t * c
    if variant == "race":
        return n * t * 1e-9
    return 1.0


def grid_seq_s(n, k):
    rate = 1.4e9 if n <= 256 else 0.75e9
    return (n - 2) ** 2 * k / rate


def grid_est(barrier, t, n, k, imb, p, verify=True):
    seq = grid_seq_s(n, k)
    ref = seq + 0.05 if verify else 0.05
    if barrier == "none":
        return seq + ref
    comp = seq / min(t, p) * (imb if t > 1 else imb)
    if t > p:
        comp = seq / p * max(1.0, imb * p / t)
    cross = cond_cross_us(t) if barrier == "cond" else spin_cross_us(t, p)
    return comp + 2 * k * cross * 1e-6 + ref


# ----------------------------------------------------------------------------------------------------
# configurations
# ----------------------------------------------------------------------------------------------------
class Cfg:
    def __init__(self, exp, cid, pair, argv, est, gate_argv=None, gate_est=None):
        self.exp, self.cid, self.pair, self.argv, self.est = exp, cid, pair, argv, est
        self.gate_argv = gate_argv or argv
        self.gate_est = gate_est if gate_est is not None else est


def b(prog):
    return os.path.join(BIN, prog)


def counter_n(variant, t):
    if variant == "local":
        return 200_000_000
    if t == 1:
        return 10_000_000
    return 1_000_000


def exp_e1(mode, p, c):
    ts = [1, 2, p, 2 * p] if mode == "minimal" else tset(p, extra4p=True)
    out = []
    for t in sorted(set(ts)):
        for v in ("mutex", "local"):
            n = counter_n(v, t)
            argv = [b("counter"), "--csv", "--reps", "1", "--variant", v, "--threads", str(t), "--n", str(n)]
            out.append(Cfg("E1", f"counter|{v}|T={t}|N={n}", f"T={t}", argv,
                           counter_est(v, t, n, p) + PROC_OVERHEAD))
    return out


def exp_e5a(mode, p, c):
    ts = [1, p, 2 * p] if mode == "minimal" else tset(p, extra4p=True)
    out = []
    for t in sorted(set(ts)):
        n = counter_n("mutex", t)
        for v in ("mutex", "spin"):
            argv = [b("counter"), "--csv", "--reps", "1", "--variant", v, "--threads", str(t), "--n", str(n)]
            out.append(Cfg("E5a", f"counter|{v}|T={t}|N={n}", f"T={t}|N={n}", argv,
                           counter_est(v, t, n, p) + PROC_OVERHEAD))
    return out


def e4a_rounds(barrier, t, p):
    if t == 1:
        return 10_000_000
    if barrier == "cond":
        return 20_000 if t == 2 else (4000 if t <= p else 2000)
    return 1_000_000 if t <= p else 100


def exp_e4a(mode, p, c):
    out = []
    for t in tset(p):
        for bar in ("cond", "spin"):
            r = e4a_rounds(bar, t, p)
            base = [b("barrier_test"), "--csv", "--reps", "1", "--barrier", bar, "--threads", str(t)]
            cross = cond_cross_us(t) if bar == "cond" else spin_cross_us(t, p)
            est = r * cross * 1e-6 + PROC_OVERHEAD
            # gate: verify mode (2 barriers + a test-mutex increment per round); the test mutex makes it much
            # slower than the barrier alone for spin (smoke test: 23 s at T=P with 1e6 rounds) -> cap at 1e5
            gr = r if t == 1 else min(r, 100_000)
            gate_est = gr * (2 * cross * 1e-6 + (0 if t == 1 else 2.5e-6 * t)) + PROC_OVERHEAD
            out.append(Cfg("E4a", f"barrier_test|{bar}|T={t}|R={r}", f"T={t}",
                           base + ["--rounds", str(r), "--no-verify"], est,
                           gate_argv=base + ["--rounds", str(gr)], gate_est=gate_est))
    return out


def e4b_iters(n):
    return max(20, round(4e8 / (n - 2) ** 2))


def exp_e4b(mode, p, c):
    ns = [128, 1024] if mode == "minimal" else [128, 512, 1024, 2048]
    ts = [1, 2, p, 2 * p] if mode == "minimal" else tset(p)
    out = []
    for n in ns:
        k = e4b_iters(n)
        argv = [b("grid"), "--csv", "--reps", "1", "--barrier", "none", "--size", str(n), "--iters", str(k)]
        out.append(Cfg("E4b", f"grid|none|T=1|N={n}|K={k}", f"N={n}|base", argv,
                       grid_est("none", 1, n, k, 1, p) + PROC_OVERHEAD))
        for t in ts:
            argv = [b("grid"), "--csv", "--reps", "1", "--barrier", "cond", "--threads", str(t),
                    "--size", str(n), "--iters", str(k)]
            out.append(Cfg("E4b", f"grid|cond|T={t}|N={n}|K={k}", f"N={n}|T={t}", argv,
                           grid_est("cond", t, n, k, 1, p) + PROC_OVERHEAD))
    return out


def e5b_iters(phase, t, p):
    if phase == "short":
        return 20000 if t <= p else 200
    return 200 if t <= p else 50


def exp_e5b(mode, p, c):
    ts = [max(1, p // 2), p, 2 * p] if mode == "minimal" else sorted(set([max(1, p // 2), p, p + 1, 2 * p, 4 * p]))
    out = []
    for t in sorted(set(ts)):
        for phase, n in (("short", 128), ("long", 1024)):
            k = e5b_iters(phase, t, p)
            for imb in (1, 4):
                for bar in ("cond", "spin"):
                    argv = [b("grid"), "--csv", "--reps", "1", "--barrier", bar, "--threads", str(t),
                            "--size", str(n), "--iters", str(k), "--imbalance", str(imb)]
                    out.append(Cfg("E5b", f"grid|{bar}|T={t}|N={n}|K={k}|imb={imb}|{phase}",
                                   f"T={t}|{phase}|imb={imb}", argv,
                                   grid_est(bar, t, n, k, imb, p) + PROC_OVERHEAD))
    return out


TIMING_BUILDERS = {"E1": exp_e1, "E4a": exp_e4a, "E4b": exp_e4b, "E5a": exp_e5a, "E5b": exp_e5b}


# ----------------------------------------------------------------------------------------------------
# demonstrations
# ----------------------------------------------------------------------------------------------------
class Demo:
    def __init__(self, exp, rid, argv, est, keys, env=None, kind="kv"):
        self.exp, self.rid, self.argv, self.est, self.keys, self.env, self.kind = exp, rid, argv, est, keys, env, kind


RACE_KEYS = ["threads", "n", "expected", "actual", "lost"]
BUF_KEYS = ["C", "P", "K", "M", "jitter", "expected", "consumed", "missing", "duplicates", "out_of_range",
            "fifo_violations", "early_ends", "rejected_puts", "put_after_close", "get_after_close", "not_full",
            "not_empty", "wall", "verdict"]
BANK_KEYS = ["order", "A", "B", "T", "X", "M", "audit", "sum", "expected", "min_balance", "lowest_ever", "ok",
             "rejected", "proposals", "expected_proposals", "snapshots", "bad_snapshots", "wall", "verdict"]


def exp_e1race(mode, p, c):
    ts = [2, 8] if mode == "minimal" else [2, 4, 8]
    runs = 10 if mode == "minimal" else 20
    out = []
    for t in ts:
        for i in range(runs):
            argv = [b("counter"), "--variant", "race", "--threads", str(t), "--n", "1000000"]
            out.append(Demo("E1race", f"race|T={t}|run={i}", argv, 0.05, RACE_KEYS))
    return out


def exp_e2(mode, p, c):
    out = []
    for cap in (1, 2, 16):
        for (pp, kk) in ((1, 1), (1, 4), (4, 1), (4, 4), (8, 2), (2, 8)):
            for j in (0, 50):
                argv = [b("buffer"), "--capacity", str(cap), "--producers", str(pp), "--consumers", str(kk),
                        "--items", "10000", "--jitter-us", str(j), "--seed", "1"]
                items = pp * 10000
                # calibrated on the smoke run 2026-12-06 (E2 took 65 s in total)
                est = (120e-6 * max(items / kk, 10000) if j else items * {1: 50e-6, 2: 25e-6}.get(cap, 6e-6)) + 0.02
                out.append(Demo("E2", f"buffer|C={cap}|p={pp}|k={kk}|j={j}", argv, est, BUF_KEYS))
    if mode == "full":
        for cap in (1, 16, 256):
            for (pp, kk) in ((1, 1), (4, 4)):
                for i in range(5):
                    argv = [b("buffer"), "--capacity", str(cap), "--producers", str(pp), "--consumers", str(kk),
                            "--items", "100000", "--jitter-us", "0", "--seed", "1"]
                    out.append(Demo("E2", f"buffer-tp|C={cap}|p={pp}|k={kk}|run={i}", argv, 1.0, BUF_KEYS))
    return out


def exp_e3(mode, p, c):
    out = []
    ts = [8] if mode == "minimal" else [2, 8, 2 * p]
    for t in ts:
        for i in range(10):
            argv = [b("bank"), "--accounts", "16", "--initial", "1000", "--threads", str(t), "--transfers", "100000",
                    "--max-amount", "500", "--lock-order", "ordered", "--seed", "1"]
            out.append(Demo("E3", f"E3a|T={t}|run={i}", argv, 0.25, BANK_KEYS))
            if mode == "full":
                out.append(Demo("E3", f"E3c|T={t}|run={i}", argv + ["--audit"], 0.4, BANK_KEYS))
    # E3b: same seed twice (+ different T, + different seed as a contrast), thread 0's proposals
    dump = [b("bank"), "--accounts", "16", "--initial", "1000", "--transfers", "100000", "--max-amount", "500",
            "--dump-proposals", "0"]
    for tag, extra in (("seed1-T8-a", ["--threads", "8", "--seed", "1"]),
                       ("seed1-T8-b", ["--threads", "8", "--seed", "1"]),
                       ("seed1-T2", ["--threads", "2", "--seed", "1"]),
                       ("seed2-T8", ["--threads", "8", "--seed", "2"])):
        out.append(Demo("E3", f"E3b|{tag}", dump + extra, 0.5, BANK_KEYS, kind="dump"))
    # E3d/E3e: tests/deadlock_demo.sh (10 naive runs with 5 s watchdog + 10 ordered + gdb backtrace)
    env = {"RUNS": "10", "TIMEOUT_S": "5", "BT_LOG": os.path.join(LOGS, "E3d_deadlock_bt.txt")}  # LOGS set in main
    out.append(Demo("E3", "E3d|deadlock_demo", ["bash", os.path.join(ROOT, "tests", "deadlock_demo.sh")], 80.0,
                    [], env=env, kind="script"))
    return out


DEMO_BUILDERS = {"E1race": exp_e1race, "E2": exp_e2, "E3": exp_e3}


# ----------------------------------------------------------------------------------------------------
# helpers
# ----------------------------------------------------------------------------------------------------
def now():
    return dt.datetime.now().isoformat(timespec="seconds")


def log(msg):
    print(f"[{dt.datetime.now().strftime('%H:%M:%S')}] {msg}", file=sys.stderr, flush=True)


def cmd_str(argv):
    return " ".join(shlex.quote(os.path.relpath(a, ROOT) if a.startswith(ROOT) else a) for a in argv)


def safe(s):
    return re.sub(r"[^A-Za-z0-9=._-]+", "_", s)


def read_done(path):
    done = set()
    if os.path.exists(path):
        with open(path, newline="") as f:
            for row in csv.DictReader(f):
                done.add((row.get("config_id"), row.get("bench_rep")))
    return done


def append_row(path, row, header):
    new = not os.path.exists(path) or os.path.getsize(path) == 0
    with open(path, "a", newline="") as f:
        w = csv.DictWriter(f, fieldnames=header, extrasaction="ignore")
        if new:
            w.writeheader()
        w.writerow(row)


def load_line(tag):
    l1, l5, l15 = os.getloadavg()
    path = os.path.join(LOGS, "load.csv")
    append_row(path, {"timestamp": now(), "tag": tag, "load1": f"{l1:.2f}", "load5": f"{l5:.2f}",
                      "load15": f"{l15:.2f}"}, ["timestamp", "tag", "load1", "load5", "load15"])
    return l1


def meta_from_argv(cfg):
    """CSV identity columns for rows the program did not print itself (timeout / crash)."""
    a = cfg.argv
    get = lambda k, d="-": a[a.index(k) + 1] if k in a else d
    prog = os.path.basename(a[0])
    if prog == "counter":
        return dict(prog=prog, variant=get("--variant"), threads=get("--threads"), param1=get("--n"),
                    param2="-", param3="-")
    if prog == "barrier_test":
        return dict(prog=prog, variant=get("--barrier"), threads=get("--threads"), param1=get("--rounds"),
                    param2="0", param3=f"verify={0 if '--no-verify' in a else 1};spur=off")
    if prog == "grid":
        bar = get("--barrier")
        return dict(prog=prog, variant=bar, threads="1" if bar == "none" else get("--threads"),
                    param1=get("--size"), param2=get("--iters"), param3=f"imb={get('--imbalance', '1')};work=0")
    return dict(prog=prog)


def run_one(cfg, argv, role, rep, timeout, exp):
    """Run one process; return the row dict (never raises for program failures)."""
    row = dict(exp_id=exp, config_id=cfg.cid, pair_id=cfg.pair, bench_rep=str(rep), role=role,
               timestamp=now(), cmd=cmd_str(argv))
    try:
        res = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, cwd=ROOT)
    except subprocess.TimeoutExpired:
        row.update(meta_from_argv(cfg))
        row.update(rep="0", wall_s="NaN", cpu_s="NaN", ok="TIMEOUT")
        return row
    lines = [l for l in res.stdout.splitlines() if l.strip()]
    parsed = None
    if len(lines) == 1:
        parts = lines[0].split(",")
        if len(parts) == len(CSV_COLS):
            parsed = dict(zip(CSV_COLS, parts))
    if parsed is None or res.returncode != 0:
        errp = os.path.join(LOGS, f"{exp}_{safe(cfg.cid)}_{role}{rep}_rc{res.returncode}.err")
        with open(errp, "w") as f:
            f.write(f"cmd: {cmd_str(argv)}\nrc: {res.returncode}\n--- stdout\n{res.stdout}\n--- stderr\n{res.stderr}")
    if parsed is None:
        row.update(meta_from_argv(cfg))
        row.update(rep="0", wall_s="NaN", cpu_s="NaN", ok="0")
    else:
        row.update(parsed)
        if res.returncode != 0:
            row["ok"] = "0"
    return row


# ----------------------------------------------------------------------------------------------------
# runners
# ----------------------------------------------------------------------------------------------------
def plan_timing(exp, cfgs, reps, seed):
    """Shuffled list of blocks; each block = (pair_id, rep, [cfg,...] in random order)."""
    rng = random.Random(f"{seed}-{exp}")
    pairs = {}
    for c in cfgs:
        pairs.setdefault(c.pair, []).append(c)
    blocks = []
    for pid in pairs:
        for r in range(reps):
            members = list(pairs[pid])
            rng.shuffle(members)
            blocks.append((pid, r, members))
    rng.shuffle(blocks)
    return blocks


def run_timing(exp, cfgs, reps, seed, timeout, t_start_all, budget):
    raw = os.path.join(RAW, f"{exp}.csv")
    gate = os.path.join(RAW, f"{exp}_gate.csv")
    done = read_done(raw)
    gdone = {}
    if os.path.exists(gate):
        with open(gate, newline="") as f:
            for row in csv.DictReader(f):
                if row["role"] == "gate":
                    gdone[row["config_id"]] = row["ok"]
    todo = [c for c in cfgs if any((c.cid, str(r)) not in done for r in range(reps))]
    log(f"{exp}: {len(cfgs)} configs, R={reps}; {len(cfgs) - len(todo)} complete, {len(todo)} to run; "
        f"load1={load_line(exp + ' start'):.2f}")
    # 1) correctness gate
    skip = set()
    for c in todo:
        if gdone.get(c.cid) == "1":
            continue
        row = run_one(c, c.gate_argv, "gate", 0, timeout, exp)
        append_row(gate, row, HEADER)
        log(f"{exp} gate {c.cid}: ok={row['ok']} wall={row['wall_s']}")
        if row["ok"] == "TIMEOUT":
            skip.add(c.cid)
            log(f"{exp}: gate TIMEOUT for {c.cid} -> its timed reps are recorded as TIMEOUT without running")
        elif row["ok"] != "1":
            log(f"{exp}: GATE FAILED for {c.cid} (ok={row['ok']}) -> experiment {exp} stopped (protocol §0.3)")
            return False
    # 2) warm-up (discarded for the statistics, kept in the gate file)
    for c in todo:
        if c.cid in skip:
            continue
        row = run_one(c, c.argv, "warmup", 0, timeout, exp)
        append_row(gate, row, HEADER)
    # 3) shuffled timed repetitions
    blocks = plan_timing(exp, cfgs, reps, seed)
    order_log = os.path.join(LOGS, f"{exp}_order_seed{seed}.txt")
    with open(order_log, "w") as f:
        f.write(f"# {exp} seed={seed} reps={reps} order of (pair, rep, members)\n")
        for pid, r, members in blocks:
            f.write(f"{pid}\t{r}\t{' ; '.join(m.cid for m in members)}\n")
    total = sum(len(m) for _, _, m in blocks)
    k = 0
    t0 = time.time()
    for pid, r, members in blocks:
        for c in members:
            k += 1
            if (c.cid, str(r)) in done:
                continue
            if c.cid in skip:
                row = dict(exp_id=exp, config_id=c.cid, pair_id=c.pair, bench_rep=str(r), role="timed",
                           timestamp=now(), cmd=cmd_str(c.argv) + "  # not run: gate TIMEOUT")
                row.update(meta_from_argv(c))
                row.update(rep="0", wall_s="NaN", cpu_s="NaN", ok="TIMEOUT")
            else:
                row = run_one(c, c.argv, "timed", r, timeout, exp)
            append_row(raw, row, HEADER)
            done.add((c.cid, str(r)))
            if row["ok"] != "1":
                log(f"{exp} [{k}/{total}] {c.cid} rep {r}: ok={row['ok']}")
            elif k % 10 == 0 or k == total:
                el = time.time() - t0
                log(f"{exp} [{k}/{total}] {c.cid} rep {r}: wall={float(row['wall_s']):.4f}s  ({el:.0f}s in {exp})")
    log(f"{exp}: done in {time.time() - t0:.0f}s; load1={load_line(exp + ' end'):.2f}")
    return True


KV = re.compile(r"([A-Za-z_]+)=([^\s()]+)")


def parse_kv(text):
    d = {}
    for line in text.splitlines():
        for k, v in KV.findall(line):
            d.setdefault(k, v)
        m = re.search(r"-> (\w+)\s*$", line)
        if m:
            d["verdict"] = m.group(1)
    return d


def run_demos(exp, demos, timeout):
    raw = os.path.join(RAW, f"{exp}.csv")
    done = read_done(raw)
    log(f"{exp}: {len(demos)} demo runs; load1={load_line(exp + ' start'):.2f}")
    logf = os.path.join(LOGS, f"{exp}_demo.log")
    keys = []
    for d in demos:
        for k in d.keys:
            if k not in keys:
                keys.append(k)
    header = ["exp_id", "config_id", "bench_rep", "rc", "status", "sha256", "lines", "timestamp", "cmd"] + keys
    for d in demos:
        if (d.rid, "0") in done:
            continue
        env = dict(os.environ, **(d.env or {}))
        t_to = max(timeout, 200) if d.kind == "script" else timeout
        row = dict(exp_id=exp, config_id=d.rid, bench_rep="0", timestamp=now(), cmd=cmd_str(d.argv))
        if d.env:
            row["cmd"] = " ".join(f"{k}={cmd_str([v])}" for k, v in d.env.items()) + " " + row["cmd"]
        try:
            res = subprocess.run(d.argv, capture_output=True, text=True, timeout=t_to, cwd=ROOT, env=env)
            rc, out, err, status = res.returncode, res.stdout, res.stderr, "done"
        except subprocess.TimeoutExpired as e:
            rc, status = "", "TIMEOUT"
            out = (e.stdout or b"").decode() if isinstance(e.stdout, bytes) else (e.stdout or "")
            err = (e.stderr or b"").decode() if isinstance(e.stderr, bytes) else (e.stderr or "")
        row.update(rc=str(rc), status=status)
        if d.kind == "dump":
            props = [l for l in out.splitlines() if l.startswith("proposal ")]
            row["sha256"] = hashlib.sha256("\n".join(props).encode()).hexdigest()
            row["lines"] = str(len(props))
            summary = [l for l in out.splitlines() if not l.startswith("proposal ")]
            row.update({k: v for k, v in parse_kv("\n".join(summary)).items() if k in keys})
            shown = "\n".join(props[:5] + ["... (%d proposal lines, sha256 %s)" % (len(props), row["sha256"])]
                              + summary)
        else:
            row.update({k: v for k, v in parse_kv(out).items() if k in keys})
            shown = out
        with open(logf, "a") as f:
            f.write(f"### {row['timestamp']} {d.rid}\n$ {row['cmd']}\nrc={rc} status={status}\n{shown}")
            if err.strip():
                f.write(f"--- stderr\n{err}")
            f.write("\n")
        if d.kind == "script":
            with open(os.path.join(LOGS, f"{safe(d.rid)}.log"), "w") as f:
                f.write(out + ("\n--- stderr\n" + err if err.strip() else ""))
        append_row(raw, row, header)
        log(f"{exp} {d.rid}: rc={rc} {status} {row.get('verdict', '')}")
    log(f"{exp}: done; load1={load_line(exp + ' end'):.2f}")
    return True


# ----------------------------------------------------------------------------------------------------
def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mode", choices=["minimal", "full"], default="minimal")
    ap.add_argument("--only", default="", help="comma list of " + ",".join(ALL_EXPS) + " (aliases E4,E5,DEMOS,TIMING)")
    ap.add_argument("--reps", type=int, default=None, help="timed repetitions (default 5 minimal, 10 full)")
    ap.add_argument("--timeout", type=float, default=60.0, help="per-process timeout in s (default 60)")
    ap.add_argument("--seed", type=int, default=20261206, help="shuffle seed (logged)")
    ap.add_argument("--dry-run", action="store_true", help="print the planned commands and the estimate")
    ap.add_argument("--out", default=None, help="results directory (default: results/; for smoke tests)")
    args = ap.parse_args()
    global RAW, LOGS
    if args.out:
        RAW = os.path.join(os.path.abspath(args.out), "raw")
        LOGS = os.path.join(os.path.abspath(args.out), "logs")

    reps = args.reps or (5 if args.mode == "minimal" else 10)
    exps = ALL_EXPS
    if args.only:
        exps = []
        for e in args.only.split(","):
            e = e.strip()
            for x in ALIASES.get(e, [e]):
                if x not in ALL_EXPS:
                    ap.error(f"unknown experiment {x}")
                if x not in exps:
                    exps.append(x)
    p, c, note = machine_params()
    if note:
        log(note)

    plan = []
    for e in exps:
        if e in TIMING_BUILDERS:
            plan.append((e, "timing", TIMING_BUILDERS[e](args.mode, p, c)))
        else:
            plan.append((e, "demo", DEMO_BUILDERS[e](args.mode, p, c)))

    if args.dry_run:
        print(f"# bench.py dry run: mode={args.mode} R={reps} timeout={args.timeout}s seed={args.seed} "
              f"P={p} C={c} T_set={tset(p)}")
        grand_runs = 0
        grand_s = 0.0
        rows = []
        for e, kind, items in plan:
            if kind == "timing":
                runs = len(items) * (reps + 2)
                est = sum(min(x.gate_est, args.timeout) + (reps + 1) * min(x.est, args.timeout) for x in items)
                print(f"\n## {e}: {len(items)} configs x (1 gate + 1 warm-up + {reps} timed) = {runs} runs")
                for x in items:
                    print(f"  [{x.est:8.2f} s/run] {cmd_str(x.argv)}")
                    if x.gate_argv is not x.argv:
                        print(f"  [{x.gate_est:8.2f} s gate] {cmd_str(x.gate_argv)}")
            else:
                runs = len(items)
                est = sum(min(x.est, args.timeout if x.kind != 'script' else 200) for x in items)
                print(f"\n## {e}: {runs} demo runs")
                for x in items:
                    envs = " ".join(f"{k}={v}" for k, v in (x.env or {}).items())
                    print(f"  [{x.est:8.2f} s] {envs + ' ' if envs else ''}{cmd_str(x.argv)}")
            rows.append((e, runs, est))
            grand_runs += runs
            grand_s += est
        print("\n## Estimate (calibrated cost model, process wall time; excludes Python overhead ~10 ms/run)")
        print(f"{'exp':8s} {'runs':>6s} {'est_s':>8s} {'est_min':>8s}")
        for e, runs, est in rows:
            print(f"{e:8s} {runs:6d} {est:8.0f} {est / 60:8.1f}")
        over = grand_runs * 0.01
        print(f"{'TOTAL':8s} {grand_runs:6d} {grand_s + over:8.0f} {(grand_s + over) / 60:8.1f}")
        print("\n## Deviations from EXPERIMENTS.md")
        for d in DEVIATIONS:
            print(f"- {d}")
        return 0

    os.makedirs(RAW, exist_ok=True)
    os.makedirs(LOGS, exist_ok=True)
    for prog in ("counter", "buffer", "bank", "barrier_test", "grid"):
        if not os.access(b(prog), os.X_OK):
            log(f"missing release binary {b(prog)}: run `make`")
            return 2
    l1 = load_line("bench start")
    log(f"bench.py mode={args.mode} R={reps} timeout={args.timeout} seed={args.seed} P={p} C={c} "
        f"exps={','.join(exps)} load1={l1:.2f}")
    if l1 > 0.5 * p:
        log(f"WARNING: load {l1:.2f} > 0.5*P = {0.5 * p}; results (spin!) will be distorted")
    if any(e == "E3" for e in exps) and not os.access(os.path.join(ROOT, "build", "debug", "bank"), os.X_OK):
        log("building debug binaries for the gdb backtrace (make debug; not used for timing)")
        subprocess.run(["make", "-s", "debug"], cwd=ROOT, stdout=subprocess.DEVNULL)
    t_all = time.time()
    ok_all = True
    for e, kind, items in plan:
        if kind == "timing":
            ok_all &= run_timing(e, items, reps, args.seed, args.timeout, t_all, None)
        else:
            ok_all &= run_demos(e, items, args.timeout)
    log(f"bench.py finished in {time.time() - t_all:.0f}s; load1={load_line('bench end'):.2f}")
    return 0 if ok_all else 1


if __name__ == "__main__":
    sys.exit(main())
