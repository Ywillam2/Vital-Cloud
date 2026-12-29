"""离线评估用的判定规则（Python 版）。

把现有 C++ 后端的判定逻辑（v0.4：EWMA 中心 + 1.4826×MAD 波动度 + 冷启动加权 + 连续确认）
按同样的参数在 Python 里复刻一遍，再往上面叠加《数学公式.md》里还没实现的三块：
  - 静息门控（activity=walk 的样本不参与基线计算与判定）
  - 波动度早期失稳 V_k（短窗 / 长窗 MAD 之比）
  - 方向感知单侧 Z 分数 + 多参数联合风险得分 R_k + 三条件 A_k + L-of-Q 门控

注意：这是"离线镜像"，不是去测 C++ 二进制的输出；两者参数一致、公式一致，
但 C++ 是 30 秒刷新一次基线、这里是每小时刷新一次。论文里要写成"离线仿真"。
"""

from __future__ import annotations

from dataclasses import dataclass, field, replace

import numpy as np

from simulate import FS, METRICS

B = 1.4826
HOUR = 3600


@dataclass
class RuleConfig:
    # —— 与 backend/config.json 的 alert 段一致（基准配置 = v0.7 初始参数）——
    kSigma: float = 3.0
    windowHours: int = 360
    minSamples: int = 20
    maxSamples: int = 5000
    ewmaAlpha: float = 0.0
    minSpread: dict = field(default_factory=lambda: {"hr": 3.0, "spo2": 0.8, "resp": 1.0, "temp": 0.15})
    population: dict = field(default_factory=lambda: {
        "hr": (50.0, 110.0), "spo2": (90.0, 100.0), "resp": (8.0, 30.0), "temp": (35.5, 37.5)})
    hard: dict = field(default_factory=lambda: {
        "hr": (20.0, 250.0), "spo2": (50.0, 100.0), "resp": (4.0, 60.0), "temp": (30.0, 43.0)})
    # —— 文档（数学公式.md §4–§5）里新增的参数 ——
    K_single: float = 3.0          # 单指标 Z > K_single
    K_joint: float = 2.0           # 联合风险 R_k > K_joint
    K_mild: float = 1.0            # 波动失稳时要求的轻度偏离 Z > K_mild
    gammaV: float = 1.5            # 波动度放大比阈值 V_k > gammaV
    eta: float = 0.5               # R_k 里波动失稳项的权重 η
    weights: dict = field(default_factory=lambda: {"spo2": 0.45, "hr": 0.25, "resp": 0.15, "temp": 0.15})
    core: tuple = ("spo2", "hr")   # 早期失稳只看核心呼吸/循环指标
    vShortHours: float = 12.0      # 短窗（波动度）
    vLongHours: float = 168.0      # 长窗（波动度），7 天
    sigmaMin: dict = field(default_factory=lambda: {"spo2": 0.5, "hr": 2.0, "resp": 1.0, "temp": 0.1})
    spo2_red: float = 88.0         # 绝对红线：静息 SpO2 < 88%
    temp_red: float = 38.5         # 绝对红线：Temp ≥ 38.5℃
    cooldownSec: int = 300
    gate_L: int = 3                # L-of-Q 门控：最近 Q 个有效样本里 ≥L 个异常
    gate_Q: int = 3


# 择优后的最终参数（docs/experiment-report.md 终版 §8 / tools/eval/validate_final.py）：
# 在基准配置（RuleConfig 默认值 = v0.7 初始参数）上只覆盖这 4 个，
# 同步写进了 backend/config.example.json、本机 backend/config.json 和 appconfig.h 的默认值。
FINAL_OVERRIDES = dict(K_joint=1.5, gammaV=1.2, gate_L=4, gate_Q=5)


def final_config() -> RuleConfig:
    """择优后的最终配置（基准配置 + FINAL_OVERRIDES）。"""
    return replace(RuleConfig(), **FINAL_OVERRIDES)


# ---------------------------------------------------------------------------
# 基础工具
# ---------------------------------------------------------------------------

def _mad_sigma(v: np.ndarray) -> float:
    """1.4826 × MAD（对中位数）。v 为空返回 0。"""
    if v.size == 0:
        return 0.0
    med = np.median(v)
    return float(B * np.median(np.abs(v - med)))


def _ewma(values: np.ndarray, alpha: float) -> float:
    s = float(values[0])
    for x in values[1:]:
        s = alpha * float(x) + (1.0 - alpha) * s
    return s


