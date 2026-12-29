"""把多个种子的 metrics.json 汇总成「均值 ± 标准差」的终版表格。

用法（在 tools/eval 目录下）：
    python aggregate_seeds.py --dir results/seeds --scenario standard --out results
    python aggregate_seeds.py --dir results/seeds --scenario subclinical --out results

要求 results/seeds/ 下每个子目录有一个 metrics.json（run_eval.py --out 写的）。
输出：
    results/final_main_<scenario>.md     主对照表（多种子 mean ± SD）
    results/final_sweeps_<scenario>.md   参数扫描（多种子 mean ± SD）
"""

from __future__ import annotations

import argparse
import glob
import json
import math
import os
import sys

import numpy as np

HEADER = ["变体", "检出率(全部)", "检出率(轻度)", "检出率(中/重度)", "平均提前量",
          "早于临床时刻", "误报时段/人天", "富集倍数", "机会命中率"]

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


def ms(vals):
    """mean, sd(ddof=1) —— 忽略 NaN/None/非有限值。"""
    v = np.array([x for x in vals if x is not None and isinstance(x, (int, float)) and math.isfinite(x)],
                 dtype=float)
    if v.size == 0:
        return float("nan"), float("nan")
    sd = float(np.std(v, ddof=1)) if v.size > 1 else 0.0
    return float(np.mean(v)), sd


def f_pct(d, key):
    m, s = ms([x.get(key) for x in d])
    if not math.isfinite(m):
        return "—"
    return f"{m * 100:.1f} ± {s * 100:.1f}%"


def f_lead(d, key="lead_mean"):
    m, s = ms([x.get(key) for x in d])
    if not math.isfinite(m):
        return "—"
    return f"{m:+.1f} ± {s:.1f} h"


def f_num(d, key, nd):
    m, s = ms([x.get(key) for x in d])
    if not math.isfinite(m):
        return "—"
    return f"{m:.{nd}f} ± {s:.{nd}f}"


def f_chance(d):
    m, s = ms([x.get("chance_det") for x in d])
    if not math.isfinite(m):
        return "—"
    return f"{m * 100:.0f}%"


def row_for(label, metrics_list):
    return [label,
            f_pct(metrics_list, "det_all"),
            f_pct(metrics_list, "det_mild"),
            f_pct(metrics_list, "det_modsev"),
            f_lead(metrics_list),
            f_pct(metrics_list, "early_share"),
            f_num(metrics_list, "fa_per_day", 2),
            f_num(metrics_list, "enrichment", 1),
            f_chance(metrics_list)]


def table(rows, header=HEADER):
    out = ["| " + " | ".join(header) + " |", "|" + "|".join(["---"] * len(header)) + "|"]
    for r in rows:
        out.append("| " + " | ".join(r) + " |")
    return "\n".join(out)


def load(dirname, scenario):
    runs = []
    for path in sorted(glob.glob(os.path.join(dirname, "*", "metrics.json"))):
        with open(path, encoding="utf-8") as f:
            m = json.load(f)
        if m.get("scenario") == scenario:
            runs.append(m)
    runs.sort(key=lambda x: x["seed"])
    return runs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default="results/seeds")
    ap.add_argument("--scenario", default="standard")
    ap.add_argument("--out", default="results")
    args = ap.parse_args()

    runs = load(args.dir, args.scenario)
    if not runs:
        print("没有找到 scenario=%s 的 metrics.json" % args.scenario)
        sys.exit(1)
    seeds = [r["seed"] for r in runs]
    ep = sum(r["episodes"] for r in runs)
    n = len(runs)
    print(f"scenario={args.scenario}: {n} 个种子 {seeds}，episodes 合计 {ep}")

    # ---------- 主对照表 ----------
    rows = []
    for name in VARIANTS:
        ms_list = [r["main"][name] for r in runs]
        rows.append(row_for(f"`{name}` {LABEL[name]}", ms_list))

    text = [
        f"# 主对照表 · `{args.scenario}` 场景（{n} 个种子：均值 ± 标准差）", "",
        f"- 队列：24 名虚拟患者 × 21 天 × {n} 个种子（{', '.join(str(s) for s in seeds)}），1 分钟采样",
        f"- episodes：每个种子 48 个，合计 {ep} 个",
        "- 误报 = 不在任何 episode 窗口内、且上线满 24 h 后的报警时段（相邻报警间隔 ≤10 分钟算一段）",
        "- 提前量 = t_clin − 首次报警时刻（正数 = 早于临床显著时刻）；只统计被检出的 episode",
        "- 富集倍数 = 窗口内报警密度 ÷ 窗口外误报密度（>1 表示报警向事件窗口聚集，不是随机命中）",
        "- 机会命中率 = 若窗口内报警密度与窗口外相同，一个窗口被随机命中的概率 1−exp(−λW) 的平均值",
        "",
        table(rows), "",
    ]
    os.makedirs(args.out, exist_ok=True)
    p_main = os.path.join(args.out, f"final_main_{args.scenario}.md")
    with open(p_main, "w", encoding="utf-8") as f:
        f.write("\n".join(text))
    print("wrote", p_main)

    # ---------- 参数扫描 ----------
    sweep_names = []
    for r in runs:
        for k in r.get("sweeps", {}):
            if k not in sweep_names:
                sweep_names.append(k)

    lines = [f"# 参数扫描 · `{args.scenario}` 场景（{n} 个种子：均值 ± 标准差）", ""]
    for sw in sweep_names:
        # 找这一组扫描在每个种子里对应的 label 序列（取第一个种子的顺序）
        labels, variants_sw, title = [], [], ""
        for item in runs[0]["sweeps"].get(sw, []):
            labels.append(item["label"])
            variants_sw.append(item.get("variant", ""))
            title = item.get("title", sw)
        variant = variants_sw[0] if variants_sw else ""
        lines.append(f"## {title}（变体 `{variant}`）")
        lines.append("")
        rows = []
        for lab in labels:
            per_seed = []
            for r in runs:
                for item in r["sweeps"].get(sw, []):
                    if item["label"] == lab:
                        per_seed.append(item["metrics"])
                        break
            rows.append(row_for(f"`{lab}`", per_seed))
        lines.append(table(rows))
        lines.append("")

    p_sw = os.path.join(args.out, f"final_sweeps_{args.scenario}.md")
    with open(p_sw, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("wrote", p_sw)


if __name__ == "__main__":
    main()
