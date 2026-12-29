"""离线评估用的虚拟患者队列仿真（1 分钟一条，带真值标签）。

不连 MQTT / 数据库 / C++ 后端，直接在内存里生成多条"带标准答案"的生理时序，
用来对比「固定人群阈值」与「个体化基线 + 波动度 + 多参数联合」等判定规则。

设计约定（论文里要如实写进"仿真假设"）：
  1. 每个虚拟患者有一个自己的稳定期基线（人群内个体差异），再加 1 分钟级测量噪声；
  2. 日常活动会出现持续 5~20 分钟的"活动段"（activity=walk，血氧↓/心率↑/呼吸↑）——
     用来模拟运动伪迹；另有少量单点离群读数（持续 1 分钟）；
  3. 急性加重（episode）分三档：
       轻度：三个指标都只偏离一点点，单个指标达不到各自的阈值（考多参数联合）
       中度 / 重度：单个指标也会越界
     时间形状：前驱期(prodrome, 波动度先升高、均值不动) → 爬坡(ramp) → 平台(plateau) → 恢复(recovery)；
  4. 随机缺失（掉线/没戴）以 NaN 表示（对应的行不存在）。

两个场景（`SCENARIOS`，generate_cohort(scenario=...)）：
  standard     主场景
  subclinical  亚临床场景：事件幅度 ×0.6、个体内噪声 ×0.5（用于检验 R_k / V_k 的检出增益）

真值标签（Episode）字段（单位：小时，相对仿真起点）：
  t_prodrome  前驱期开始（"最早可能被发现的时刻"）
  t_onset     均值开始下降的时刻（症状启动）
  t_clin      "临床显著"时刻：预期血氧较基线下降 ≥3 或 心率↑≥20 或 呼吸↑≥6 或 体温↑≥0.4 的最早时刻
  t_end       恢复结束（事件窗口结束）
  severity    "轻度" / "中度" / "重度"
"""

from __future__ import annotations

import copy
from dataclasses import dataclass, field

import numpy as np

METRICS = ("spo2", "hr", "resp", "temp")
FS = 60  # 采样间隔（秒）：1 分钟一条

# 各指标：人群均值 / 个体间标准差 / 截断范围 / 个体内测量标准差 / 传感器分辨率
POPULATION = {
    "spo2": dict(mu=94.0, sd_between=2.0, lo=88.5, hi=98.2, sd_within=0.70, res=1.0),
    "hr":   dict(mu=76.0, sd_between=9.0, lo=55.0, hi=96.0, sd_within=4.0, res=1.0),
    "resp": dict(mu=15.0, sd_between=2.5, lo=10.0, hi=21.0, sd_within=1.5, res=1.0),
    "temp": dict(mu=36.60, sd_between=0.28, lo=36.10, hi=37.20, sd_within=0.12, res=0.1),
}

# 急性加重三档：平台期相对基线的偏移量、爬坡时长、占比
SEVERITY = {
    "轻度": dict(targets={"spo2": -2.0, "hr": 8.0, "resp": 2.5, "temp": 0.30}, ramp_h=18.0, prob=0.35),
    "中度": dict(targets={"spo2": -4.5, "hr": 14.0, "resp": 4.5, "temp": 0.45}, ramp_h=12.0, prob=0.40),
    "重度": dict(targets={"spo2": -8.0, "hr": 26.0, "resp": 8.0, "temp": 0.90}, ramp_h=8.0, prob=0.25),
}

PRODROME_H = 24.0     # 前驱期（波动度先升高、均值不动）
PLATEAU_H = 36.0      # 平台期
RECOVERY_H = 24.0     # 恢复期

# 两个仿真场景（只改数据生成模型，不改判定规则）：
#   standard     主场景（上面 SEVERITY / POPULATION 的原值）
#   subclinical  亚临床场景：事件幅度 ×0.6（每个指标只是轻轻偏离，单指标 Z 够不到 3），
#                个体内噪声 ×0.5（否则 1 分钟采样下噪声本身就能把单指标 Z 顶过阈值）；
#                其余（时长、伪迹、缺失、前驱期噪声放大）与主场景相同。
# 目的：检验「多参数联合 R_k」「波动度失稳 V_k」在单指标阈值够不着的弱事件上有没有检出增益。
SCENARIOS = {
    "standard": dict(severity_scale=1.0, noise_scale=1.0),
    "subclinical": dict(severity_scale=0.6, noise_scale=0.5),
}


