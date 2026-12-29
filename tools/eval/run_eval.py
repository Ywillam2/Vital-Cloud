"""离线对照实验：固定阈值 vs 个体化基线 vs +门控 vs +V_k vs +R_k，并做参数扫描。

用法（在 tools/eval 目录下）：
    python run_eval.py                                   # 24 人 × 21 天，种子 2026，标准场景
    python run_eval.py --scenario subclinical --seed 7   # 亚临床场景
    python run_eval.py --seed 7 --out results/seeds/standard_s7
结果写到 --out 目录（默认 results/）：
    main_table.md / sweep_*.md / episodes.csv / metrics.json
多种子终版：见 aggregate_seeds.py —— 把 results/seeds/*/metrics.json 汇总成「均值 ± 标准差」。
"""

from __future__ import annotations

import argparse
import csv
import dataclasses
import json
import os
import sys
import time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from algorithms import RuleConfig, run_variant  # noqa: E402
from simulate import FS, SCENARIOS, generate_cohort  # noqa: E402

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

HEADER = ["变体", "检出率(全部)", "检出率(轻度)", "检出率(中/重度)", "平均提前量",
          "早于临床时刻", "误报时段/人天", "富集倍数"]


def eval_variant(cohort, cfg: RuleConfig, name: str, caches=None):
    """跑一个变体，返回汇总指标（含每例 episode 的检出记录）。

    caches: 可选，与 cohort 等长的 list[dict]（每个患者一个缓存）。同一 cfg 下多个变体
            可以共用它，让基线只算一次（"base"/"v" 缓存键见 algorithms.run_variant）；
            换 cfg（参数扫描）时必须传新的空 dict 列表。
    """
    records = []            # (patient, severity, detected, lead_h)
    false_alerts = 0
    exposure_days = 0.0
    alert_starts_total = 0
    inwin_starts = 0
    window_days = 0.0
    window_days_list = []

    for i, p in enumerate(cohort):
        cache = caches[i] if caches is not None else {}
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
            window_days_list.append((s1 - s0) / 86400.0)

        for j in range(starts.size):
            if not used[j] and starts[j] >= WARMUP_SEC:
                false_alerts += 1
        total_days = p.n * FS / 86400.0
        in_event_days = sum(b - a for a, b in windows) / 86400.0
        exposure_days += max(0.0, total_days - WARMUP_SEC / 86400.0 - in_event_days)
        alert_starts_total += int(starts.size)
        inwin_starts += int(used.sum())
        window_days += in_event_days

    m = summarize(records, false_alerts, exposure_days, alert_starts_total)
    # 窗口内报警密度 / 窗口外报警密度（富集倍数）：>1 说明报警向事件窗口聚集，不是随机命中
    m["inwin_starts"] = inwin_starts
    m["window_days"] = window_days
    m["inwin_per_day"] = inwin_starts / window_days if window_days > 0 else float("nan")
    m["enrichment"] = (m["inwin_per_day"] / m["fa_per_day"]
                       if (window_days > 0 and m["fa_per_day"] > 0) else float("nan"))
    # 机会命中率：若窗口内报警密度与窗口外误报密度相同（λ = 误报时段/人天），
    # 一个窗口被随机命中的概率 = 1 − exp(−λ·W)，对各 episode 取平均
    if window_days_list and np.isfinite(m["fa_per_day"]):
        m["chance_det"] = float(np.mean([1.0 - np.exp(-m["fa_per_day"] * w) for w in window_days_list]))
    else:
        m["chance_det"] = float("nan")
    return m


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


def fmt_enrich(m):
    e = m.get("enrichment", float("nan"))
    return "—" if not np.isfinite(e) else f"{e:.1f}"


