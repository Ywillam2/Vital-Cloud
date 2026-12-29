"""离线对照实验：固定阈值 vs 个体化基线 vs +门控 vs +V_k vs +R_k，并做参数扫描。

用法（在 tools/eval 目录下）：
    python run_eval.py                 # 默认 24 人 × 21 天，种子 2026
    python run_eval.py --patients 40 --days 28 --seed 7
结果写到 results/ 目录：
    main_table.md / sweep_*.md / episodes.csv
"""

from __future__ import annotations

import argparse
import csv
import dataclasses
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from algorithms import RuleConfig, run_variant  # noqa: E402
from simulate import FS, generate_cohort  # noqa: E402

VARIANTS = ["R0", "R0+G", "R1", "R1+G", "R1+G+D", "R1+G+D+V", "R1+G+D+R", "R1+G+D+V+R"]

LABEL = {
    "R0": "固定人群阈值",
    "R0+G": "固定人群阈值 + 静息门控",
    "R1": "个体化基线（镜像 v0.4）",
    "R1+G": "个体化基线 + 静息门控",
    "R1+G+D": "+ 方向感知单侧 Z（条件①）",
    "R1+G+D+V": "+ 波动度早期失稳 V_k（条件③）",
    "R1+G+D+R": "+ 多参数联合 R_k（条件②）",
    "R1+G+D+V+R": "全量（条件①②③）",
}

WARMUP_SEC = 24 * 3600   # 上线首个 24 h 算冷启动，不计入误报统计


def eval_variant(cohort, cfg: RuleConfig, name: str):
    """跑一个变体，返回汇总指标（含每例 episode 的检出记录）。"""
    records = []            # (patient, severity, detected, lead_h)
    false_alerts = 0
    exposure_days = 0.0
    alert_starts_total = 0

    for p in cohort:
        cache = {}
        starts = run_variant(p, name, cfg, cache)
        windows = [(e.t_prodrome * 3600.0, e.t_end * 3600.0) for e in p.episodes]
        used = np.zeros(starts.size, dtype=bool)

        for e in p.episodes:
            s0, s1 = e.t_prodrome * 3600.0, e.t_end * 3600.0
            inwin = np.flatnonzero((starts >= s0) & (starts <= s1))
            if inwin.size:
                t_det = float(starts[inwin].min())
                used[inwin] = True
                lead = (e.t_clin * 3600.0 - t_det) / 3600.0
                records.append((p.pid, e.severity, True, lead))
            else:
                records.append((p.pid, e.severity, False, None))

        for i in range(starts.size):
            if not used[i] and starts[i] >= WARMUP_SEC:
                false_alerts += 1
        total_days = p.n * FS / 86400.0
        in_event_days = sum(b - a for a, b in windows) / 86400.0
        exposure_days += max(0.0, total_days - WARMUP_SEC / 86400.0 - in_event_days)
        alert_starts_total += int(starts.size)

    return summarize(records, false_alerts, exposure_days, alert_starts_total)


def summarize(records, false_alerts, exposure_days, alert_starts_total):
    ep = len(records)
    det = sum(1 for r in records if r[2])
    mild = [r for r in records if r[1] == "轻度"]
    modsev = [r for r in records if r[1] != "轻度"]
    leads = [r[3] for r in records if r[2] and r[3] is not None]
    early = sum(1 for l in leads if l > 0)
    return {
        "episodes": ep,
        "det_all": det / ep if ep else 0.0,
        "det_mild": sum(1 for r in mild if r[2]) / len(mild) if mild else 0.0,
        "det_modsev": sum(1 for r in modsev if r[2]) / len(modsev) if modsev else 0.0,
        "n_mild": len(mild),
        "n_modsev": len(modsev),
        "lead_mean": float(np.mean(leads)) if leads else float("nan"),
        "lead_median": float(np.median(leads)) if leads else float("nan"),
        "early_share": early / len(leads) if leads else 0.0,
        "fa_per_day": false_alerts / exposure_days if exposure_days > 0 else float("nan"),
        "alerts_per_day": alert_starts_total / exposure_days if exposure_days > 0 else float("nan"),
        "false_total": false_alerts,
        "exposure_days": exposure_days,
    }


def fmt_table(rows, header):
    out = ["| " + " | ".join(header) + " |", "|" + "|".join(["---"] * len(header)) + "|"]
    for r in rows:
        out.append("| " + " | ".join(r) + " |")
    return "\n".join(out)


