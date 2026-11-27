// ============================================================
// energy_vad.h - 能量阈值 VAD（自适应结束阈值 + 最长录音兜底）
// ============================================================
//
// 工作逻辑：
//
//   VAD_IDLE
//      │
//      │ RMS >= startThreshold
//      │ 持续 >= minVoiceMs
//      ▼
//   VAD_SPEAK
//      │
//      │ RMS < endThreshold
//      │ 持续 >= silenceMs          → VAD_END (reason=silence)
//      │ 或 SPEAK 持续 >= MAX_RECORD_MS → VAD_END (reason=maxlen)
//      ▼
//   VAD_END
//
// 特点：
//   1. 启动和结束使用不同阈值，避免噪声导致 VAD 抖动。
//   2. 必须连续超过启动阈值一段时间，避免瞬时噪声触发。
//   3. RMS 使用 AC RMS，自动去除每个窗口的 DC 分量。
//   4. 结束阈值自适应噪声底（OP-4D.8B 起）：
//        endThreshold = max(DEFAULT_END_FLOOR, noiseFloor * K_END)
//      不再使用"启动阈值 × 0.6"的硬耦合。
//   5. 最长录音兜底（OP-4D.8B 起）：单次录音超过 MAX_RECORD_MS
//      强制结束，保证任何场景下会话都不会无限延长。
// ============================================================

#ifndef ENERGY_VAD_H
#define ENERGY_VAD_H

#include <Arduino.h>

// ------------------------------------------------------------
// OP-4D.8B 自适应结束阈值 / 最长录音常量
//
// DEFAULT_END_FLOOR : 结束阈值下限，防止极安静环境下结束阈值过低
//                     （过低会让底噪长期高于阈值，句尾永远无法结束）
// K_END             : 结束阈值 = 噪声底 × K_END（默认 2.0）
// MAX_RECORD_MS     : 单次录音最长时长，超过强制 VAD_END
// ------------------------------------------------------------
static const uint32_t DEFAULT_END_FLOOR = 150;
static const float    K_END             = 2.0f;
static const uint32_t MAX_RECORD_MS     = 15000;

static const uint32_t VAD_STAT_WINDOW_MS = 30000;

// 噪声底跟踪一阶系数（按每块 ≤512 样本 ≈ 32 ms 计）
//   下降：floor -= (floor - rms) / NOISE_DOWN_DIV  → τ ≈ 8 块 ≈ 0.26 s
//   上升：floor += (rms - floor) / NOISE_UP_DIV    → τ ≈ 64 块 ≈ 2.0 s
//   SPEAK 中上升每次最多 NOISE_SPEAK_UP_MAX（≈31/s）
static const uint32_t NOISE_DOWN_DIV      = 8;
static const uint32_t NOISE_UP_DIV        = 64;
static const uint32_t NOISE_SPEAK_UP_MAX  = 1;

enum VadState {
    VAD_IDLE  = 0,
    VAD_SPEAK = 1,
    VAD_END   = 2,
};

class EnergyVad {
public:
    EnergyVad();

    // 参数：
    //   rmsThreshold = 启动阈值（沿用配置值，默认 400）
    //   minVoiceMs   = 连续超过启动阈值多少毫秒后才确认语音
    //   silenceMs    = 低于结束阈值多少毫秒后结束
    //
    // 结束阈值不在此处由启动阈值推导，而是运行时跟随噪声底：
    //   endThreshold = max(DEFAULT_END_FLOOR, noiseFloor * K_END)
    void begin(uint32_t rmsThreshold,
               uint32_t minVoiceMs,
               uint32_t silenceMs);

    // 更新状态；每次调用传入一组 mono int16 样本
    void update(const int16_t *samples,
                size_t n,
                uint32_t sampleRate);

    // 完全复位 VAD 状态（噪声底估计保留，跨会话继续跟踪）
    void reset();

    VadState state() const {
        return _state;
    }

    // 第一次检测到超过启动阈值的时刻
    uint32_t triggerMs() const {
        return _triggerMs;
    }

    // 最近一次有效语音时刻
    uint32_t silenceMs() const {
        return _lastVoiceMs;
    }

    // 最近一次计算出的 RMS，方便调试
    uint32_t rms() const {
        return _lastRms;
    }

    // 当前启动阈值
    uint32_t startThreshold() const {
        return _rmsThreshold;
    }

    // 当前结束阈值（随噪声底动态变化）
    uint32_t endThreshold() const {
        return _endThreshold;
    }

    // 当前噪声底估计（OP-4D.8B）
    uint32_t noiseFloor() const {
        return _noiseFloor;
    }

private:
    uint32_t _rmsThreshold;   // 启动阈值
    uint32_t _endThreshold;   // 结束阈值（= max(FLOOR, noiseFloor*K_END)）
    uint32_t _minVoiceMs;     // 最短连续语音时间
    uint32_t _silenceMs;      // 连续静音时间

    VadState _state;

    // 第一次超过启动阈值的时间
    uint32_t _triggerMs;

    // 最近一次超过结束阈值的有效语音时间
    uint32_t _lastVoiceMs;

    // 最近一次 RMS
    uint32_t _lastRms;

    // ---------------- OP-4D.8B 新增 ----------------

    // 噪声底估计
    uint32_t _noiseFloor;

    // 噪声底是否已完成冷启动初始化
    bool _noiseReady;

    // 进入 VAD_SPEAK 的时刻（最长录音兜底用）
    uint32_t _speakStartMs;

    // 30 s 统计窗口
    uint32_t _statWindowStart;
    uint32_t _statNoiseMin;
    uint32_t _statNoiseMax;
    uint64_t _statNoiseSum;
    uint32_t _statCount;
};

#endif  // ENERGY_VAD_H
