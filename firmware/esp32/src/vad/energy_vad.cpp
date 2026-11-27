// ============================================================
// energy_vad.cpp - 能量阈值 VAD 实现（自适应结束阈值 + 最长兜底）
// ============================================================
//
// 算法：
//
//   1. 对当前窗口计算 AC RMS：
//        RMS = sqrt(Σ(x - mean)^2 / N)
//
//   2. 噪声底跟踪（OP-4D.8B）：
//        非对称一阶整数跟踪，快速下降 / 缓慢上升
//
//          rms < noiseFloor            → 下降 floor -= Δ/8   (τ≈0.26 s)
//          noiseFloor <= rms < start   → 上升 floor += Δ/64  (τ≈2.0 s)
//          rms >= start（语音帧）      → 不参与抬升
//          VAD_SPEAK 中                → 只允许下降，或每次最多 +1
//
//   3. 结束阈值：
//        endThreshold = max(DEFAULT_END_FLOOR, noiseFloor * K_END)
//      （不再使用"启动阈值×0.6"的硬耦合）
//
//   4. VAD_IDLE：
//        RMS >= startThreshold
//        ↓ 连续达到 minVoiceMs
//        VAD_SPEAK
//
//   5. VAD_SPEAK：
//        RMS >= endThreshold            → 刷新 _lastVoiceMs
//        RMS <  endThreshold 且静音达到 silenceMs
//                                       → VAD_END (reason=silence)
//        SPEAK 持续 >= MAX_RECORD_MS    → VAD_END (reason=maxlen)
//
//   6. VAD_END：交给上层处理后自动回 IDLE
//
// 数值稳定性：
//   使用 uint64_t 累加平方，避免 int32 溢出。
// ============================================================

#include "energy_vad.h"

EnergyVad::EnergyVad()
    : _rmsThreshold(500)
    , _endThreshold(DEFAULT_END_FLOOR)
    , _minVoiceMs(200)
    , _silenceMs(1200)
    , _state(VAD_IDLE)
    , _triggerMs(0)
    , _lastVoiceMs(0)
    , _lastRms(0)
    , _noiseFloor(0)
    , _noiseReady(false)
    , _speakStartMs(0)
    , _statWindowStart(0)
    , _statNoiseMin(0xFFFFFFFFu)
    , _statNoiseMax(0)
    , _statNoiseSum(0)
    , _statCount(0)
{
}

void EnergyVad::begin(uint32_t rmsThreshold,
                      uint32_t minVoiceMs,
                      uint32_t silenceMs)
{
    _rmsThreshold = rmsThreshold;
    _minVoiceMs   = minVoiceMs;
    _silenceMs    = silenceMs;

    // --------------------------------------------------------
    // OP-4D.8B：结束阈值不再由启动阈值 ×0.6 推导
    //
    // 原实现（已废弃）：
    //   _endThreshold = (_rmsThreshold * 6) / 10;
    //
    // 新实现：结束阈值跟随噪声底，启动阈值仍用配置值
    //         endThreshold = max(DEFAULT_END_FLOOR, noiseFloor*K_END)
    //
    // 噪声底尚未收敛时先取下限，后续每个数据块动态刷新。
    // --------------------------------------------------------
    _endThreshold = DEFAULT_END_FLOOR;

    if (_endThreshold < 1) {
        _endThreshold = 1;
    }

    // 噪声底冷启动：第一块 RMS 作为初值
    _noiseFloor = 0;
    _noiseReady = false;

    // 30 s 统计窗口复位
    _statWindowStart = 0;
    _statNoiseMin    = 0xFFFFFFFFu;
    _statNoiseMax    = 0;
    _statNoiseSum    = 0;
    _statCount       = 0;

    reset();
}

void EnergyVad::reset()
{
    _state = VAD_IDLE;

    _triggerMs = 0;
    _lastVoiceMs = 0;
    _lastRms = 0;

    // 噪声底估计跨会话保留（reset 不清 _noiseFloor / _noiseReady），
    // 仅清除本次会话的时长锚点。
    _speakStartMs = 0;
}