def main_line(name, m):
    return [
        f"`{name}` {LABEL.get(name, '')}",
        f"{m['det_all'] * 100:.1f}%",
        f"{m['det_mild'] * 100:.1f}%",
        f"{m['det_modsev'] * 100:.1f}%",
        f"{m['lead_mean']:+.1f} h" if np.isfinite(m["lead_mean"]) else "—",
        f"{m['early_share'] * 100:.0f}%",
        f"{m['fa_per_day']:.2f}",
        fmt_enrich(m),
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--patients", type=int, default=24)
    ap.add_argument("--days", type=int, default=21)
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--scenario", choices=list(SCENARIOS), default="standard")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "results"))
    ap.add_argument("--skip-sweeps", action="store_true", help="只跑主对照表，不跑参数扫描")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    t0 = time.time()
    cohort = generate_cohort(n_patients=args.patients, days=args.days, seed=args.seed,
                             scenario=args.scenario)
    ep_total = sum(len(p.episodes) for p in cohort)
    print(f"scenario={args.scenario}  cohort: {len(cohort)} patients × {args.days} days, "
          f"episodes={ep_total}  ({time.time() - t0:.1f}s)")

    cfg = RuleConfig()

    # ---------------- 主对照表（同一 cfg：各变体共用基线缓存） ----------------
    main_rows = []
    main_metrics = {}
    for name in VARIANTS:
        t1 = time.time()
        caches = [dict() for _ in cohort]
        m = eval_variant(cohort, cfg, name, caches)
        main_metrics[name] = m
        main_rows.append(main_line(name, m))
        print(f"  {name:<10} det={m['det_all']*100:5.1f}%  mild={m['det_mild']*100:5.1f}%  "
              f"modsev={m['det_modsev']*100:5.1f}%  lead={m['lead_mean']:+.1f}h  fa/day={m['fa_per_day']:.2f}  "
              f"enrich={fmt_enrich(m)}  ({time.time() - t1:.1f}s)")

    # 每例 episode 的真值表，便于复查
    with open(os.path.join(args.out, "episodes.csv"), "w", newline="", encoding="utf-8-sig") as f:
        w = csv.writer(f)
        w.writerow(["patient", "severity", "t_prodrome_h", "t_onset_h", "t_clin_h", "t_end_h"])
        for p in cohort:
            for e in p.episodes:
                w.writerow([p.pid, e.severity, f"{e.t_prodrome:.1f}", f"{e.t_onset:.1f}",
                            f"{e.t_clin:.1f}", f"{e.t_end:.1f}"])

    text = ["# 主对照表（离线仿真）", "",
            f"- 场景：`{args.scenario}`",
            f"- 队列：{args.patients} 名虚拟患者 × {args.days} 天，1 分钟采样，种子 {args.seed}",
            f"- episodes：{ep_total} 个",
            "- 误报 = 不在任何 episode 窗口内、且上线满 24 h 后的报警时段（相邻报警间隔 ≤10 分钟算一段）",
            "- 提前量 = t_clin − 首次报警时刻（正数 = 早于临床显著时刻）；只统计被检出的 episode",
            "- 富集倍数 = 窗口内报警密度 ÷ 窗口外误报密度；>1 表示报警向事件聚集（不是随机命中）", "",
            fmt_table(main_rows, HEADER), ""]
    with open(os.path.join(args.out, "main_table.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(text))
    print("main table written")

    metrics = {
        "scenario": args.scenario,
        "seed": args.seed,
        "patients": args.patients,
        "days": args.days,
        "episodes": ep_total,
        "n_mild": main_metrics["R0"]["n_mild"],
        "n_modsev": main_metrics["R0"]["n_modsev"],
        "main": main_metrics,
        "sweeps": {},
    }

    # ---------------- 参数扫描 ----------------
    if not args.skip_sweeps:
        sweeps = [
            ("kSigma", "kSigma 扫描（R1+G，个体化阈值 = 中心 ± kSigma×波动度）", "R1+G",
             "kSigma", [2.5, 3.0, 3.5]),
            ("K_joint", "联合风险阈值 K_joint 扫描（R1+G+D+V+R）", "R1+G+D+V+R",
             "K_joint", [1.5, 2.0, 2.5, 3.0]),
            ("gammaV", "波动度放大比阈值 gammaV 扫描（R1+G+D+V）", "R1+G+D+V",
             "gammaV", [1.2, 1.5, 1.8, 2.2]),
            ("windowHours", "基线窗口 windowHours 扫描（R1+G）", "R1+G",
             "windowHours", [168, 336, 360, 504]),
        ]
        for name, title, variant, field_name, values in sweeps:
            rows = []
            for val in values:
                c = dataclasses.replace(cfg, **{field_name: val})
                caches = [dict() for _ in cohort]
                m = eval_variant(cohort, c, variant, caches)
                metrics["sweeps"].setdefault(name, []).append(
                    {"label": f"{field_name}={val}", "field": field_name, "value": val,
                     "variant": variant, "title": title, "metrics": m})
                rows.append(main_line(f"{field_name}={val}", m))
                print(f"  {field_name}={val}: det={m['det_all']*100:.1f}% lead={m['lead_mean']:+.1f}h "
                      f"fa/day={m['fa_per_day']:.2f} enrich={fmt_enrich(m)}")
            text = [f"# {title}", "", f"变体：`{variant}`", "",
                    fmt_table(rows, HEADER), ""]
            with open(os.path.join(args.out, f"sweep_{name}.md"), "w", encoding="utf-8") as f:
                f.write("\n".join(text))

        # L-of-Q 扫描（R1+G+D+V+R）
        rows = []
        for (L, Q) in [(3, 3), (2, 3), (3, 4), (3, 5), (4, 5)]:
            c = dataclasses.replace(cfg, gate_L=L, gate_Q=Q)
            caches = [dict() for _ in cohort]
            m = eval_variant(cohort, c, "R1+G+D+V+R", caches)
            metrics["sweeps"].setdefault("LQ", []).append(
                {"label": f"L={L},Q={Q}", "field": "gateL/gateQ", "value": [L, Q],
                 "variant": "R1+G+D+V+R", "metrics": m})
            rows.append(main_line(f"L={L},Q={Q}", m))
            print(f"  L/Q={L}/{Q}: det={m['det_all']*100:.1f}% lead={m['lead_mean']:+.1f}h "
                  f"fa/day={m['fa_per_day']:.2f} enrich={fmt_enrich(m)}")
        with open(os.path.join(args.out, "sweep_LQ.md"), "w", encoding="utf-8") as f:
            f.write("\n".join(["# L-of-Q 门控扫描（R1+G+D+V+R）", "", fmt_table(rows, HEADER), ""]))

    with open(os.path.join(args.out, "metrics.json"), "w", encoding="utf-8") as f:
        json.dump(metrics, f, ensure_ascii=False, indent=1)

    print(f"done in {time.time() - t0:.1f}s -> {args.out}")


if __name__ == "__main__":
    main()
