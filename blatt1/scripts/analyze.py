#!/usr/bin/env python3
"""Analysis of results/raw/*.csv (written by scripts/bench.py) -> results/summary, results/plots.

    python3 scripts/analyze.py                 # all experiments found in results/raw
    python3 scripts/analyze.py --res DIR       # other results directory (smoke tests)

Statistics use only rows with ok == 1; every other row (ok=0, TIMEOUT) is counted and reported.
Per configuration: n, median, Q1, Q3, IQR, min, max of wall_s and cpu_s (Q1/Q3: inclusive quartiles,
`statistics.quantiles(method="inclusive")`). Derived values are computed from the medians.
Paired variants get an exact two-sided Mann-Whitney U test (p value) on wall_s.
Plots need matplotlib; without it only the tables are written.
"""
import argparse
import csv
import itertools
import math
import os
import re
import statistics as st
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

try:
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.colors import TwoSlopeNorm

    HAVE_MPL = True
except Exception:  # pragma: no cover
    HAVE_MPL = False


# ----------------------------------------------------------------------------------------------------
def fnum(x):
    try:
        return float(x)
    except (TypeError, ValueError):
        return float("nan")


def describe(xs):
    xs = sorted(x for x in xs if not math.isnan(x))
    n = len(xs)
    if n == 0:
        return dict(n=0, median=math.nan, q1=math.nan, q3=math.nan, iqr=math.nan, min=math.nan, max=math.nan)
    if n == 1:
        q1 = q3 = xs[0]
    else:
        q1, _, q3 = st.quantiles(xs, n=4, method="inclusive")
    return dict(n=n, median=st.median(xs), q1=q1, q3=q3, iqr=q3 - q1, min=xs[0], max=xs[-1])


def mann_whitney_p(a, b):
    """Exact two-sided Mann-Whitney U p value (small samples; ties get mid ranks)."""
    a, b = list(a), list(b)
    n1, n2 = len(a), len(b)
    if n1 == 0 or n2 == 0 or math.comb(n1 + n2, n1) > 300000:
        return math.nan
    allv = a + b
    order = sorted(range(len(allv)), key=lambda i: allv[i])
    ranks = [0.0] * len(allv)
    i = 0
    while i < len(order):
        j = i
        while j + 1 < len(order) and allv[order[j + 1]] == allv[order[i]]:
            j += 1
        for k in range(i, j + 1):
            ranks[order[k]] = (i + j) / 2 + 1
        i = j + 1
    r1 = sum(ranks[:n1])
    u_obs = r1 - n1 * (n1 + 1) / 2
    mu = n1 * n2 / 2
    dev = abs(u_obs - mu)
    cnt = tot = 0
    for comb in itertools.combinations(range(n1 + n2), n1):
        u = sum(ranks[k] for k in comb) - n1 * (n1 + 1) / 2
        tot += 1
        if abs(u - mu) >= dev - 1e-9:
            cnt += 1
    return cnt / tot


def fmt(x, digits=4):
    if x is None or (isinstance(x, float) and math.isnan(x)):
        return "–"
    if isinstance(x, int):
        return str(x)
    ax = abs(x)
    if ax != 0 and (ax >= 1e5 or ax < 1e-3):
        return f"{x:.3g}"
    return f"{x:.{digits}g}"


def mqi(s, scale=1.0, digits=4):
    """'median [Q1–Q3]' string."""
    if s["n"] == 0:
        return "–"
    return f"{fmt(s['median'] * scale, digits)} [{fmt(s['q1'] * scale, digits)}–{fmt(s['q3'] * scale, digits)}]"


def read_rows(path):
    if not os.path.exists(path):
        return []
    with open(path, newline="") as f:
        return list(csv.DictReader(f))


def parse_cid(cid):
    d = {}
    for part in cid.split("|")[2:]:
        if "=" in part:
            k, v = part.split("=", 1)
            d[k] = v
        else:
            d["phase"] = part
    return d


