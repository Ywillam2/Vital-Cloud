"""TOLIFE · Health Indices Dataset from Clinical Study A（Zenodo 23263785, CC BY 4.0）读取器。

数据集原始形态（解压后）：
    index/index/kits.csv                  86 台套件（= 86 位 COPD 患者）的起止日期
    index/index/exacerbations_all.csv     加重事件（Date, Kit-id, Type=Moderate/Severe）
    index/index/<国家>/<Kit-ID>/<指标>.csv  每人每指标一个文件，**每天一行**

本模块只做两件事：
  1. load_dataset()：把 SHRI / BRI / PEI 三个日级指标读成 {kit: {date: {metric: value}}}
  2. build_daily_records()：合并成“每天一条”的生理记录（hr / resp / spo2 三选一），
     字段名对齐 vital-cloud 的 VitalRecord（hr, spo2, resp），没有的指标就是 None。

【重要】TOLIFE 是**日级**索引，不是连续波形：
  - SHRI（sleeping heart rate index）→ hr_mean / hr_std ... 当 "hr"（夜间静息心率，中位 ~49 bpm）
  - BRI（breathing rate index）        → rf_mean / rf_std ... 当 "resp"（夜间呼吸率）
  - PEI（home spirometry）             → SpO2 / HR（肺功能仪上的血氧探头点测值）当 "spo2"
  - 数据集里没有体温；没有分钟级连续血氧；没有活动状态（SHRI/BRI 是睡眠期间，按静息处理）
"""

from __future__ import annotations

import csv
import os
from dataclasses import dataclass, field

# 我们系统里每个指标在 TOLIFE 里的来源列（列在 <指标>.csv 里）
SHRI_FILE, SHRI_COL = "SHRI.csv", "hr_mean"
SHRI_STD_COL = "hr_std"
BRI_FILE, BRI_COL = "BRI.csv", "rf_mean"
BRI_STD_COL = "rf_std"
PEI_FILE, PEI_SPO2_COL, PEI_HR_COL = "PEI.csv", "SpO2", "HR"

COUNTRY_DIR = {"GER": "GERMANY", "SPA": "SPAIN", "ITA": "ITALY"}


def find_index_root(path: str) -> str:
    """传进来的可能是 E:\\SourceCode\\index，也可能直接是 ...\\index\\index；找到含 kits.csv 的那层。"""
    for cand in (path, os.path.join(path, "index")):
        if os.path.exists(os.path.join(cand, "kits.csv")):
            return cand
    raise FileNotFoundError("找不到 kits.csv：请把 --data 指向 TOLIFE 解压目录（里面应有 index/kits.csv）")


def _kit_dir(root: str, kit: str) -> str:
    prefix = kit.split("-")[0]
    return os.path.join(root, COUNTRY_DIR.get(prefix, prefix), kit)


def _read_index(root: str, kit: str, filename: str, cols: dict) -> dict:
    """读一个 <指标>.csv：只保留 index_validity=1 且 data_validity=1 的行，返回 {date: {field: float}}。"""
    f = os.path.join(_kit_dir(root, kit), filename)
    out: dict = {}
    if not os.path.exists(f):
        return out
    with open(f, newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            if r.get("index_validity") != "1" or r.get("data_validity") != "1":
                continue
            day = r["Timestamp"][:10]
            rec = {}
            for field_name, col in cols.items():
                try:
                    v = float(r[col])
                except (KeyError, TypeError, ValueError):
                    v = 0.0
                if v > 0:
                    rec[field_name] = v
            out[day] = rec
    return out


def load_kits(root: str) -> dict:
    kits = {}
    with open(os.path.join(root, "kits.csv"), newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            kits[r["Kit-ID"]] = {
                "country": r["Country"], "patient_id": r["Patient-ID"],
                "first_day": r["first_day"], "last_day": r["last_day"],
                "n_days": int(r["n_days"]), "n_visits": int(r["n_visits"]),
                "n_exacerbations": int(r["n_exacerbations"]),
            }
    return kits


def load_exacerbations(root: str) -> list:
    """返回 [{kit, date, type}]；含少量 kits.csv 里没有的 Kit（原表就有，不做删除）。"""
    out = []
    with open(os.path.join(root, "exacerbations_all.csv"), newline="", encoding="utf-8") as fh:
        for r in csv.DictReader(fh):
            out.append({"kit": r["Kit-id"], "date": r["Date"], "type": r["Type"]})
    return out


def load_daily(root: str) -> dict:
    """{kit: {date: {hr, hr_std, resp, resp_std, spo2, hr_spot}}}，只放有有效值的天。"""
    out: dict = {}
    for kit in load_kits(root):
        days: dict = {}
        for day, rec in _read_index(root, kit, SHRI_FILE, {"hr": SHRI_COL, "hr_std": SHRI_STD_COL}).items():
            days.setdefault(day, {}).update(rec)
        for day, rec in _read_index(root, kit, BRI_FILE, {"resp": BRI_COL, "resp_std": BRI_STD_COL}).items():
            days.setdefault(day, {}).update(rec)
        for day, rec in _read_index(root, kit, PEI_FILE, {"spo2": PEI_SPO2_COL, "hr_spot": PEI_HR_COL}).items():
            days.setdefault(day, {}).update(rec)
        # 只保留至少有一个信号的日期；去掉只有 std / hr_spot 而没有主角的日期
        cleaned = {d: v for d, v in days.items() if any(k in v for k in ("hr", "resp", "spo2"))}
        if cleaned:
            out[kit] = cleaned
    return out


@dataclass
class DailyRecord:
    kit: str
    date: str          # YYYY-MM-DD
    hr: float = None       # 夜间静息心率（SHRI hr_mean）
    resp: float = None     # 夜间呼吸率（BRI rf_mean）
    spo2: float = None     # 肺功能仪血氧（PEI SpO2）


def build_daily_records(daily: dict) -> list:
    """把 {kit:{date:{...}}} 摊平成 DailyRecord 列表（每条至少有一个指标）。"""
    out = []
    for kit in sorted(daily):
        for day in sorted(daily[kit]):
            v = daily[kit][day]
            out.append(DailyRecord(kit=kit, date=day, hr=v.get("hr"), resp=v.get("resp"), spo2=v.get("spo2")))
    return out


if __name__ == "__main__":
    import sys
    root = find_index_root(sys.argv[1] if len(sys.argv) > 1 else ".")
    kits, ex, daily = load_kits(root), load_exacerbations(root), load_daily(root)
    recs = build_daily_records(daily)
    print(f"kits={len(kits)}  exacerbations={len(ex)}  kits-with-daily={len(daily)}  daily-records={len(recs)}")