def _valid_mask(patient, gate: bool) -> np.ndarray:
    """可用样本：不是缺失（NaN），且启用门控时不是活动段（activity=walk）。"""
    ok = np.isfinite(patient.values["spo2"])
    if gate:
        ok &= ~patient.walk
    return ok


def _hour_index(n_samples: int) -> np.ndarray:
    return np.minimum(np.arange(n_samples) // (HOUR // FS), (n_samples // (HOUR // FS)) - 1)


# ---------------------------------------------------------------------------
# 1) 个体化基线（镜像 BaselineService::computeBaseline，v0.4）
# ---------------------------------------------------------------------------

def compute_baselines(patient, cfg: RuleConfig, gate: bool = False):
    """返回 dict: metric -> dict(center, spread, low, high, weight, personalized, n)，
    每个字段都是长度 H 的小时数组（该小时内的样本用这个基线）。"""
    T = patient.n
    H = T // (HOUR // FS)
    ok = _valid_mask(patient, gate)
    hidx = _hour_index(T)
    out = {m: {k: np.zeros(H) for k in ("center", "spread", "low", "high", "weight", "n")} for m in METRICS}
    pers = {m: np.zeros(H, dtype=bool) for m in METRICS}

    for m in METRICS:
        v = patient.values[m].astype(float)
        valid_v = v[ok]
        valid_ts = patient.ts[ok]
        # 小时桶：每小时的有效样本均值（对应 vital_hourly.avg_value）
        sums = np.bincount(hidx[ok], weights=valid_v, minlength=H)
        cnts = np.bincount(hidx[ok], minlength=H)
        with np.errstate(invalid="ignore", divide="ignore"):
            bavg = np.where(cnts > 0, sums / np.maximum(cnts, 1), np.nan)

        pop_lo, pop_hi = cfg.population[m]
        pop_c = (pop_lo + pop_hi) / 2.0
        pop_s = max(0.0, (pop_hi - pop_lo) / (2.0 * cfg.kSigma))
        hard_lo, hard_hi = cfg.hard[m]
        floor = cfg.minSpread[m]

        for h in range(H):
            now = h * HOUR
            ws = now - cfg.windowHours * HOUR
            # ① 优先用小时桶（窗口内、已完成的小时）
            b0 = max(0, int(np.ceil(ws / HOUR)))
            if h > b0:
                bucket_vals = bavg[b0:h]
                bucket_vals = bucket_vals[np.isfinite(bucket_vals)]
            else:
                bucket_vals = np.empty(0)
            if bucket_vals.size >= cfg.minSamples:
                vals = bucket_vals
            else:
                # ② 桶不够：退回窗口内最近的原始样本（最多 maxSamples 条）
                i0 = int(np.searchsorted(valid_ts, ws, side="left"))
                i1 = int(np.searchsorted(valid_ts, now, side="left"))
                vals = valid_v[i0:i1]
                if vals.size > cfg.maxSamples:
                    vals = vals[-cfg.maxSamples:]

            n = int(vals.size)
            if n == 0:
                out[m]["center"][h] = pop_c
                out[m]["spread"][h] = pop_s
                out[m]["low"][h] = pop_lo
                out[m]["high"][h] = pop_hi
                out[m]["weight"][h] = 0.0
                out[m]["n"][h] = 0
                continue

            alpha = cfg.ewmaAlpha if cfg.ewmaAlpha > 0 else 2.0 / (n + 1.0)
            ewma = _ewma(vals, alpha)
            spread_ind = max(_mad_sigma(vals), floor)
            weight = min(1.0, n / float(cfg.minSamples))
            center = weight * ewma + (1.0 - weight) * pop_c
            spread = weight * spread_ind + (1.0 - weight) * pop_s
            out[m]["center"][h] = center
            out[m]["spread"][h] = spread
            out[m]["low"][h] = max(hard_lo, center - cfg.kSigma * spread)
            out[m]["high"][h] = min(hard_hi, center + cfg.kSigma * spread)
            out[m]["weight"][h] = weight
            out[m]["n"][h] = n
            pers[m][h] = n >= cfg.minSamples

    return {"metric": out, "personalized": pers}


def baseline_per_sample(base, patient):
    """把小时数组按样本展开成长度 T 的数组。"""
    hidx = _hour_index(patient.n)
    res = {}
    for m in METRICS:
        res[m] = {k: np.asarray(base["metric"][m][k])[hidx] for k in ("center", "spread", "low", "high")}
    return res


# ---------------------------------------------------------------------------
# 2) 波动度：短窗 / 长窗 MAD 之比 V_k（数学公式.md §4）
# ---------------------------------------------------------------------------

def compute_volatility(patient, cfg: RuleConfig, gate: bool = True):
    """返回 dict: metric -> 长度 H 的小时数组 V_k(h)（该小时内的样本用这个值）。

    文档（数学公式.md §4）写的是"原始样本 MAD 的短窗 / 长窗之比"。仿真里 SpO2 是 1% 整数分辨率，
    直接把 MAD 套在原始样本上会在 0.5 / 1.0 之间跳变（量化误差），V_k 抖动得很厉害；这里改为
    **先按小时算样本标准差（带 sigmaMin 下限），再在短窗 / 长窗内对"每小时方差"求均值后开方**：
        sigma_short = sqrt(mean(sigma_h^2, 最近 vShortHours 小时))
        sigma_long  = sqrt(mean(sigma_h^2, 最近 vLongHours  小时))
        V_k = sigma_short / sigma_long
    这是同一思想的工程化版本（日/小时级调度波动度），报告里要写明与原文公式的差别。
    不足样本的时刻 V=1（中性）。
    """
    T = patient.n
    H = T // (HOUR // FS)
    ok = _valid_mask(patient, gate)
    hidx = _hour_index(T)
    out = {}
    for m in METRICS:
        v = patient.values[m].astype(float)
        floor = cfg.sigmaMin[m]
        sig = np.full(H, np.nan)
        for h in range(H):
            x = v[ok & (hidx == h)]
            if x.size < 20:
                continue
            sig[h] = max(float(np.std(x)), floor)
        arr = np.ones(H)
        for h in range(H):
            s = sig[max(0, h - int(cfg.vShortHours)):h]
            l = sig[max(0, h - int(cfg.vLongHours)):h]
            s = s[np.isfinite(s)]
            l = l[np.isfinite(l)]
            if s.size >= 6 and l.size >= 48:
                arr[h] = float(np.sqrt(np.mean(s ** 2)) / np.sqrt(np.mean(l ** 2)))
        out[m] = arr
    return out


def volatility_per_sample(v_hourly, patient):
    hidx = _hour_index(patient.n)
    return {m: np.asarray(v_hourly[m])[hidx] for m in METRICS}


# ---------------------------------------------------------------------------
# 3) L-of-Q 持续门控
# ---------------------------------------------------------------------------

def gate_lofq(a_valid: np.ndarray, L: int, Q: int) -> np.ndarray:
    """a_valid: 只含有效样本的 0/1 数组。返回同样长度：最近 Q 个有效样本里 ≥L 个为 1。"""
    n = a_valid.size
    if n == 0:
        return np.zeros(0, dtype=bool)
    cs = np.concatenate(([0], np.cumsum(a_valid.astype(np.int64))))
    starts = np.maximum(0, np.arange(n) - Q + 1)
    cnt = cs[1:] - cs[starts]
    return cnt >= L


# ---------------------------------------------------------------------------
# 4) 各变体的告警时间
# ---------------------------------------------------------------------------

def alerts_threshold(patient, fit, valid, L: int = 3, Q: int = 3):
    """逐指标比上下限 + L-of-Q 门控（R0 / R1 用）。fit 为 baseline_per_sample 的结果。"""
    ts = patient.ts
    out = []
    for m in METRICS:
        v = patient.values[m]
        lo = fit[m]["low"]
        hi = fit[m]["high"]
        a = (v < lo) | (v > hi)          # NaN 比较为 False
        a_v = a[valid]
        fire = gate_lofq(a_v, L, Q)
        out.append(ts[valid][fire])
    return np.concatenate(out) if out else np.zeros(0, dtype=np.int64)


def z_scores(patient, fit, valid):
    """方向感知单侧 Z 分数：SpO2 取低侧，HR/Resp/Temp 取高侧。缺失样本置 0。"""
    Z = {}
    for m in METRICS:
        c = fit[m]["center"]
        s = np.maximum(fit[m]["spread"], 1e-9)
        x = patient.values[m].astype(float)
        if m == "spo2":
            z = (c - x) / s
        else:
            z = (x - c) / s
        z = np.maximum(0.0, z)
        Z[m] = np.nan_to_num(z, nan=0.0)
    return Z


def alerts_joint(patient, Z, V, cfg: RuleConfig, valid, use_v: bool, use_risk: bool,
                 L: int = 3, Q: int = 3):
    """多参数联合：A_k = ① 单指标严重越界 / 绝对红线  ② R_k > K_joint  ③ V_k 失稳且 Z 轻度偏离。"""
    cond1 = np.zeros(patient.n, dtype=bool)
    for m in METRICS:
        cond1 |= Z[m] > cfg.K_single
    cond1 |= patient.values["spo2"] < cfg.spo2_red
    cond1 |= patient.values["temp"] >= cfg.temp_red

    cond3 = np.zeros(patient.n, dtype=bool)
    if use_v:
        for m in cfg.core:
            cond3 |= (V[m] > cfg.gammaV) & (Z[m] > cfg.K_mild)

    cond2 = np.zeros(patient.n, dtype=bool)
    if use_risk:
        r = np.zeros(patient.n)
        for m in METRICS:
            r += cfg.weights[m] * Z[m]
            if use_v:
                r += cfg.eta * cfg.weights[m] * np.maximum(0.0, V[m] - 1.0)
        r = np.nan_to_num(r, nan=0.0)
        cond2 = r > cfg.K_joint

    a = cond1 | cond2 | (cond3 if use_v else False)
    a_v = a[valid]
    fire = gate_lofq(a_v, L, Q)
    return patient.ts[valid][fire]


def cluster_alerts(ts: np.ndarray, gap_sec: int = 600):
    """把告警时间按"相邻间隔 ≤ gap_sec"聚成报警时段，返回每个时段的首个时间戳。"""
    if ts.size == 0:
        return np.zeros(0, dtype=np.int64)
    ts = np.sort(ts)
    starts = [int(ts[0])]
    prev = int(ts[0])
    for t in ts[1:]:
        t = int(t)
        if t - prev > gap_sec:
            starts.append(t)
        prev = t
    return np.array(starts, dtype=np.int64)


# ---------------------------------------------------------------------------
# 5) 变体注册表：主对照表用
# ---------------------------------------------------------------------------

def run_variant(patient, name: str, cfg: RuleConfig, cache: dict):
    """对一个患者跑一个变体，返回聚好的报警时段（时间戳数组）。

    name 取值（+ 连接）：
      R0              固定人群阈值（+连续 3 次）—— 现在的"无个体化兜底"
      R0+G            固定人群阈值 + 静息门控
      R1              个体化基线 + 连续 3 次（镜像 v0.4 实现）
      R1+G            个体化基线 + 静息门控
      R1+G+D          再加方向感知单侧 Z 分数（只保留条件 ①：Z > K_single 或绝对红线）
      R1+G+D+V        再加波动度失稳 V_k（A_k = ① | ③）
      R1+G+D+R        再加多参数联合 R_k（A_k = ① | ②）
      R1+G+D+V+R      全量（A_k = ① | ② | ③）
    """
    parts = name.split("+")
    gate = "G" in parts
    use_v = "V" in parts
    use_risk = "R" in parts
    use_dir = "D" in parts
    valid = _valid_mask(patient, gate)

    if name.startswith("R0"):
        fit = {}
        for m in METRICS:
            lo, hi = cfg.population[m]
            fit[m] = {"low": np.full(patient.n, lo), "high": np.full(patient.n, hi),
                      "center": np.full(patient.n, (lo + hi) / 2), "spread": np.full(patient.n, 1e-9)}
        ts = alerts_threshold(patient, fit, valid, L=cfg.gate_L, Q=cfg.gate_Q)
        return cluster_alerts(ts)

    # R1 系列：先算基线（带不带门控），必要时算 V_k
    key = ("base", gate)
    if key not in cache:
        cache[key] = baseline_per_sample(compute_baselines(patient, cfg, gate=gate), patient)
    fit = cache[key]

    if not (use_dir or use_v or use_risk):
        ts = alerts_threshold(patient, fit, valid, L=cfg.gate_L, Q=cfg.gate_Q)
        return cluster_alerts(ts)

    V = None
    if use_v:
        vkey = ("v", gate)
        if vkey not in cache:
            cache[vkey] = volatility_per_sample(compute_volatility(patient, cfg, gate=gate), patient)
        V = cache[vkey]

    Z = z_scores(patient, fit, valid)
    ts = alerts_joint(patient, Z, V, cfg, valid, use_v=use_v, use_risk=use_risk,
                      L=cfg.gate_L, Q=cfg.gate_Q)
    return cluster_alerts(ts)
