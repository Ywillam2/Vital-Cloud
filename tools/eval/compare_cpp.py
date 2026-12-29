"""把 C++ 引擎回放（cpp_replay 输出的 TSV）与 Python 离线镜像（R1+G+D+V+R）逐项对照。

用法（tools/eval 目录下）：
    python compare_cpp.py --tsv cpp_alerts.tsv            # 默认 24 人 × 21 天，种子 2026
    python compare_cpp.py --tsv cpp_alerts.tsv --out results/cpp_vs_python.md
"""

from __future__ import annotations

import argparse
import csv
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from algorithms import RuleConfig, cluster_alerts, final_config  # noqa: E402
from run_eval import eval_variant, summarize  # noqa: E402
from simulate import generate_cohort  # noqa: E402


def load_cpp_alerts(tsv_path):
    """读 cpp_replay 的 TSV → {patient: 报警时段首时间戳数组}（相邻 ≤10 分钟并成一段，与离线口径一致）。"""
    alerts = {}
    with open(tsv_path, encoding="utf-8") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            alerts.setdefault(row["patient"], []).append(int(row["ts"]))
    return {pid: cluster_alerts(np.array(v, dtype=np.int64)) for pid, v in alerts.items()}


def metrics_from_clusters(cohort, clusters, warmup_sec=24 * 3600):
    records = []
    false_alerts = 0
    exposure_days = 0.0
    alert_starts_total = 0
    for p in cohort:
        starts = clusters.get(p.pid, np.zeros(0, dtype=np.int64))
        windows = [(e.t_prodrome * 3600.0, e.t_end * 3600.0) for e in p.episodes]
        used = np.zeros(starts.size, dtype=bool)
        for e in p.episodes:
            s0, s1 = e.t_prodrome * 3600.0, e.t_end * 3600.0
            inwin = np.flatnonzero((starts >= s0) & (starts <= s1))
            if inwin.size:
                t_det = float(starts[inwin].min())
                used[inwin] = True
                records.append((p.pid, e.severity, True, (e.t_clin * 3600.0 - t_det) / 3600.0))
            else:
                records.append((p.pid, e.severity, False, None))
        for i in range(starts.size):
            if not used[i] and starts[i] >= warmup_sec:
                false_alerts += 1
        total_days = p.n * 60 / 86400.0
        in_event_days = sum(b - a for a, b in windows) / 86400.0
        exposure_days += max(0.0, total_days - warmup_sec / 86400.0 - in_event_days)
        alert_starts_total += int(starts.size)
    return summarize(records, false_alerts, exposure_days, alert_starts_total)


def fmt(name, py, cpp):
    return [
        name,
        f"{py:.1f}%" if isinstance(py, float) and py <= 1.0 else f"{py}",
        f"{cpp:.1f}%" if isinstance(cpp, float) and cpp <= 1.0 else f"{cpp}",
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tsv", default="cpp_alerts.tsv")
    ap.add_argument("--patients", type=int, default=24)
    ap.add_argument("--days", type=int, default=21)
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--variant", default="R1+G+D+V+R")
    ap.add_argument("--final-config", action="store_true",
                    help="Python 侧用 final_config()（§8 择优配置）对照，而不是基准 RuleConfig()")
    ap.add_argument("--out", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "results", "cpp_vs_python.md"))
    args = ap.parse_args()

    cohort = generate_cohort(n_patients=args.patients, days=args.days, seed=args.seed)
    cpp = metrics_from_clusters(cohort, load_cpp_alerts(args.tsv))
    py = eval_variant(cohort, final_config() if args.final_config else RuleConfig(), args.variant)
    cfg_label = "择优配置（final_config：kJoint 1.5 / gammaV 1.2 / gate 4-5）" if args.final_config \
        else "基准配置（RuleConfig 默认：kJoint 2.0 / gammaV 1.5 / gate 3-3）"

    rows = [
        ["检出率（全部）", f"{py['det_all']*100:.1f}%", f"{cpp['det_all']*100:.1f}%"],
        ["检出率（轻度）", f"{py['det_mild']*100:.1f}%", f"{cpp['det_mild']*100:.1f}%"],
        ["检出率（中/重度）", f"{py['det_modsev']*100:.1f}%", f"{cpp['det_modsev']*100:.1f}%"],
        ["平均提前量（h）", f"{py['lead_mean']:+.1f}", f"{cpp['lead_mean']:+.1f}"],
        ["早于临床时刻占比", f"{py['early_share']*100:.0f}%", f"{cpp['early_share']*100:.0f}%"],
        ["误报时段 / 人天", f"{py['fa_per_day']:.2f}", f"{cpp['fa_per_day']:.2f}"],
        ["误报时段总数", f"{py['false_total']}", f"{cpp['false_total']}"],
    ]
    header = ["指标", "Python 离线镜像", "C++ 引擎回放"]
    text = ["| " + " | ".join(header) + " |", "|---|---|---|"]
    for r in rows:
        text.append("| " + " | ".join(r) + " |")
    body = "\n".join(text)
    print(body)
    print(f"\n队列：{args.patients} 人 × {args.days} 天，种子 {args.seed}；对照的 Python 变体：{args.variant}")
    print("C++ 回放：真实 BaselineService::computeBaseline/computeVolatility + AlertEngine（stub DB）")

    with open(args.out, "w", encoding="utf-8") as f:
        f.write("# C++ 引擎回放 vs Python 离线镜像\n\n")
        f.write(f"- 队列：{args.patients} 名虚拟患者 × {args.days} 天，1 分钟采样，种子 {args.seed}\n")
        f.write(f"- 判定配置：{cfg_label}\n")
        f.write(f"- Python 变体：`{args.variant}`（`tools/eval/algorithms.py` 的离线镜像）\n")
        f.write("- C++ 回放：`tools/eval/cpp_replay/` —— 真实 `BaselineService::computeBaseline` / `computeVolatility` + `AlertEngine`（risk.enabled=true），数据库用 stub 收集事件\n\n")
        f.write(body + "\n")
    print("written ->", args.out)


if __name__ == "__main__":
    main()
