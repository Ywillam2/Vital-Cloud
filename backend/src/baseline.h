#pragma once

#include <QString>

// 某设备某指标的个体化基线（对应 device_baseline 一行，也是内存缓存里的值）
struct Baseline {
    QString deviceId;
    QString metric;          // hr / spo2 / resp / temp
    int sampleCount = 0;     // 参与计算的样本数
    double center = 0.0;     // 基线中心（EWMA，指数加权移动平均）
    double spread = 0.0;     // 波动度（1.4826 × MAD，带下限）
    double lowLimit = 0.0;   // 动态阈值下限
    double highLimit = 0.0;  // 动态阈值上限
    double weight = 0.0;     // 个体化权重 0~1：样本数/minSamples；1=完全个体化，0=纯人群参考
    bool personalized = false;   // true=已启用个体化阈值（weight 到 1）；false=仍在从人群先验向个人基线加权过渡
    qint64 windowStartTs = 0;
    qint64 windowEndTs = 0;
    bool valid = false;      // 内存缓存里是否有这一条（false 时预警引擎用人群通用阈值兜底）

    // —— v0.7 波动度（V_k，给联合判定用；risk.enabled=false 时不计算，保持 1.0）——
    double volShort = 1.0;   // 短窗（vShortHours）每小时标准差的均方根
    double volLong = 1.0;    // 长窗（vLongHours）每小时标准差的均方根
    double volRatio = 1.0;   // V_k = volShort / volLong（不足样本时为 1，中性）
};