def scenario_defs(scenario: str):
    """返回该场景实际使用的 (SEVERITY, POPULATION) 深拷贝。"""
    if scenario not in SCENARIOS:
        raise ValueError(f"未知 scenario: {scenario}（可选 {', '.join(SCENARIOS)}）")
    s = SCENARIOS[scenario]
    sev = copy.deepcopy(SEVERITY)
    for d in sev.values():
        d["targets"] = {m: v * s["severity_scale"] for m, v in d["targets"].items()}
    pop = copy.deepcopy(POPULATION)
    for m in pop:
        pop[m]["sd_within"] *= s["noise_scale"]
    return sev, pop
# 前驱期 / 加重期 的噪声放大倍数（波动度升高；这里假设以 SpO2 为主：文献 Clarke 2016 观察到加重前 SpO2 残差下尾变长）
PRODROME_SD_FACTOR = {"spo2": 1.8, "hr": 1.0, "resp": 1.0, "temp": 1.0}

# "临床显著"的门槛（相对患者自己的基线，用于计算提前量 t_clin）
CLINICAL_RULES = {"spo2": -3.0, "hr": 20.0, "resp": 6.0, "temp": 0.4}

BURSTS_PER_DAY = 1.2       # 活动段（activity=walk）频率
POINT_ARTIFACTS_PER_DAY = 1.5   # 单点离群读数频率
GAP_EVENTS_PER_DAY = 0.4   # 整段掉线频率
RANDOM_MISSING_RATE = 0.01  # 单点随机缺失比例


@dataclass
class Episode:
    patient: str
    severity: str
    t_prodrome: float
    t_onset: float
    t_clin: float
    t_end: float
    targets: dict = field(default_factory=dict)


@dataclass
class Patient:
    pid: str
    mu: dict                        # 该患者稳定期基线（各指标）
    ts: np.ndarray                  # int64 秒，长度 T
    values: dict                    # metric -> float ndarray，缺失为 NaN
    walk: np.ndarray                # bool，True=活动段（activity=walk）
    episodes: list

    @property
    def n(self) -> int:
        return int(self.ts.size)


def _episode_profile(u: np.ndarray, ramp_h: float):
    """u: 相对 episode 前驱期开始的时刻（小时）。返回 (mean_progress, sd_multiplier)。"""
    P, R, Pl, Rec = PRODROME_H, ramp_h, PLATEAU_H, RECOVERY_H
    p = np.zeros_like(u)
    # 均值进度
    m_ramp = (u >= P) & (u < P + R)
    p[m_ramp] = (u[m_ramp] - P) / R
    m_plat = (u >= P + R) & (u < P + R + Pl)
    p[m_plat] = 1.0
    m_rec = (u >= P + R + Pl) & (u < P + R + Pl + Rec)
    p[m_rec] = 1.0 - (u[m_rec] - (P + R + Pl)) / Rec
    # 噪声放大：前驱期开始逐步升到 F，持续到平台期结束，恢复期内线性回到 1
    sd = np.ones_like(u)
    m_pre = (u >= 0) & (u < P)
    sd[m_pre] = u[m_pre] / P          # 0→1 线性爬升
    m_hi = (u >= P) & (u < P + R + Pl)
    sd[m_hi] = 1.0
    m_rec2 = (u >= P + R + Pl) & (u < P + R + Pl + Rec)
    sd[m_rec2] = 1.0 - (u[m_rec2] - (P + R + Pl)) / Rec
    sd = np.clip(sd, 0.0, 1.0)
    return p, sd


def _t_clin(onset_h: float, ramp_h: float, targets: dict) -> float:
    """临床显著时刻：预期偏移第一次达到 CLINICAL_RULES 的时刻。"""
    fracs = []
    for m, tgt in targets.items():
        rule = CLINICAL_RULES[m]
        if tgt <= 0:
            continue
        f = rule / tgt
        if 0 < f <= 1:
            fracs.append(f)
    if not fracs:
        return onset_h + ramp_h
    return onset_h + min(fracs) * ramp_h