void EnergyVad::update(const int16_t *samples,
                       size_t n,
                       uint32_t sampleRate)
{
    if (samples == nullptr || n == 0) {
        return;
    }

    // sampleRate 当前不直接参与 RMS 计算。
    // 保留这个参数是为了以后可以根据采样率计算
    // 精确的窗口时间。
    (void)sampleRate;

    // ========================================================
    // 第一步：计算窗口平均值
    // ========================================================

    int64_t sum = 0;

    for (size_t i = 0; i < n; i++) {
        sum += samples[i];
    }

    int64_t meanSigned = sum / (int64_t)n;

    // ========================================================
    // 第二步：计算 AC RMS
    //
    // RMS = sqrt(Σ(x - mean)^2 / N)
    // ========================================================

    uint64_t sumDiffSq = 0;

    for (size_t i = 0; i < n; i++) {

        int64_t d =
            (int64_t)samples[i] - meanSigned;

        sumDiffSq += (uint64_t)(d * d);
    }

    uint64_t var =
        sumDiffSq / n;

    // ========================================================
    // 第三步：整数平方根
    // ========================================================

    uint32_t rms = 0;

    {
        uint32_t lo = 0;
        uint32_t hi = 32767;

        while (lo < hi) {

            uint32_t mid =
                (lo + hi + 1) / 2;

            if ((uint64_t)mid * (uint64_t)mid <= var) {
                lo = mid;
            } else {
                hi = mid - 1;
            }
        }

        rms = lo;
    }

    _lastRms = rms;

    const uint32_t now = millis();

    // ========================================================
    // 第四步（OP-4D.8B）：噪声底跟踪
    //
    // 非对称一阶整数跟踪：
    //   下降快（Δ/8，τ≈0.26 s）：环境变安静时迅速跟随
    //   上升慢（Δ/64，τ≈2.0 s）：只接受低于启动阈值的帧抬升，
    //                            语音帧（rms >= startThreshold）完全不抬
    //   SPEAK 中上升每次最多 +1（≈31/s），
    //   防止持续语音 / 背景噪音把噪声底拉到语音量级，
    //   导致结束后阈值虚高、句尾无法结束。
    // ========================================================

    if (!_noiseReady) {

        // 冷启动：以首块 RMS 为初值
        _noiseFloor = rms;
        _noiseReady = true;

    } else if (rms < _noiseFloor) {

        // 快速下降
        uint32_t diff =
            _noiseFloor - rms;

        uint32_t step =
            diff / NOISE_DOWN_DIV;

        if (step == 0) {
            step = 1;
        }

        if (step > diff) {
            step = diff;
        }

        _noiseFloor -= step;

    } else if (rms < _rmsThreshold) {

        // 缓慢上升（仅非语音帧参与）
        uint32_t diff =
            rms - _noiseFloor;

        uint32_t step =
            diff / NOISE_UP_DIV;

        if (_state == VAD_SPEAK) {

            // SPEAK 中上升速率极小，最多 +1/块（0 则不动）
            if (step > NOISE_SPEAK_UP_MAX) {
                step = NOISE_SPEAK_UP_MAX;
            }

        } else if (step == 0) {

            step = 1;
        }

        if (step > diff) {
            step = diff;
        }

        _noiseFloor += step;

    } else {

        // rms >= startThreshold：语音帧，噪声底保持不动
    }

    // ========================================================
    // 第五步（OP-4D.8B）：刷新自适应结束阈值
    //
    //   endThreshold = max(DEFAULT_END_FLOOR, noiseFloor * K_END)
    // ========================================================

    _endThreshold =
        (uint32_t)((float)_noiseFloor * K_END);

    if (_endThreshold < DEFAULT_END_FLOOR) {
        _endThreshold = DEFAULT_END_FLOOR;
    }

    const bool aboveStart =
        (rms >= _rmsThreshold);

    const bool aboveEnd =
        (rms >= _endThreshold);

    // ========================================================
    // 第六步：状态机
    // ========================================================

    switch (_state) {

        // ----------------------------------------------------
        // IDLE
        // ----------------------------------------------------
        case VAD_IDLE:

            if (aboveStart) {

                // 第一次超过启动阈值
                if (_triggerMs == 0) {

                    _triggerMs = now;

                    Serial.printf(
                        "[vad] candidate start rms=%u threshold=%u "
                        "noise=%u endThr=%u\n",
                        (unsigned)rms,
                        (unsigned)_rmsThreshold,
                        (unsigned)_noiseFloor,
                        (unsigned)_endThreshold
                    );
                }

                // 必须连续达到 minVoiceMs
                if (now - _triggerMs >= _minVoiceMs) {

                    _state = VAD_SPEAK;

                    _lastVoiceMs  = now;
                    _speakStartMs = now;

                    Serial.printf(
                        "[vad] SPEAK rms=%u start=%u end=%u "
                        "noise=%u endThr=%u\n",
                        (unsigned)rms,
                        (unsigned)_rmsThreshold,
                        (unsigned)_endThreshold,
                        (unsigned)_noiseFloor,
                        (unsigned)_endThreshold
                    );
                }

            } else {

                // 没有持续超过启动阈值
                // 取消这次候选触发
                _triggerMs = 0;
            }

            break;


        // ----------------------------------------------------
        // SPEAK
        // ----------------------------------------------------
        case VAD_SPEAK:

            // ----------------------------------------------
            // 最长录音兜底（OP-4D.8B）
            //
            // SPEAK 持续超过 MAX_RECORD_MS 时强制结束，
            // 避免任何场景下会话无限延长。
            // ----------------------------------------------
            if (_speakStartMs != 0 &&
                (now - _speakStartMs) >= MAX_RECORD_MS) {

                _state = VAD_END;

                Serial.printf(
                    "[vad] END rms=%u silence=%ums noise=%u "
                    "endThr=%u reason=maxlen dur=%ums\n",
                    (unsigned)rms,
                    (unsigned)_silenceMs,
                    (unsigned)_noiseFloor,
                    (unsigned)_endThreshold,
                    (unsigned)(now - _speakStartMs)
                );

                break;
            }

            if (aboveEnd) {

                // 只要 RMS 还高于结束阈值，
                // 就认为仍然有有效声音。
                _lastVoiceMs = now;

            } else {

                // 低于结束阈值。
                //
                // 如果持续 silenceMs，
                // 则认为本次语音结束。
                if (now - _lastVoiceMs >= _silenceMs) {

                    _state = VAD_END;

                    Serial.printf(
                        "[vad] END rms=%u silence=%ums noise=%u "
                        "endThr=%u reason=silence dur=%ums\n",
                        (unsigned)rms,
                        (unsigned)_silenceMs,
                        (unsigned)_noiseFloor,
                        (unsigned)_endThreshold,
                        (unsigned)(now - _speakStartMs)
                    );
                }
            }

            break;


        // ----------------------------------------------------
        // END
        // ----------------------------------------------------
        case VAD_END:

            // 交给上层处理 VAD_END。
            //
            // 下一次 update() 再自动回到 IDLE。
            _state = VAD_IDLE;

            _triggerMs = 0;
            _lastVoiceMs = 0;
            _speakStartMs = 0;

            break;
    }

    // ========================================================
    // 第七步（OP-4D.8B）：噪声底统计
    //
    // 每 30 s 打印一行：
    //   [vad] noise=<min/avg/max> endThr=<n>
    // ========================================================

    if (_statWindowStart == 0) {
        _statWindowStart = now;
    }

    if (_noiseFloor < _statNoiseMin) {
        _statNoiseMin = _noiseFloor;
    }

    if (_noiseFloor > _statNoiseMax) {
        _statNoiseMax = _noiseFloor;
    }

    _statNoiseSum += (uint64_t)_noiseFloor;
    _statCount++;

    if (now - _statWindowStart >= VAD_STAT_WINDOW_MS) {

        const uint32_t avg =
            (uint32_t)(_statNoiseSum /
                       (uint64_t)(_statCount ? _statCount : 1));

        Serial.printf(
            "[vad] noise=%u/%u/%u endThr=%u\n",
            (unsigned)_statNoiseMin,
            (unsigned)avg,
            (unsigned)_statNoiseMax,
            (unsigned)_endThreshold
        );

        _statWindowStart = now;
        _statNoiseMin    = 0xFFFFFFFFu;
        _statNoiseMax    = 0;
        _statNoiseSum    = 0;
        _statCount       = 0;
    }
}
