# tools/eval · 判定规则离线对照实验

> 用**带真值标签的仿真队列**对比各判定规则：
> 固定人群阈值 → 个体化基线 → 静息门控 → 方向感知单侧 Z → 波动度失稳 V_k → 多参数联合 R_k。
> 结果与假设写在 **`docs/experiment-report.md`（终版）**，本目录只有代码和数据生成脚本。

## 怎么跑

依赖：Python 3.8+ 和 numpy（`pip install numpy`）。在本目录下：

```
python run_eval.py                        # 24 人 × 21 天，种子 2026，标准场景，约 80 秒
python run_eval.py --patients 40 --days 28 --seed 7 --out results_seed7
python run_eval.py --scenario subclinical --seed 7 --out results/seeds/subclinical_s7
python run_eval.py --help                 # 看全部参数
```

## 终版（5 个种子、两个场景）怎么复现

`results/seeds/` 里存着每个种子的 `metrics.json`（run_eval.py 的输出）；汇总脚本只读它。

```
# 1) 每个种子跑一次（标准场景 + 亚临床场景，种子 2026 7 42 101 314）
python run_eval.py --seed 2026 --out results/seeds/standard_s2026
python run_eval.py --scenario subclinical --seed 2026 --out results/seeds/subclinical_s2026
# 2) 汇总成「均值 ± 标准差」表
python aggregate_seeds.py --dir results/seeds --scenario standard --out results
python aggregate_seeds.py --dir results/seeds --scenario subclinical --out results
# 3) 择优参数对照（§8）+ 留出种子复核
python validate_final.py
python validate_final.py --seeds 111 222 333 --out results/final_chosen_config_holdout.md
```

终版产物（`results/`）：

| 文件 | 内容 |
|---|---|
| `final_main_standard.md` | 标准场景主对照表（5 种子 均值 ± 标准差，含富集倍数 / 机会命中率） |
| `final_sweeps_standard.md` | 标准场景参数扫描（kSigma / K_joint / gammaV / windowHours / L-Q，5 种子） |
| `final_main_subclinical.md` | 亚临床场景主对照表（5 种子） |
| `final_sweeps_subclinical.md` | 亚临床场景参数扫描（5 种子） |
| `final_chosen_config.md` | 择优配置 vs 基准配置（5 个选参种子） |
| `final_chosen_config_holdout.md` | 择优配置 vs 基准配置（留出种子 111/222/333） |
| `seeds/<scenario>_s<seed>/metrics.json` | 每个种子的原始指标（汇总脚本的输入） |
| `v1_seed2026/` | 初版（单种子 2026）的旧结果表，留档；已被 `final_*` 取代 |
| `cpp_vs_python.md` | C++ 引擎回放 vs Python 镜像（基准配置，见 §9） |
| `cpp_vs_python_chosen.md` | C++ 引擎回放 vs Python 镜像（择优配置 final_config） |

单次 `run_eval.py --out <目录>` 会在该目录写：`main_table.md` / `sweep_*.md` / `episodes.csv` / `metrics.json`。

## 文件

| 文件 | 作用 |
|---|---|
| `simulate.py` | 虚拟患者队列仿真：人群先验 → 个体基线、测量噪声、活动段伪迹、单点离群、缺失、急性加重（前驱期→爬坡→平台→恢复）+ 真值标签；`--scenario standard|subclinical`（亚临床：事件 ×0.6、噪声 ×0.5）；`--export cohort.csv` 导出给 C++ 回放 |
| `algorithms.py` | 判定规则：`RuleConfig`（默认值 = v0.7 基准配置）、`FINAL_OVERRIDES`/`final_config()`（§8 择优配置）、基线/波动度计算、各变体告警、报警时段聚类 |
| `run_eval.py` | 跑主对照表 + 参数扫描，算指标、写 markdown / CSV / metrics.json（`--scenario`，`--skip-sweeps`） |
| `aggregate_seeds.py` | 把多个种子的 `metrics.json` 汇总成均值 ± 标准差（终版表） |
| `validate_final.py` | 择优配置 vs 基准配置对比（全量变体，两个场景，可指定种子） |
| `cpp_replay/` | **C++ 引擎回放 harness**：用真实 `BaselineService::computeBaseline / computeVolatility` + `AlertEngine`（v0.7，`risk.enabled=true`）回放同一份 `cohort.csv`，`DatabaseManager` 用 stub 收集事件（不连 MySQL/MQTT） |
| `compare_cpp.py` | 把 C++ 回放的 `cpp_alerts.tsv` 与 Python 离线镜像（`R1+G+D+V+R`）逐项对照，写 `results/cpp_vs_python.md` |

## C++ 引擎回放（v0.7 校验，对应 `docs/experiment-report.md` §9）

```
python simulate.py --export cohort.csv                  # 24 人 × 21 天，约 23 MB
# 编译 cpp_replay（见 cpp_replay/CMakeLists.txt，需要 Qt6 Core + Sql）
vital-replay --cohort cohort.csv --config <基准配置.json> --out cpp_alerts.tsv
python compare_cpp.py --tsv cpp_alerts.tsv              # → results/cpp_vs_python.md
# 择优配置：--config ../../backend/config.example.json，然后对比时加 --final-config
python compare_cpp.py --tsv cpp_alerts.tsv --final-config --out results/cpp_vs_python_chosen.md
```