def generate_cohort(n_patients: int = 24, days: int = 21, seed: int = 2026,
                    episodes_per_patient: int = 2, scenario: str = "standard"):
    """生成一个虚拟患者队列。返回 Patient 列表。scenario 见 SCENARIOS。"""
    rng = np.random.default_rng(seed)
    T = days * 1440
    ts = np.arange(T, dtype=np.int64) * FS
    hour_of_day = (ts // 3600) % 24

    sev_def, pop_def = scenario_defs(scenario)      # 本场景的 SEVERITY / POPULATION
    sev_names = list(sev_def.keys())
    sev_probs = np.array([sev_def[s]["prob"] for s in sev_names])
    sev_probs = sev_probs / sev_probs.sum()

    patients = []
    for i in range(n_patients):
        pid = f"v{i + 1:02d}"
        mu = {}
        for m, p in pop_def.items():
            mu[m] = float(np.clip(rng.normal(p["mu"], p["sd_between"]), p["lo"], p["hi"]))

        # ---- 1) 急性加重事件（先排事件，再叠加噪声，保证噪声使用统一的 sd 倍数） ----
        episodes = []
        # 可用时间范围：第 2.5 天 ~ 第 days-2.5 天；各事件按顺序排，间隔 24~72 小时
        span_lo, span_hi = 2.5 * 24, (days - 2.5) * 24
        plan = []
        for _ in range(episodes_per_patient):
            sev = str(rng.choice(sev_names, p=sev_probs))
            plan.append((sev, PRODROME_H + sev_def[sev]["ramp_h"] + PLATEAU_H + RECOVERY_H))
        gaps = [0.0] + [float(rng.uniform(24.0, 72.0)) for _ in range(len(plan) - 1)]
        total_need = sum(h for _, h in plan) + sum(gaps)
        cursor = float(rng.uniform(span_lo, max(span_lo, span_hi - total_need)))
        for (sev, dur_h), gap in zip(plan, gaps):
            cursor += gap
            start = cursor
            if start + dur_h > span_hi:
                break
            onset = start + PRODROME_H
            episodes.append(Episode(
                patient=pid, severity=sev,
                t_prodrome=start,
                t_onset=onset,
                t_clin=_t_clin(onset, sev_def[sev]["ramp_h"], sev_def[sev]["targets"]),
                t_end=start + dur_h,
                targets=dict(sev_def[sev]["targets"]),
            ))
            cursor = start + dur_h

        # ---- 2) 均值偏移 + 噪声放大倍数（按 1 分钟分辨率） ----
        t_hours = ts / 3600.0
        mean_shift = {m: np.zeros(T) for m in METRICS}
        sd_mult = {m: np.ones(T) for m in METRICS}
        for ep in episodes:
            u = t_hours - ep.t_prodrome
            act = (u >= 0) & (u < (ep.t_end - ep.t_prodrome))
            p, sd = _episode_profile(u[act], sev_def[ep.severity]["ramp_h"])
            for m in METRICS:
                mean_shift[m][act] += p * ep.targets[m]
                mixed = 1.0 + (PRODROME_SD_FACTOR[m] - 1.0) * sd
                # 多个事件不重叠；直接取 max 以防万一
                sd_mult[m][act] = np.maximum(sd_mult[m][act], mixed)

        # ---- 3) 噪声 + 昼夜节律 + 缓慢漂移 ----
        values = {}
        for m, p in pop_def.items():
            noise = rng.normal(0.0, 1.0, T) * p["sd_within"] * sd_mult[m]
            circadian = np.zeros(T)
            if m == "hr":
                circadian = 2.0 * np.sin(2 * np.pi * (hour_of_day - 6) / 24.0)
            elif m == "resp":
                circadian = 0.5 * np.sin(2 * np.pi * (hour_of_day - 5) / 24.0)
            values[m] = mu[m] + circadian + noise + mean_shift[m]

        # ---- 4) 运动伪迹：活动段（activity=walk，持续 5~20 分钟）----
        walk = np.zeros(T, dtype=bool)
        n_burst = rng.poisson(BURSTS_PER_DAY * days)
        for _ in range(n_burst):
            start = int(rng.integers(0, T))
            dur = int(rng.integers(5, 21))
            end = min(T, start + dur)
            walk[start:end] = True
            values["spo2"][start:end] -= rng.uniform(1.5, 4.0)
            values["hr"][start:end] += rng.uniform(12.0, 30.0)
            values["resp"][start:end] += rng.uniform(2.0, 6.0)
            values["temp"][start:end] += rng.uniform(0.0, 0.2)

        # ---- 5) 单点离群读数（测量抽风，持续 1 分钟）----
        n_point = rng.poisson(POINT_ARTIFACTS_PER_DAY * days)
        for _ in range(n_point):
            idx = int(rng.integers(0, T))
            m = METRICS[int(rng.integers(0, len(METRICS)))]
            if m == "spo2":
                values[m][idx] -= rng.uniform(4.0, 8.0)
            elif m == "hr":
                values[m][idx] += rng.uniform(20.0, 45.0)
            elif m == "resp":
                values[m][idx] += rng.uniform(5.0, 12.0)
            else:
                values[m][idx] += rng.uniform(0.4, 1.0)

        # ---- 6) 取整到传感器分辨率 + 合理范围 ----
        clip = {"spo2": (60.0, 100.0), "hr": (30.0, 200.0), "resp": (4.0, 50.0), "temp": (34.0, 42.0)}
        for m, p in pop_def.items():
            res = p["res"]
            values[m] = np.round(values[m] / res) * res
            values[m] = np.clip(values[m], *clip[m])

        # ---- 7) 缺失：随机 1% 单点缺失 + 整段掉线 ----
        missing = rng.random(T) < RANDOM_MISSING_RATE
        n_gap = rng.poisson(GAP_EVENTS_PER_DAY * days)
        for _ in range(n_gap):
            start = int(rng.integers(0, T))
            dur = int(rng.integers(10, 121))
            missing[start:min(T, start + dur)] = True
        for m in METRICS:
            values[m] = values[m].astype(float)
            values[m][missing] = np.nan

        patients.append(Patient(pid=pid, mu=mu, ts=ts, values=values, walk=walk, episodes=episodes))
    return patients


def export_csv(cohort, path: str):
    """把队列导出成 CSV（给 C++ 回放 harness 用）：只导有值的样本，缺失行跳过。

    列：patient, ts(秒，仿真起点=0), spo2, hr, resp, temp, activity
    """
    import csv

    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["patient", "ts", "spo2", "hr", "resp", "temp", "activity"])
        for p in cohort:
            for i in range(p.n):
                if not np.isfinite(p.values["spo2"][i]):
                    continue          # 缺失 = 数据库里没有这一行
                def cell(m):
                    v = float(p.values[m][i])
                    return f"{v:.1f}" if m == "temp" else str(int(round(v)))
                w.writerow([p.pid, int(p.ts[i]), cell("spo2"), cell("hr"), cell("resp"), cell("temp"),
                            "walk" if p.walk[i] else "still"])


if __name__ == "__main__":
    import argparse

    ap = argparse.ArgumentParser(description="虚拟患者队列仿真 / 导出 CSV")
    ap.add_argument("--patients", type=int, default=24)
    ap.add_argument("--days", type=int, default=21)
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--scenario", choices=list(SCENARIOS), default="standard")
    ap.add_argument("--export", default="", help="导出 CSV 的路径（给 C++ 回放 harness 用）")
    args = ap.parse_args()

    cohort = generate_cohort(n_patients=args.patients, days=args.days, seed=args.seed,
                             scenario=args.scenario)
    n_ep = sum(len(p.episodes) for p in cohort)
    print(f"scenario={args.scenario} patients={len(cohort)} days={args.days} "
          f"samples/patient={cohort[0].n} episodes={n_ep}")
    if args.export:
        export_csv(cohort, args.export)
        print("exported ->", args.export)
    for p in cohort[:3]:
        print(p.pid, {k: round(v, 2) for k, v in p.mu.items()},
              [(e.severity, round(e.t_onset, 1), round(e.t_clin - e.t_onset, 1)) for e in p.episodes])