def env_pc(res):
    p = os.cpu_count() or 1
    c = max(1, p // 2)
    env = os.path.join(res, "env.txt")
    if os.path.exists(env):
        t = open(env, encoding="utf-8").read()
        m = re.search(r"^P \(logical CPUs, nproc\): (\d+)", t, re.M)
        p = int(m.group(1)) if m else p
        m = re.search(r"^C \(physical cores\): (\d+)", t, re.M)
        c = int(m.group(1)) if m else c
    return p, c


# ----------------------------------------------------------------------------------------------------
class Exp:
    """All timed rows of one experiment, grouped by config_id."""

    def __init__(self, res, name):
        self.name = name
        self.rows = read_rows(os.path.join(res, "raw", f"{name}.csv"))
        self.gate = read_rows(os.path.join(res, "raw", f"{name}_gate.csv"))
        self.cfg = {}
        self.bad = []
        for r in self.rows:
            c = self.cfg.setdefault(r["config_id"], dict(rows=[], ok=[], notok={}, first=r))
            c["rows"].append(r)
            if r["ok"] == "1":
                c["ok"].append(r)
            else:
                c["notok"][r["ok"]] = c["notok"].get(r["ok"], 0) + 1
                self.bad.append(r)
        for cid, c in self.cfg.items():
            c["meta"] = parse_cid(cid)
            c["variant"] = cid.split("|")[1]
            c["wall"] = describe([fnum(r["wall_s"]) for r in c["ok"]])
            c["cpu"] = describe([fnum(r["cpu_s"]) for r in c["ok"]])
            c["walls"] = [fnum(r["wall_s"]) for r in c["ok"]]
            c["cpus"] = [fnum(r["cpu_s"]) for r in c["ok"]]
            c["first"] = c["rows"][0]
        self.reps = max((len(c["rows"]) for c in self.cfg.values()), default=0)

    def badsummary(self):
        gate_bad = [g for g in self.gate if g["ok"] != "1"]
        lines = [f"Timed rows: {len(self.rows)}, used (ok=1): {len(self.rows) - len(self.bad)}, "
                 f"dropped (ok≠1): {len(self.bad)}."]
        kinds = {}
        for r in self.bad:
            kinds.setdefault((r["config_id"], r["ok"]), 0)
            kinds[(r["config_id"], r["ok"])] += 1
        for (cid, ok), k in sorted(kinds.items()):
            lines.append(f"- dropped: `{cid}` ok={ok} × {k}")
        for g in gate_bad:
            lines.append(f"- {g['role']} run not ok: `{g['config_id']}` ok={g['ok']}")
        return lines


def write_csv(path, rows, cols):
    with open(path, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=cols, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            w.writerow({k: (f"{v:.6g}" if isinstance(v, float) else v) for k, v in r.items()})


def stat_cols(prefix, s):
    return {f"{prefix}_{k}": v for k, v in s.items()}


BASE_COLS = ["config_id", "variant", "threads"]
STAT_COLS = [f"{p}_{k}" for p in ("wall", "cpu") for k in ("n", "median", "q1", "q3", "iqr", "min", "max")]


def caption(fig, text):
    fig.text(0.01, -0.01, text, fontsize=7, ha="left", va="top", color="0.3")


def vlines_cp(ax, p, c):
    ts = sorted({float(x) for ln in ax.lines for x in ln.get_xdata()} | {float(c), float(p)})
    ax.set_xticks(ts)
    ax.set_xticklabels([f"{t:g}" for t in ts])
    ax.minorticks_off() if ax.get_yscale() == "linear" else ax.xaxis.set_minor_locator(matplotlib.ticker.NullLocator())
    ax.axvline(c, color="0.5", ls=":", lw=1)
    ax.axvline(p, color="0.5", ls="--", lw=1)
    ymin, ymax = ax.get_ylim()
    ax.text(c, ymax, f" C={c}", va="top", fontsize=7, color="0.4")
    ax.text(p, ymax, f" P={p}", va="top", fontsize=7, color="0.4")


def save(fig, res, name):
    os.makedirs(os.path.join(res, "plots"), exist_ok=True)
    path = os.path.join(res, "plots", name)
    fig.savefig(path, dpi=150, bbox_inches="tight")
    plt.close(fig)
    return path


def nrange(cfgs):
    ns = [c["wall"]["n"] for c in cfgs]
    return f"n={min(ns)}" if min(ns) == max(ns) else f"n={min(ns)}–{max(ns)}"


# ----------------------------------------------------------------------------------------------------
def counter_table(e, res, p, c, variants, title, pair_ratio):
    """E1 / E5a: throughput, ns/op, cpu/wall; ratio of pair_ratio[0]/pair_ratio[1] per T."""
    out = []
    for cid, cf in e.cfg.items():
        t = int(cf["meta"]["T"])
        n = float(cf["meta"]["N"])
        w = cf["wall"]
        ops = t * n
        row = dict(config_id=cid, variant=cf["variant"], threads=t, N=int(n))
        row.update(stat_cols("wall", w))
        row.update(stat_cols("cpu", cf["cpu"]))
        row["throughput_ops_s"] = ops / w["median"] if w["n"] else math.nan
        row["throughput_q1"] = ops / w["q3"] if w["n"] else math.nan  # slower quartile
        row["throughput_q3"] = ops / w["q1"] if w["n"] else math.nan
        row["ns_per_op"] = w["median"] * 1e9 / ops if w["n"] else math.nan
        row["ns_per_op_q1"] = w["q1"] * 1e9 / ops if w["n"] else math.nan
        row["ns_per_op_q3"] = w["q3"] * 1e9 / ops if w["n"] else math.nan
        row["cpu_per_wall"] = cf["cpu"]["median"] / w["median"] if w["n"] else math.nan
        row["dropped"] = sum(cf["notok"].values())
        out.append(row)
    out.sort(key=lambda r: (r["threads"], r["variant"]))
    # pair ratios
    by = {(r["variant"], r["threads"]): r for r in out}
    cfg_by = {(cf["variant"], int(cf["meta"]["T"])): cf for cf in e.cfg.values()}
    a, bvar = pair_ratio
    for r in out:
        t = r["threads"]
        if (a, t) in by and (bvar, t) in by:
            ra, rb = by[(a, t)], by[(bvar, t)]
            r[f"ns_ratio_{a}_{bvar}"] = ra["ns_per_op"] / rb["ns_per_op"]
            r[f"cpu_per_op_ratio_{a}_{bvar}"] = (ra["cpu_median"] / (ra["threads"] * ra["N"])) / (
                rb["cpu_median"] / (rb["threads"] * rb["N"]))
            r["mwu_p_ns_per_op"] = mann_whitney_p(
                [x / ra["N"] for x in cfg_by[(a, t)]["walls"]], [x / rb["N"] for x in cfg_by[(bvar, t)]["walls"]])
    cols = BASE_COLS + ["N"] + STAT_COLS + ["throughput_ops_s", "throughput_q1", "throughput_q3", "ns_per_op",
                                            "ns_per_op_q1", "ns_per_op_q3", "cpu_per_wall",
                                            f"ns_ratio_{a}_{bvar}", f"cpu_per_op_ratio_{a}_{bvar}",
                                            "mwu_p_ns_per_op", "dropped"]
    write_csv(os.path.join(res, "summary", f"{e.name}.csv"), out, cols)
    md = [f"# {e.name} – {title}", "", f"P={p}, C={c}. Values: median [Q1–Q3] over n ok repetitions.", ""]
    md += e.badsummary() + [""]
    md.append("| variant | T | N/thread | n | wall_s | cpu_s | ns/op (wall·1e9/(T·N)) | throughput [ops/s] | "
              f"cpu/wall | {a}/{bvar} ns/op | {a}/{bvar} cpu/op | MWU p |")
    md.append("|---|---|---|---|---|---|---|---|---|---|---|---|")
    for r in out:
        cf = e.cfg[r["config_id"]]
        ops = r["threads"] * r["N"]
        md.append(f"| {r['variant']} | {r['threads']} | {r['N']:.0e} | {cf['wall']['n']} | {mqi(cf['wall'])} | "
                  f"{mqi(cf['cpu'])} | {mqi(cf['wall'], 1e9 / ops)} | {fmt(r['throughput_ops_s'])} | "
                  f"{fmt(r['cpu_per_wall'], 3)} | {fmt(r.get(f'ns_ratio_{a}_{bvar}'), 3)} | "
                  f"{fmt(r.get(f'cpu_per_op_ratio_{a}_{bvar}'), 3)} | {fmt(r.get('mwu_p_ns_per_op'), 2)} |")
    open(os.path.join(res, "summary", f"{e.name}.md"), "w").write("\n".join(md) + "\n")
    return out


def plot_counter(e, res, out, p, c, key, ylabel, fname, title, variants):
    if not HAVE_MPL or not out:
        return None
    fig, ax = plt.subplots(figsize=(6.4, 4.2))
    for v, mk in zip(variants, "osd^"):
        rs = [r for r in out if r["variant"] == v and r["wall_n"] > 0]
        if not rs:
            continue
        xs = [r["threads"] for r in rs]
        ys = [r[key] for r in rs]
        lo = [r[key] - r[key + "_q1"] for r in rs]
        hi = [r[key + "_q3"] - r[key] for r in rs]
        lo, hi = [abs(x) for x in lo], [abs(x) for x in hi]
        ax.errorbar(xs, ys, yerr=[lo, hi], marker=mk, capsize=3, label=v)
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xlabel("threads T")
    ax.set_ylabel(ylabel)
    ax.set_title(title)
    ax.grid(True, which="both", alpha=0.3)
    vlines_cp(ax, p, c)
    ax.legend()
    cfgs = list(e.cfg.values())
    caption(fig, f"{e.name}: median, whiskers = IQR (Q1–Q3); {nrange(cfgs)} ok runs per point, R={e.reps}; "
                 f"P={p}, C={c}; release -O2")
    return save(fig, res, fname)


def analyze_e1(res, p, c):
    e = Exp(res, "E1")
    if not e.rows:
        return []
    out = counter_table(e, res, p, c, ["mutex", "local"], "A1 mutex vs local counter (weak scaling)",
                        ("mutex", "local"))
    for r in out:  # throughput quartile keys for the plot helper
        r["tp"] = r["throughput_ops_s"]
        r["tp_q1"] = r["throughput_q1"]
        r["tp_q3"] = r["throughput_q3"]
    plots = [plot_counter(e, res, out, p, c, "tp", "throughput [increments/s] (log)", "E1_throughput.png",
                          "E1: counter throughput vs threads", ["mutex", "local"]),
             plot_counter(e, res, out, p, c, "ns_per_op", "ns per increment (wall·1e9/(T·N), log)",
                          "E1_ns_per_op.png", "E1: time per increment vs threads", ["mutex", "local"])]
    return [x for x in plots if x]


def analyze_e5a(res, p, c):
    e = Exp(res, "E5a")
    if not e.rows:
        return []
    out = counter_table(e, res, p, c, ["mutex", "spin"], "A5 lock: spinlock vs mutex", ("spin", "mutex"))
    plots = [plot_counter(e, res, out, p, c, "ns_per_op", "ns per increment (wall·1e9/(T·N), log)",
                          "E5a_ns_per_op.png", "E5a: spinlock vs mutex, time per increment", ["mutex", "spin"])]
    if HAVE_MPL and out:
        fig, ax = plt.subplots(figsize=(6.4, 4.2))
        for v, mk in (("mutex", "o"), ("spin", "s")):
            rs = [r for r in out if r["variant"] == v and r["wall_n"] > 0]
            ax.plot([r["threads"] for r in rs], [r["cpu_per_wall"] for r in rs], marker=mk, label=v)
        ts = sorted({r["threads"] for r in out})
        ax.plot(ts, [min(t, p) for t in ts], "k:", lw=1, label="min(T, P)")
        ax.set_xscale("log", base=2)
        ax.set_xlabel("threads T")
        ax.set_ylabel("cpu_s / wall_s (busy CPUs)")
        ax.set_title("E5a: CPU utilisation")
        ax.grid(True, alpha=0.3)
        vlines_cp(ax, p, c)
        ax.legend()
        caption(fig, f"E5a: ratio of medians; {nrange(list(e.cfg.values()))} ok runs per point, R={e.reps}; P={p}, C={c}")
        plots.append(save(fig, res, "E5a_cpu_per_wall.png"))
    return [x for x in plots if x]


def analyze_e4a(res, p, c):
    e = Exp(res, "E4a")
    if not e.rows:
        return []
    out = []
    for cid, cf in e.cfg.items():
        t = int(cf["meta"]["T"])
        rounds = float(cf["meta"]["R"])
        row = dict(config_id=cid, variant=cf["variant"], threads=t, rounds=int(rounds))
        row.update(stat_cols("wall", cf["wall"]))
        row.update(stat_cols("cpu", cf["cpu"]))
        w = cf["wall"]
        row["ns_per_round"] = w["median"] * 1e9 / rounds if w["n"] else math.nan
        row["ns_per_round_q1"] = w["q1"] * 1e9 / rounds if w["n"] else math.nan
        row["ns_per_round_q3"] = w["q3"] * 1e9 / rounds if w["n"] else math.nan
        row["cpu_per_wall"] = cf["cpu"]["median"] / w["median"] if w["n"] else math.nan
        row["dropped"] = sum(cf["notok"].values())
        out.append(row)
    out.sort(key=lambda r: (r["threads"], r["variant"]))
    by = {(r["variant"], r["threads"]): r for r in out}
    cfg_by = {(cf["variant"], int(cf["meta"]["T"])): cf for cf in e.cfg.values()}
    for r in out:
        t = r["threads"]
        if ("spin", t) in by and ("cond", t) in by:
            r["ratio_spin_cond"] = by[("spin", t)]["ns_per_round"] / by[("cond", t)]["ns_per_round"]
            rs, rc = by[("spin", t)]["rounds"], by[("cond", t)]["rounds"]
            r["mwu_p"] = mann_whitney_p([x / rs for x in cfg_by[("spin", t)]["walls"]],
                                        [x / rc for x in cfg_by[("cond", t)]["walls"]])
    cols = BASE_COLS + ["rounds"] + STAT_COLS + ["ns_per_round", "ns_per_round_q1", "ns_per_round_q3",
                                                 "cpu_per_wall", "ratio_spin_cond", "mwu_p", "dropped"]
    write_csv(os.path.join(res, "summary", "E4a.csv"), out, cols)
    md = ["# E4a – barrier crossing cost (barrier_test --no-verify)", "",
          f"P={p}, C={c}. ns/round = wall·1e9/rounds; median [Q1–Q3].", ""] + e.badsummary() + [""]
    md += ["| barrier | T | rounds | n | wall_s | ns/round | cpu/wall | spin/cond ns | MWU p |",
           "|---|---|---|---|---|---|---|---|---|"]
    for r in out:
        cf = e.cfg[r["config_id"]]
        md.append(f"| {r['variant']} | {r['threads']} | {r['rounds']} | {cf['wall']['n']} | {mqi(cf['wall'])} | "
                  f"{mqi(cf['wall'], 1e9 / r['rounds'])} | {fmt(r['cpu_per_wall'], 3)} | "
                  f"{fmt(r.get('ratio_spin_cond'), 3)} | {fmt(r.get('mwu_p'), 2)} |")
    open(os.path.join(res, "summary", "E4a.md"), "w").write("\n".join(md) + "\n")
    if not HAVE_MPL:
        return []
    fig, ax = plt.subplots(figsize=(6.4, 4.2))
    for v, mk in (("cond", "o"), ("spin", "s")):
        rs = [r for r in out if r["variant"] == v and r["wall_n"] > 0]
        ax.errorbar([r["threads"] for r in rs], [r["ns_per_round"] for r in rs],
                    yerr=[[r["ns_per_round"] - r["ns_per_round_q1"] for r in rs],
                          [r["ns_per_round_q3"] - r["ns_per_round"] for r in rs]], marker=mk, capsize=3,
                    label=f"{v} barrier")
    ax.set_xscale("log", base=2)
    ax.set_yscale("log")
    ax.set_xlabel("threads T")
    ax.set_ylabel("ns per barrier round (log)")
    ax.set_title("E4a: cost of one barrier crossing")
    ax.grid(True, which="both", alpha=0.3)
    vlines_cp(ax, p, c)
    ax.legend()
    caption(fig, f"E4a: median, whiskers = IQR; {nrange(list(e.cfg.values()))} ok runs per point, R={e.reps}; "
                 f"rounds per config see E4a.md; P={p}, C={c}")
    return [save(fig, res, "E4a_ns_per_barrier.png")]


def analyze_e4b(res, p, c):
    e = Exp(res, "E4b")
    if not e.rows:
        return []
    base = {}
    for cid, cf in e.cfg.items():
        if cf["variant"] == "none":
            base[int(cf["meta"]["N"])] = cf
    out = []
    for cid, cf in e.cfg.items():
        n = int(cf["meta"]["N"])
        k = int(cf["meta"]["K"])
        t = int(cf["meta"]["T"])
        w = cf["wall"]
        row = dict(config_id=cid, variant=cf["variant"], threads=t, N=n, iters=k)
        row.update(stat_cols("wall", w))
        row.update(stat_cols("cpu", cf["cpu"]))
        b = base.get(n)
        tseq = b["wall"]["median"] if b and b["wall"]["n"] else math.nan
        row["t_seq_median"] = tseq
        row["speedup"] = tseq / w["median"] if w["n"] else math.nan
        row["speedup_q1"] = tseq / w["q3"] if w["n"] else math.nan
        row["speedup_q3"] = tseq / w["q1"] if w["n"] else math.nan
        row["efficiency"] = row["speedup"] / t
        row["us_per_iter"] = w["median"] * 1e6 / k if w["n"] else math.nan
        comp = tseq / k / min(t, p) * 1e6 if cf["variant"] != "none" else tseq / k * 1e6
        row["compute_us_per_iter_est"] = comp
        row["sync_us_per_iter_est"] = row["us_per_iter"] - comp
        row["cpu_per_wall"] = cf["cpu"]["median"] / w["median"] if w["n"] else math.nan
        row["dropped"] = sum(cf["notok"].values())
        out.append(row)
    out.sort(key=lambda r: (r["N"], r["variant"] != "none", r["threads"]))
    cols = BASE_COLS + ["N", "iters"] + STAT_COLS + ["t_seq_median", "speedup", "speedup_q1", "speedup_q3",
                                                     "efficiency", "us_per_iter", "compute_us_per_iter_est",
                                                     "sync_us_per_iter_est", "cpu_per_wall", "dropped"]
    write_csv(os.path.join(res, "summary", "E4b.csv"), out, cols)
    md = ["# E4b – Jacobi grid speed-up (cond barrier vs sequential `none`)", "",
          f"P={p}, C={c}. S = median(T_seq)/median(T_par) with the same N/iters; S quartiles from the wall "
          "quartiles of the parallel run. compute ≈ T_seq/iters/min(T,P), sync = measured − compute.", ""]
    md += e.badsummary() + [""]
    md += ["| N | iters | variant | T | n | wall_s | S [Q1–Q3] | efficiency | µs/iter | compute µs/iter (est) | "
           "sync µs/iter (est) | cpu/wall |", "|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in out:
        cf = e.cfg[r["config_id"]]
        md.append(f"| {r['N']} | {r['iters']} | {r['variant']} | {r['threads']} | {cf['wall']['n']} | "
                  f"{mqi(cf['wall'])} | {fmt(r['speedup'], 3)} [{fmt(r['speedup_q1'], 3)}–{fmt(r['speedup_q3'], 3)}] | "
                  f"{fmt(r['efficiency'], 3)} | {fmt(r['us_per_iter'])} | {fmt(r['compute_us_per_iter_est'])} | "
                  f"{fmt(r['sync_us_per_iter_est'])} | {fmt(r['cpu_per_wall'], 3)} |")
    open(os.path.join(res, "summary", "E4b.md"), "w").write("\n".join(md) + "\n")
    if not HAVE_MPL:
        return []
    plots = []
    fig, ax = plt.subplots(figsize=(6.4, 4.2))
    ns = sorted({r["N"] for r in out})
    for n, mk in zip(ns, "osd^v"):
        rs = [r for r in out if r["N"] == n and r["variant"] == "cond" and r["wall_n"] > 0]
        ax.errorbar([r["threads"] for r in rs], [r["speedup"] for r in rs],
                    yerr=[[r["speedup"] - r["speedup_q1"] for r in rs], [r["speedup_q3"] - r["speedup"] for r in rs]],
                    marker=mk, capsize=3, label=f"N={n} (iters={rs[0]['iters'] if rs else '?'})")
    ts = sorted({r["threads"] for r in out if r["variant"] == "cond"})
    ax.plot(ts, ts, "k:", lw=1, label="ideal S=T")
    ax.set_xscale("log", base=2)
    ax.set_yscale("log", base=2)
    ax.set_xlabel("threads T")
    ax.set_ylabel("speed-up S = T_seq / T_par (log)")
    ax.set_title("E4b: grid speed-up with the cond barrier")
    ax.grid(True, which="both", alpha=0.3)
    vlines_cp(ax, p, c)
    # drawn after vlines_cp: its x data (0, 1) must not become ticks on the log2 axis
    ax.axhline(1, color="0.6", lw=0.8)
    ax.legend(fontsize=8)
    caption(fig, f"E4b: medians, whiskers from wall IQR; {nrange(list(e.cfg.values()))} ok runs per config, "
                 f"R={e.reps}; constant total work ≈4e8 cell updates; P={p}, C={c}")
    plots.append(save(fig, res, "E4b_speedup.png"))
    # time per iteration split
    rs = [r for r in out if r["variant"] == "cond" and r["wall_n"] > 0]
    if rs:
        fig, axs = plt.subplots(1, len(ns), figsize=(4.0 * len(ns), 4.0), squeeze=False)
        for ax, n in zip(axs[0], ns):
            sub = [r for r in rs if r["N"] == n]
            labels = [str(r["threads"]) for r in sub]
            comp = [r["compute_us_per_iter_est"] for r in sub]
            sync = [max(0.0, r["sync_us_per_iter_est"]) for r in sub]
            ax.bar(labels, comp, label="compute (est.)")
            ax.bar(labels, sync, bottom=comp, label="sync overhead (measured − compute)")
            ax.set_yscale("log")
            ax.set_title(f"N={n}")
            ax.set_xlabel("threads T")
            ax.set_ylabel("µs per iteration (log)")
            ax.grid(True, axis="y", which="both", alpha=0.3)
        axs[0][0].legend(fontsize=7)
        caption(fig, f"E4b: medians; compute ≈ T_seq/iters/min(T,P); R={e.reps}; P={p}, C={c}")
        plots.append(save(fig, res, "E4b_time_per_iter.png"))
    return plots


def analyze_e5b(res, p, c):
    e = Exp(res, "E5b")
    if not e.rows:
        return []
    out = []
    for cid, cf in e.cfg.items():
        m = cf["meta"]
        w = cf["wall"]
        row = dict(config_id=cid, variant=cf["variant"], threads=int(m["T"]), N=int(m["N"]), iters=int(m["K"]),
                   imb=int(m["imb"]), phase=m.get("phase", ""))
        row.update(stat_cols("wall", w))
        row.update(stat_cols("cpu", cf["cpu"]))
        row["us_per_iter"] = w["median"] * 1e6 / row["iters"] if w["n"] else math.nan
        row["cpu_per_wall"] = cf["cpu"]["median"] / w["median"] if w["n"] else math.nan
        row["dropped"] = sum(cf["notok"].values())
        out.append(row)
    key = lambda r: (r["threads"], r["phase"], r["imb"])
    by = {(key(r), r["variant"]): r for r in out}
    cfg_by = {(key(r), r["variant"]): e.cfg[r["config_id"]] for r in out}
    for r in out:
        k = key(r)
        if (k, "spin") in by and (k, "cond") in by:
            s, cd = by[(k, "spin")], by[(k, "cond")]
            r["wall_ratio_spin_cond"] = s["wall_median"] / cd["wall_median"] if cd["wall_n"] and s["wall_n"] else math.nan
            r["cpu_ratio_spin_cond"] = s["cpu_median"] / cd["cpu_median"] if cd["wall_n"] and s["wall_n"] else math.nan
            r["mwu_p_wall"] = mann_whitney_p(cfg_by[(k, "spin")]["walls"], cfg_by[(k, "cond")]["walls"])
    out.sort(key=lambda r: (r["threads"], r["phase"] != "short", r["imb"], r["variant"]))
    cols = BASE_COLS + ["N", "iters", "imb", "phase"] + STAT_COLS + ["us_per_iter", "cpu_per_wall",
                                                                     "wall_ratio_spin_cond", "cpu_ratio_spin_cond",
                                                                     "mwu_p_wall", "dropped"]
    write_csv(os.path.join(res, "summary", "E5b.csv"), out, cols)
    md = ["# E5b – spin vs cond barrier in the grid (full factorial)", "",
          f"P={p}, C={c}. short = N=128, long = N=1024 (iters per T see column); imb = `--imbalance`. "
          "Ratios are spin/cond of the medians (same workload per pair).", ""] + e.badsummary() + [""]
    md += ["| T | phase | N | iters | imb | barrier | n | wall_s | cpu_s | cpu/wall | µs/iter | spin/cond wall | "
           "spin/cond cpu | MWU p |", "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in out:
        cf = e.cfg[r["config_id"]]
        md.append(f"| {r['threads']} | {r['phase']} | {r['N']} | {r['iters']} | {r['imb']} | {r['variant']} | "
                  f"{cf['wall']['n']} | {mqi(cf['wall'])} | {mqi(cf['cpu'])} | {fmt(r['cpu_per_wall'], 3)} | "
                  f"{fmt(r['us_per_iter'])} | {fmt(r.get('wall_ratio_spin_cond'), 3)} | "
                  f"{fmt(r.get('cpu_ratio_spin_cond'), 3)} | {fmt(r.get('mwu_p_wall'), 2)} |")
    open(os.path.join(res, "summary", "E5b.md"), "w").write("\n".join(md) + "\n")
    if not HAVE_MPL:
        return []
    plots = []
    groups = sorted({key(r) for r in out}, key=lambda k: (k[0], k[1] != "short", k[2]))
    labels = [f"T={t}\n{ph}\nimb={i}" for t, ph, i in groups]
    fig, axs = plt.subplots(2, 1, figsize=(max(8, 0.75 * len(groups)), 7.5), sharex=True)
    for ax, what, unit in ((axs[0], "wall", "wall_s"), (axs[1], "cpu", "cpu_s")):
        for j, (v, col) in enumerate((("cond", "tab:blue"), ("spin", "tab:red"))):
            xs, ys, lo, hi = [], [], [], []
            for gi, g in enumerate(groups):
                r = by.get((g, v))
                if r is None or r["wall_n"] == 0:
                    continue
                xs.append(gi + (j - 0.5) * 0.4)
                ys.append(r[f"{what}_median"])
                lo.append(r[f"{what}_median"] - r[f"{what}_q1"])
                hi.append(r[f"{what}_q3"] - r[f"{what}_median"])
            ax.bar(xs, ys, width=0.4, color=col, yerr=[lo, hi], capsize=2, label=v)
        ax.set_yscale("log")
        ax.set_ylabel(f"{unit} [s] (log)")
        ax.grid(True, axis="y", which="both", alpha=0.3)
        ax.legend()
    axs[0].set_title("E5b: cond vs spin barrier (grid), wall and CPU time")
    axs[1].set_xticks(range(len(groups)))
    axs[1].set_xticklabels(labels, fontsize=7)
    caption(fig, f"E5b: medians, whiskers = IQR; {nrange(list(e.cfg.values()))} ok runs per bar, R={e.reps}; "
                 f"iters differ between T<=P and T>P (see E5b.md); P={p}, C={c}")
    plots.append(save(fig, res, "E5b_bars.png"))
    # heat map of spin/cond wall ratio: rows = phase, cols = balance, one panel per T
    ts = sorted({g[0] for g in groups})
    fig, axs = plt.subplots(1, len(ts), figsize=(3.4 * len(ts), 3.2), squeeze=False)
    vals = [r.get("wall_ratio_spin_cond") for r in out if r.get("wall_ratio_spin_cond") is not None]
    vals = [v for v in vals if v and not math.isnan(v)]
    lim = max(abs(math.log10(v)) for v in vals) if vals else 1
    lim = max(lim, 0.1)
    norm = TwoSlopeNorm(vmin=-lim, vcenter=0, vmax=lim)
    im = None
    for ax, t in zip(axs[0], ts):
        grid = []
        for ph in ("short", "long"):
            line = []
            for imb in (1, 4):
                r = by.get(((t, ph, imb), "spin"))
                v = r.get("wall_ratio_spin_cond") if r else None
                line.append(v if v else math.nan)
            grid.append(line)
        im = ax.imshow([[math.log10(v) if v and not math.isnan(v) else math.nan for v in l] for l in grid],
                       cmap="RdBu_r", norm=norm)
        for i in range(2):
            for j in range(2):
                v = grid[i][j]
                ax.text(j, i, "–" if math.isnan(v) else f"{v:.3g}", ha="center", va="center", fontsize=9)
        ax.set_xticks([0, 1])
        ax.set_xticklabels(["balanced\n(imb=1)", "unbalanced\n(imb=4)"])
        ax.set_yticks([0, 1])
        ax.set_yticklabels(["short\n(N=128)", "long\n(N=1024)"] if t == ts[0] else ["", ""])
        ax.set_title(f"T={t}")
    if im is not None:
        cb = fig.colorbar(im, ax=axs[0].tolist(), shrink=0.8)
        cb.set_label("log10(spin wall / cond wall)  (<0: spin faster)")
    fig.suptitle("E5b: spin/cond wall-time ratio (medians)")
    caption(fig, f"E5b: ratio of medians, numbers in cells = ratio; {nrange(list(e.cfg.values()))} ok runs per "
                 f"config, R={e.reps}; P={p}, C={c}")
    plots.append(save(fig, res, "E5b_ratio_heatmap.png"))
    # cpu ratio heat map as a companion
    return plots


# ----------------------------------------------------------------------------------------------------
def analyze_demos(res, p, c):
    md = ["# Demonstrations (E1-race, E2 functional, E3)", ""]
    have = False
    rows = read_rows(os.path.join(res, "raw", "E1race.csv"))
    if rows:
        have = True
        md += ["## E1-race – intended data race (`counter --variant race`, N = 1e6 per thread)", "",
               "Not a timing experiment. lost = expected − actual.", "",
               "| T | runs | expected | lost min | lost median | lost max | lost/expected median | correct by chance |",
               "|---|---|---|---|---|---|---|---|"]
        by = {}
        for r in rows:
            by.setdefault(int(r["threads"]), []).append(r)
        for t in sorted(by):
            rs = by[t]
            lost = [int(r["lost"]) for r in rs if r.get("lost")]
            exp_ = int(rs[0]["expected"])
            md.append(f"| {t} | {len(rs)} | {exp_} | {min(lost)} | {st.median(lost):.0f} | {max(lost)} | "
                      f"{st.median(lost) / exp_:.3f} | {sum(1 for x in lost if x == 0)}/{len(lost)} |")
        md.append("")
    rows = read_rows(os.path.join(res, "raw", "E2.csv"))
    if rows:
        have = True
        func = [r for r in rows if r["config_id"].startswith("buffer|")]
        npass = sum(1 for r in func if r["rc"] == "0" and r.get("verdict") == "OK")
        md += ["## E2 – bounded buffer functional matrix", "",
               f"{npass}/{len(func)} configurations passed (exit 0, verdict OK). M = 10 000 items per producer.", "",
               "| C | P | K | jitter µs | expected | consumed | missing | dup | FIFO viol. | early ends | put after close | "
               "wall s | rc | verdict |", "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
        for r in func:
            md.append(f"| {r['C']} | {r['P']} | {r['K']} | {r['jitter']} | {r['expected']} | {r['consumed']} | "
                      f"{r['missing']} | {r['duplicates']} | {r['fifo_violations']} | {r['early_ends']} | "
                      f"{r['put_after_close']} | {r['wall']} | {r['rc']} | {r.get('verdict', '')} |")
        tp = [r for r in rows if r["config_id"].startswith("buffer-tp|")]
        if tp:
            md += ["", "Throughput (items/s = P·M / wall):", "", "| C | P | K | runs | items/s median |", "|---|---|---|---|---|"]
            g = {}
            for r in tp:
                g.setdefault((int(r["C"]), int(r["P"]), int(r["K"])), []).append(int(r["expected"]) / fnum(r["wall"]))
            for k, v in sorted(g.items()):
                md.append(f"| {k[0]} | {k[1]} | {k[2]} | {len(v)} | {fmt(st.median(v))} |")
        md.append("")
    rows = read_rows(os.path.join(res, "raw", "E3.csv"))
    if rows:
        have = True
        a = [r for r in rows if r["config_id"].startswith("E3a|") or r["config_id"].startswith("E3c|")]
        if a:
            md += ["## E3a/E3c – bank invariants (A=16, B=1000, X=1e5, M=500, ordered, seed 1 in every run)", "",
                   "Identical proposal lists in every run; differences come only from the interleaving.", "",
                   "| run kind | T | runs | all OK | sum == A·B | min balance ≥ 0 | lowest ever min | ok+rejected == T·X | "
                   "ok count min / median / max | distinct ok counts | snapshots (audit) | bad snapshots |",
                   "|---|---|---|---|---|---|---|---|---|---|---|---|"]
            g = {}
            for r in a:
                kind = r["config_id"].split("|")[0]
                g.setdefault((kind, int(r["T"])), []).append(r)
            for (kind, t), rs in sorted(g.items()):
                oks = [int(r["ok"]) for r in rs]
                md.append(
                    f"| {kind} | {t} | {len(rs)} | {sum(r['rc'] == '0' and r.get('verdict') == 'OK' for r in rs)}/{len(rs)} | "
                    f"{sum(r['sum'] == r['expected'] for r in rs)}/{len(rs)} | "
                    f"{sum(int(r['min_balance']) >= 0 for r in rs)}/{len(rs)} | {min(int(r['lowest_ever']) for r in rs)} | "
                    f"{sum(int(r['ok']) + int(r['rejected']) == int(r['expected_proposals']) for r in rs)}/{len(rs)} | "
                    f"{min(oks)} / {st.median(oks):.0f} / {max(oks)} | {len(set(oks))} | "
                    f"{', '.join(r['snapshots'] for r in rs) if kind == 'E3c' else '–'} | "
                    f"{sum(int(r['bad_snapshots']) for r in rs) if kind == 'E3c' else '–'} |")
            md.append("")
        bb = [r for r in rows if r["config_id"].startswith("E3b|")]
        if bb:
            md += ["## E3b – reproducibility of the proposals (`--dump-proposals 0`, X=1e5)", "",
                   "| run | lines | sha256 (first 16 hex) | rc |", "|---|---|---|---|"]
            for r in bb:
                md.append(f"| {r['config_id'][4:]} | {r['lines']} | {r['sha256'][:16]} | {r['rc']} |")
            h = {r["config_id"][4:]: r["sha256"] for r in bb}
            same = h.get("seed1-T8-a") == h.get("seed1-T8-b")
            md += ["", f"Same seed twice: {'identical' if same else 'DIFFERENT'}; seed 1 with T=2 vs T=8: "
                       f"{'identical' if h.get('seed1-T2') == h.get('seed1-T8-a') else 'different'}; seed 2: "
                       f"{'identical (unexpected)' if h.get('seed2-T8') == h.get('seed1-T8-a') else 'different'}.", ""]
        d = [r for r in rows if r["config_id"].startswith("E3d|")]
        if d:
            logp = os.path.join(res, "logs", "E3d_deadlock_demo.log")
            txt = open(logp).read() if os.path.exists(logp) else ""
            md += ["## E3d/E3e – deadlock demo (`tests/deadlock_demo.sh`, A=2, T=2, X=1e6)", "",
                   f"Command: `{d[0]['cmd']}` (exit {d[0]['rc']}). Watchdog S = 5 s (detection only). The time to "
                   "deadlock is **not measured** (A3 review F5): the process time printed by the script includes "
                   "the watchdog and is therefore ≈ S; the deadlock itself happened at some point ≤ S after the start.", ""]
            for line in txt.splitlines():
                if line.startswith(("INFO naive", "PASS", "FAIL", "run ", "== summary")):
                    md.append(f"    {line}")
            btp = os.path.join(res, "logs", "E3d_deadlock_bt.txt")
            if os.path.exists(btp):
                bt = [l for l in open(btp).read().splitlines()
                      if re.search(r"^Thread |^#\d", l) and re.search(r"Thread|lock|bank_transfer|worker", l)]
                md += ["", "gdb `thread apply all bt` excerpt (full: `results/logs/E3d_deadlock_bt.txt`):", ""]
                md += [f"    {l}" for l in bt[:24]]
            md.append("")
    if have:
        open(os.path.join(res, "summary", "demos.md"), "w").write("\n".join(md) + "\n")
    return have


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--res", default=os.path.join(ROOT, "results"))
    args = ap.parse_args()
    res = os.path.abspath(args.res)
    os.makedirs(os.path.join(res, "summary"), exist_ok=True)
    p, c = env_pc(os.path.join(ROOT, "results")) if not os.path.exists(os.path.join(res, "env.txt")) else env_pc(res)
    if not HAVE_MPL:
        print("matplotlib not available: only tables are written (pip install matplotlib for plots)", file=sys.stderr)
    plots = []
    for f in (analyze_e1, analyze_e4a, analyze_e4b, analyze_e5a, analyze_e5b):
        plots += f(res, p, c)
    analyze_demos(res, p, c)
    for name in ("E1", "E4a", "E4b", "E5a", "E5b"):
        e = Exp(res, name)
        if e.rows:
            print(f"{name}: {len(e.cfg)} configs, {len(e.rows)} timed rows, dropped {len(e.bad)}", file=sys.stderr)
    for pl in plots:
        print(f"plot: {os.path.relpath(pl, ROOT)}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