- 回放是"引擎级"的：同一份 C++ 判定代码 + 小时级重算基线；**不是** MQTT→MySQL→HTTP 的端到端在线跑（那个在 Windows 本机按 README 的 v0.7 验收步骤做）。
- `compare_cpp.py` 默认参数（24 人 / 21 天 / seed 2026）要和导出 `cohort.csv` 时一致。
- 2026-12-29 的回放结果（seed 2026）：**基准配置**（kJoint 2.0 / gammaV 1.5 / gate 3-3）→ `results/cpp_vs_python.md`，检出率 / 提前量 / 误报与 Python 镜像逐项一致（100% / +10.6 h / 0.23 时段·人天，误报 67 对 67）；**择优配置**（§8，kJoint 1.5 / gammaV 1.2 / gate 4-5）→ `results/cpp_vs_python_chosen.md`（用 `compare_cpp.py --final-config` 对照 `final_config()`），同样逐项一致（100% / +13.7 h / 0.08 时段·人天，误报 22 对 22）。

## 变体名（`run_eval.py` 的 `VARIANTS`）

| 名字 | 含义 |
|---|---|
| `R0` | 固定人群阈值（config 的 population 区间）+ 连续 3 次越界 |
| `R0+G` | 同上 + 静息门控（`activity=walk` 的样本不参与判定） |
| `R1` | 个体化基线（镜像 v0.4：EWMA 中心 + 1.4826×MAD 波动度 + 冷启动加权 + 连续 3 次） |
| `R1+G` | 同上 + 静息门控 |
| `R1+G+D` | 再加方向感知单侧 Z 分数（文档 §5(1)）：SpO₂ 只看低侧，HR/Resp/Temp 只看高侧；条件①`Z>K_single` 或绝对红线 |
| `R1+G+D+V` | 再加条件③：核心指标 `V_k > gammaV` 且 `Z > K_mild` |
| `R1+G+D+R` | 再加条件②：联合风险得分 `R_k > K_joint`（形式一：加权 Z + η·加权(V−1)） |
| `R1+G+D+V+R` | 全量（条件①②③） |

## 指标口径（务必和论文一致）

- **报警时段**：把同一患者的告警时间按"相邻间隔 ≤10 分钟"合并成一段，段首为报警时刻。
- **检出**：报警时刻落在某个 episode 的 `[t_prodrome, t_end]` 内 → 该 episode 被检出。检出率分 全部 / 轻度 / 中重度。
- **提前量** = `t_clin − 首次报警时刻`（小时，正数 = 早于临床显著时刻）；只统计被检出的 episode。
  `t_clin` 是预期变化第一次达到"血氧较基线↓≥3、心率↑≥20、呼吸↑≥6、体温↑≥0.4"之一的时刻。
- **误报**：不在任何 episode 窗口内、且上线满 24 h 之后的报警时段；除以"暴露人天"（总时长 − 首个 24 h − 事件窗口时长）。
- 上线第一个 24 h（冷启动）不计入误报。
- **富集倍数**（终版新增）= 窗口内报警时段密度 ÷ 窗口外误报密度；=1 说明报警与事件无关。
- **机会命中率**（终版新增）= 若窗口内报警密度与窗口外相同，一个窗口被随机命中的概率 `1−exp(−λW)` 的平均。
  读表顺序：**先看误报，再看富集倍数**，最后才看检出率——高误报变体的"检出 100%"可能只是随机命中。

## 读代码要注意的 4 个点

1. **这是离线镜像，不是测 C++ 二进制**：`algorithms.py` 的 `compute_baselines` 和 `BaselineService::computeBaseline` 用同一套公式和参数，但这里每小时刷新一次基线（C++ 是 30 秒），小时桶、原始样本回退、冷启动权重、波动度下限都和 `backend/src/baselineservice.cpp` 对齐。
2. **V_k 的估计方式与文档原文不同**：`数学公式.md` 写的是"原始样本 MAD 的短窗/长窗之比"；SpO₂ 是 1% 整数分辨率，直接把 MAD 套在原始样本上会在 0.5 / 1.0 之间跳变、V_k 抖得很厉害，所以这里改成**先按小时算标准差，再在短窗/长窗内对每小时方差求均值后开方**。详见 `algorithms.compute_volatility` 的注释与实验报告"局限"。
3. **仿真假设全在 `simulate.py` 顶部常量和 docstring 里**：人群先验、噪声、伪迹频率、三档加重的偏移量、前驱期 24 h 波动度放大（只对 SpO₂ 放大 1.8 倍）、缺失率等。改这些数字再跑，就得到另一组结果——论文里要么固定并写明，要么做敏感性分析。
4. **基准配置 vs 择优配置**：`RuleConfig()` 默认值 = v0.7 基准配置（§5/§6 主表用的）；`final_config()` = 基准 + `FINAL_OVERRIDES`（kJoint 1.5、gammaV 1.2、gate 4/5），和 `backend/config.json` 里的现值一致。