def main_line(name, m):
    return [
        f"`{name}` {LABEL.get(name, '')}",
        f"{m['det_all'] * 100:.1f}%",
        f"{m['det_mild'] * 100:.1f}%",
        f"{m['det_modsev'] * 100:.1f}%",
        f"{m['lead_mean']:+.1f} h" if np.isfinite(m["lead_mean"]) else "—",
        f"{m['early_share'] * 100:.0f}%",
        f"{m['fa_per_day']:.2f}",
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--patients", type=int, default=24)
    ap.add_argument("--days", type=int, default=21)
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "results"))
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    t0 = time.time()
    cohort = generate_cohort(n_patients=args.patients, days=args.days, seed=args.seed)
    print(f"cohort: {len(cohort)} patients × {args.days} days, "
          f"episodes={sum(len(p.episodes) for p in cohort)}  ({time.time() - t0:.1f}s)")

    cfg = RuleConfig()
    header = ["变体", "检出率(全部)", "检出率(轻度)", "检出率(中/重度)", "平均提前量", "早于临床时刻", "误报时段/人天"]

    # ---------------- 主对照表 ----------------
    main_rows = []
    for name in VARIANTS:
        t1 = time.time()
        m = eval_variant(cohort, cfg, name)
        main_rows.append(main_line(name, m))
        print(f"  {name:<10} det={m['det_all']*100:5.1f}%  mild={m['det_mild']*100:5.1f}%  "
              f"modsev={m['det_modsev']*100:5.1f}%  lead={m['lead_mean']:+.1f}h  fa/day={m['fa_per_day']:.2f}  "
              f"({time.time() - t1:.1f}s)")

    # 每例 episode 的真值表，便于复查
    with open(os.path.join(args.out, "episodes.csv"), "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["patient", "severity", "t_prodrome_h", "t_onset_h", "t_clin_h", "t_end_h"])
        for p in cohort:
            for e in p.episodes:
                w.writerow([p.pid, e.severity, f"{e.t_prodrome:.1f}", f"{e.t_onset:.1f}",
                            f"{e.t_clin:.1f}", f"{e.t_end:.1f}"])

    text = ["# 主对照表（离线仿真）", "",
            f"- 队列：{args.patients} 名虚拟患者 × {args.days} 天，1 分钟采样，种子 {args.seed}",
            f"- episodes：{sum(len(p.episodes) for p in cohort)} 个",
            "- 误报 = 不在任何 episode 窗口内、且上线满 24 h 后的报警时段（相邻报警间隔 ≤10 分钟算一段）",
            "- 提前量 = t_clin − 首次报警时刻（正数 = 早于临床显著时刻）；只统计被检出的 episode", "",
            fmt_table(main_rows, header), ""]
    with open(os.path.join(args.out, "main_table.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(text))
    print("main table written")

    # ---------------- 参数扫描 ----------------
    sweeps = [
        ("sweep_kSigma.md", "kSigma 扫描（R1+G，个体化阈值 = 中心 ± kSigma×波动度）", "R1+G",
         "kSigma", [2.5, 3.0, 3.5]),
        ("sweep_Kjoint.md", "联合风险阈值 K_joint 扫描（R1+G+D+V+R）", "R1+G+D+V+R",
         "K_joint", [1.5, 2.0, 2.5, 3.0]),
        ("sweep_gammaV.md", "波动度放大比阈值 gammaV 扫描（R1+G+D+V）", "R1+G+D+V",
         "gammaV", [1.2, 1.5, 1.8, 2.2]),
        ("sweep_window.md", "基线窗口 windowHours 扫描（R1+G）", "R1+G",
         "windowHours", [168, 336, 360, 504]),
    ]
    for fname, title, variant, field_name, values in sweeps:
        rows = []
        for val in values:
            c = dataclasses.replace(cfg, **{field_name: val})
            m = eval_variant(cohort, c, variant)
            rows.append(main_line(f"{field_name}={val}", m))
            print(f"  {field_name}={val}: det={m['det_all']*100:.1f}% lead={m['lead_mean']:+.1f}h fa/day={m['fa_per_day']:.2f}")
        text = [f"# {title}", "", f"变体：`{variant}`", "",
                fmt_table(rows, header), ""]
        with open(os.path.join(args.out, fname), "w", encoding="utf-8") as f:
            f.write("\n".join(text))

    # L-of-Q 扫描（R1+G+V+R）
    rows = []
    for (L, Q) in [(3, 3), (2, 3), (3, 4), (3, 5), (4, 5)]:
        c = dataclasses.replace(cfg, gate_L=L, gate_Q=Q)
        m = eval_variant(cohort, c, "R1+G+D+V+R")
        rows.append(main_line(f"L={L},Q={Q}", m))
        print(f"  L/Q={L}/{Q}: det={m['det_all']*100:.1f}% lead={m['lead_mean']:+.1f}h fa/day={m['fa_per_day']:.2f}")
    with open(os.path.join(args.out, "sweep_LQ.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(["# L-of-Q 门控扫描（R1+G+D+V+R）", "", fmt_table(rows, header), ""]))

    print(f"done in {time.time() - t0:.1f}s -> {args.out}")


if __name__ == "__main__":
    main()
