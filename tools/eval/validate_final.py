"""择优参数（FINAL_OVERRIDES）在 5 个种子上和基准配置做对照，写 results/final_chosen_config.md。

用法（在 tools/eval 目录下）：
    python validate_final.py                          # 选参用的 5 个种子（2026/7/42/101/314）
    python validate_final.py --seeds 111 222 333 --out results/final_chosen_config_holdout.md
                                                      # 留出种子（选参时没见过）复核

对每个场景（standard / subclinical）分别比较：
    基准配置  RuleConfig()       —— v0.7 初始参数（kJoint 2.0, gammaV 1.5, gate 3/3）
    择优配置  final_config()     —— kJoint 1.5, gammaV 1.2, gate 4/5
变体都取全量 `R1+G+D+V+R`（即 C++ 的 alert.risk.enabled=true 路径）。
"""

from __future__ import annotations

import argparse
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from algorithms import RuleConfig, final_config  # noqa: E402
from run_eval import eval_variant  # noqa: E402
from simulate import SCENARIOS, generate_cohort  # noqa: E402

VARIANT = "R1+G+D+V+R"
CONFIGS = [("基准配置", RuleConfig), ("择优配置", final_config)]
SCENARIOS_LIST = ["standard", "subclinical"]


def ms(vals):
    v = np.array(vals, dtype=float)
    sd = float(np.std(v, ddof=1)) if v.size > 1 else 0.0
    return float(np.mean(v)), sd


def fmt_pct(vals):
    m, s = ms(vals)
    return f"{m * 100:.1f} ± {s * 100:.1f}%"


def fmt_h(vals):
    m, s = ms(vals)
    return f"{m:+.1f} ± {s:.1f} h"


def fmt_f(vals, nd=2):
    m, s = ms(vals)
    return f"{m:.{nd}f} ± {s:.{nd}f}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--seeds", type=int, nargs="+", default=[2026, 7, 42, 101, 314])
    ap.add_argument("--out", default="results/final_chosen_config.md")
    args = ap.parse_args()

    rows = []
    for sc in SCENARIOS_LIST:
        per = {name: [] for name, _ in CONFIGS}
        for seed in args.seeds:
            cohort = generate_cohort(24, 21, seed, scenario=sc)
            for name, maker in CONFIGS:
                cfg = maker()
                m = eval_variant(cohort, cfg, VARIANT, [dict() for _ in cohort])
                per[name].append(m)
                print(f"  {sc:<11} seed {seed:4d} {name}: det={m['det_all'] * 100:5.1f}% "
                      f"mild={m['det_mild'] * 100:5.1f}% lead={m['lead_mean']:+5.1f}h fa={m['fa_per_day']:.2f}")
        for name, _ in CONFIGS:
            d = per[name]
            rows.append([
                sc, name,
                fmt_pct([x["det_all"] for x in d]),
                fmt_pct([x["det_mild"] for x in d]),
                fmt_h([x["lead_mean"] for x in d]),
                fmt_pct([x["early_share"] for x in d]),
                fmt_f([x["fa_per_day"] for x in d], 2),
                f"{np.mean([x['chance_det'] for x in d]) * 100:.0f}%",
            ])

    lines = [
        "# 择优参数 vs 基准配置（全量 `R1+G+D+V+R`）", "",
        f"- 种子：{', '.join(str(s) for s in args.seeds)}（每个种子 24 人 × 21 天，1 分钟采样）",
        "- 基准配置 = v0.7 初始参数：kSingle 3.0、kJoint 2.0、gammaV 1.5、kMild 1.0、gateL/gateQ 3/3",
        "- 择优配置 = 基准配置改 4 个：**kJoint 1.5、gammaV 1.2、gateL 4、gateQ 5**（其余不变）",
        "- 均值 ± 标准差（跨种子）", "",
        "| 场景 | 配置 | 检出率(全部) | 检出率(轻度) | 平均提前量 | 早于临床时刻 | 误报时段/人天 | 机会命中率 |",
        "|---|---|---|---|---|---|---|---|",
    ]
    for r in rows:
        lines.append("| " + " | ".join(r) + " |")
    lines.append("")

    with open(args.out, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("wrote", args.out)


if __name__ == "__main__":
    main()
