// ============================================================
// [OP-4D.4B.4 D2] 源码级同源仿真 harness
//
// 与 4B.2 的 temp/sim2.py（Python 复刻版）本质区别：
//   本 harness **直接编译并链接正式源码** firmware/esp32/src/audio/mic_adc.cpp，
//   调用的是真实的 MicAdc::updateInputRate() / applyInputRate() /
//   resetRateWindow() / enterRateQuarantine() / resetRateTrend()，
//   没有第二份"简化实现"，因此不存在源码与仿真逻辑漂移的可能。
//
// 只有硬件边界被替换（stub/ 目录）：
//   micros()/millis()  -> 虚拟时钟（g_host_now_us/ms）
//   adc_digi_read_bytes 等 5 个 IDF 函数 -> 空实现（本 harness 不调用 begin()/poll()）
//   Serial -> 静默
//   私有成员通过 #define private public 暴露，仅用于注入样本/读取观测，
//   不改变任何被测控制流。
//
// 输入侧模型（测试驱动部分，报告中逐项声明）：
//   DMA 每批交付 256 样本（= MIC_DMA_INTR_BYTES/4），
//   每次 poll 最多消费 MIC_DMA_READ_BYTES/4 = 1024 样本，
//   生产者速率由场景函数给出，"停产"即模拟 stall。
// ============================================================
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <functional>
#include <string>
#include <vector>
#include <algorithm>

#include "Arduino.h"
#include <esp_err.h>
#include <driver/adc.h>

uint32_t g_host_now_us = 0;
uint32_t g_host_now_ms = 0;

HostSerialStub Serial;

int HostSerialStub::printf(const char *fmt, ...)
{
    if (!echo) return 0;
    va_list ap; va_start(ap, fmt);
    int n = vfprintf(stdout, fmt, ap);
    va_end(ap);
    return n;
}
int HostSerialStub::println(const char *s)
{
    if (!echo) return 0;
    return fprintf(stdout, "%s\n", s);
}
int HostSerialStub::print(const char *s)
{
    if (!echo) return 0;
    return fprintf(stdout, "%s", s);
}

// ---- IDF 符号替身：harness 不走 begin()/poll()，行为无需模拟 ----
esp_err_t adc_digi_initialize(const adc_digi_init_config_t *) { return ESP_OK; }
esp_err_t adc_digi_controller_configure(const adc_digi_configuration_t *) { return ESP_OK; }
esp_err_t adc_digi_start(void) { return ESP_OK; }
esp_err_t adc_digi_stop(void) { return ESP_OK; }
esp_err_t adc_digi_deinitialize(void) { return ESP_OK; }
esp_err_t adc_digi_read_bytes(uint8_t *, uint32_t, uint32_t *out_length, uint32_t)
{
    if (out_length) *out_length = 0;
    return ESP_ERR_TIMEOUT;
}

// 暴露私有成员（仅测试访视，不影响布局与控制流）
#define private public
#include "mic_adc.h"
#undef private

static const uint32_t POLL_US      = MIC_POLL_US;             // 2000
static const uint32_t BATCH         = MIC_DMA_INTR_BYTES / 4;  // 256 样本/批
static const uint32_t READ_MAX      = MIC_DMA_READ_BYTES / 4;  // 1024 样本/次
static const uint32_t RING_SAMPLES  = MIC_DMA_STORE_BYTES / 4; // 4096 样本

struct Snap {
    uint32_t fsRaw, fsEst, fsApplied, step, trendCnt;
    int      trendDir;
    uint32_t trendRef;
    uint32_t rateUpdates, winShort, winDrops, winRange, quarEnter, quarEnd;
    uint8_t  fsClamp, stepClamp;
    bool     quarActive;
    uint32_t ns, dt;          // 本窗口累计样本/时长（源码内部局部量，此处同源复算）
    uint32_t winStart;
    bool     committed;
    bool     aborted;
};

struct Rig {
    MicAdc m;
    double produced = 0.0;
    uint64_t delivered = 0;
    uint64_t consumed = 0;
    uint32_t readFullStreak = 0;

    void reset(uint32_t startUs)
    {
        g_host_now_us = startUs;
        g_host_now_ms = startUs / 1000u;
        m._started = true;
    }

    // 推进一个 poll tick，返回 true 表示本次消费到数据
    bool tick(double rateHz, bool feed)
    {
        g_host_now_us += POLL_US;
        g_host_now_ms = g_host_now_us / 1000u;

        if (feed) {
            produced += rateHz * (static_cast<double>(POLL_US) / 1e6);
            // DMA 整批交付 256 样本；ring 容量 4096（超出即真机溢出，本处截断）
            uint64_t want = static_cast<uint64_t>(produced / BATCH) * BATCH;
            if (want - consumed > RING_SAMPLES) want = consumed + RING_SAMPLES;
            delivered = want;
        }

        uint64_t avail = delivered - consumed;
        uint32_t take = static_cast<uint32_t>(std::min<uint64_t>(avail, READ_MAX));

        bool got = (take > 0u);
        if (got) {
            consumed += take;
            m._statSamples = m._statSamples + take;      // 等价于 readRawBatch 解析出 take 条记录
            m._lastDataUs = g_host_now_us;               // 有数据 => 新鲜
            m._winMaxGapUs = 0u;                         // 每 2 ms 有数据，无间断
            readFullStreak = (take == READ_MAX) ? (readFullStreak + 1u) : 0u;
            m._readFullStreak = readFullStreak;
        } else {
            // 无数据：真机返回 ESP_ERR_TIMEOUT，_lastDataUs 不更新 => stall 检测生效
            readFullStreak = 0u;
            m._readFullStreak = 0u;
        }
        return got;
    }
};

static const char *CLEAR_FIRSTWIN = "首窗-直接赋值并清零";
static const char *CLEAR_NONSIG   = "偏离<2%或raw超界-清零(转EMA)";
static const char *CLEAR_FAST     = "快速跟随生效-清零";
static const char *CLEAR_SHORT    = "不可信窗口(样本不足)-清零中断";
static const char *CLEAR_DROP     = "异常(stall/overflow/backlog)-隔离并清零";
static const char *CLEAR_NONE     = "-";

struct Scenario {
    std::string id;
    std::string desc;
    double totalMs;
    std::function<double(double)> rate;     // t_ms -> 生产率 Hz
    std::function<bool(double)>   feed;     // t_ms -> 是否供数
    double stepAtMs;
    double targetHz;
};

static void runScenario(const Scenario &sc, const std::string &csvPath)
{
    FILE *fp = fopen(csvPath.c_str(), "w");
    fprintf(fp,
        "t_ms,event,ns,dt_us,fs_raw,fs_est,fs_applied,trend_cnt,trend_cnt_prev,trend_dir,trend_ref,"
        "step_q16,rate_updates,win_short,win_drops,win_range,quar_enter,quar_end,quar_active,"
        "fs_clamp,step_clamp,trend_clear_reason\n");

    Rig rig;
    rig.reset(1000000u);   // 起点 1.0 s，避免与 0 比较的边界

    uint32_t prevRU = 0, prevShort = 0, prevDrops = 0, prevQE = 0, prevQEn = 0;
    uint32_t prevCnt = 0;
    double lastDropEmit = -1e9;
    double convMs = -1.0, convStepMs = -1.0;
    uint32_t windows = 0, fastFollows = 0;
    uint32_t maxTrendWins = 0;
    uint32_t stepAtStep = 0;

    const uint32_t ticks = static_cast<uint32_t>(sc.totalMs / (POLL_US / 1000.0));
    const double t0 = g_host_now_us / 1000.0;

    for (uint32_t k = 0; k < ticks; k++) {
        double tMs = (g_host_now_us / 1000.0) - t0;
        bool feed = sc.feed ? sc.feed(tMs) : true;
        double r = sc.rate ? sc.rate(tMs) : 0.0;
        rig.tick(r, feed);

        // ---- 调用前快照（窗口起止与累计样本，用于复算 ns/dt）----
        uint32_t winStart = rig.m._rateWinStartUs;
        uint32_t base = rig.m._rateWinBaseSamples;

        rig.m.updateInputRate();

        uint32_t ns = rig.m._statSamples - base;
        uint32_t dt = g_host_now_us - winStart;

        Snap s;
        s.fsRaw = rig.m._fsRawLast; s.fsEst = rig.m._fsInEst;
        s.step = rig.m._stepQ16;
        s.fsApplied = static_cast<uint32_t>(
            (static_cast<uint64_t>(s.step) * MIC_TARGET_SAMPLE_HZ) / MIC_RESAMPLE_Q16);
        s.trendCnt = rig.m._trendCount; s.trendDir = rig.m._trendDir;
        s.trendRef = rig.m._trendRefFs;
        s.rateUpdates = rig.m._rateUpdates;
        s.winShort = rig.m._rateWinShort; s.winDrops = rig.m._rateWinDrops;
        s.winRange = rig.m._rateWinRange;
        s.quarEnter = rig.m._rateQuarEnter; s.quarEnd = rig.m._rateQuarEnd;
        s.fsClamp = rig.m._fsClamp; s.stepClamp = rig.m._stepClamp;
        s.quarActive = (rig.m._quarActive != 0u);
        s.ns = ns; s.dt = dt;
        s.winStart = winStart;
        s.committed = (s.rateUpdates != prevRU);
        s.aborted = (!s.committed) && (rig.m._rateWinStartUs != winStart);

        const char *reason = CLEAR_NONE;
        bool emitted = false;

        if (!s.committed) {
            if (s.aborted) {
                // 窗口被源码内部放弃并重建（overflow / backlog / 短窗 / dt 过短 / 隔离结束重开）
                // 隔离期内源码每 tick 都会重建窗口，故做去抖：状态变化或间隔 >=100 ms 才落一行
                const bool changed = (s.winShort != prevShort) || (s.winDrops != prevDrops)
                    || (s.quarEnd != prevQEn) || (s.quarEnter != prevQE);
                if (changed || (tMs - lastDropEmit) >= 100.0) {
                    if (s.winShort != prevShort)       { reason = CLEAR_SHORT; }
                    else if (s.winDrops != prevDrops)  { reason = CLEAR_DROP; }
                    else if (s.quarEnd != prevQEn)     { reason = "隔离期结束-窗口重开"; }
                    else                               { reason = "窗口放弃-无独立计数器"; }
                    emitted = true;
                    lastDropEmit = tMs;
                }
            } else if (s.winShort != prevShort) { reason = CLEAR_SHORT; emitted = true; }
            else if (s.winDrops != prevDrops) { reason = CLEAR_DROP; emitted = true; }
            else if (s.quarEnter != prevQE) { reason = CLEAR_DROP; emitted = true; }
            else if (s.quarEnd != prevQEn) { reason = "隔离期结束-窗口重开"; emitted = true; }
        } else {
            windows++;
            // 快速跟随的严格判据（不依赖复刻逻辑，只看源码可观测输出）：
            //   本窗 est 被直接写成 fs_raw（只有快速跟随分支会这样做）
            //   且上一窗 trendCount 已达 TREND_WINS-1（本次是第 TREND_WINS 个连续窗）
            const bool fast = (s.fsEst == s.fsRaw) &&
                              (prevCnt + 1u >= static_cast<uint32_t>(MIC_RATE_TREND_WINS));
            if (prevRU == 0u) {
                reason = CLEAR_FIRSTWIN;
            } else if (fast) {
                reason = CLEAR_FAST;
                fastFollows++;
            } else if (s.trendCnt > prevCnt) {
                reason = "趋势链递增";
            } else if (s.trendCnt == 1u && prevCnt == 0u) {
                reason = "趋势链起点(新方向)";
            } else if (s.trendCnt == 1u && prevCnt >= 1u) {
                reason = "趋势链重置为1(相邻窗互差>1%或反向)";
            } else if (s.trendCnt == 0u) {
                reason = CLEAR_NONSIG;
            } else if (s.trendCnt == prevCnt) {
                reason = "趋势链保持";
            } else if (s.trendCnt < prevCnt) {
                reason = "趋势链重启";
            }
            emitted = true;
        }

        if (s.trendCnt > maxTrendWins) maxTrendWins = s.trendCnt;

        // 收敛判定：阶跃后 fs_est 首次进入目标 ±2%
        if (sc.stepAtMs >= 0.0 && tMs >= sc.stepAtMs && convMs < 0.0 && sc.targetHz > 0.0) {
            double err = std::fabs(static_cast<double>(s.fsEst) - sc.targetHz) / sc.targetHz;
            if (err <= 0.02) convMs = tMs - sc.stepAtMs;
        }
        if (sc.stepAtMs >= 0.0 && tMs >= sc.stepAtMs && convStepMs < 0.0 && sc.targetHz > 0.0) {
            double err = std::fabs(static_cast<double>(s.fsApplied) - sc.targetHz) / sc.targetHz;
            if (err <= 0.02) { convStepMs = tMs - sc.stepAtMs; stepAtStep = s.step; }
        }

        if (emitted) {
            fprintf(fp,
                "%.0f,%s,%u,%u,%u,%u,%u,%u,%u,%d,%u,%u,%u,%u,%u,%u,%u,%u,%d,%u,%u,%s\n",
                tMs, s.committed ? "WIN" : (s.aborted ? "DROP" : "EVT"), s.ns, s.dt,
                s.fsRaw, s.fsEst, s.fsApplied, s.trendCnt, prevCnt,
                static_cast<int>(s.trendDir),
                s.trendRef, s.step, s.rateUpdates, s.winShort, s.winDrops, s.winRange,
                s.quarEnter, s.quarEnd, s.quarActive ? 1 : 0,
                static_cast<unsigned>(s.fsClamp), static_cast<unsigned>(s.stepClamp), reason);
        }

        prevRU = s.rateUpdates; prevShort = s.winShort; prevDrops = s.winDrops;
        prevQE = s.quarEnter; prevQEn = s.quarEnd; prevCnt = s.trendCnt;
    }

    fclose(fp);

    printf("%s | %s | windows=%u | fastFollow=%u | maxTrendCnt=%u | "
           "conv(fs_est)=%.0fms | conv(step)=%.0fms(step=%u) | "
           "final: raw=%u est=%u applied=%u step=%u upd=%u short=%u drops=%u range=%u qEnter=%u qEnd=%u\n",
           sc.id.c_str(), sc.desc.c_str(), windows, fastFollows, maxTrendWins,
           convMs, convStepMs, stepAtStep,
           rig.m._fsRawLast, rig.m._fsInEst,
           static_cast<uint32_t>((static_cast<uint64_t>(rig.m._stepQ16) * MIC_TARGET_SAMPLE_HZ) / MIC_RESAMPLE_Q16),
           rig.m._stepQ16, rig.m._rateUpdates, rig.m._rateWinShort,
           rig.m._rateWinDrops, rig.m._rateWinRange, rig.m._rateQuarEnter, rig.m._rateQuarEnd);
}

int main(int argc, char **argv)
{
    std::string outDir = (argc > 1) ? argv[1] : ".";

    std::vector<Scenario> list;

    // S1 50000 Hz 稳态
    list.push_back({"S1", "50000Hz 稳态 20s", 20000.0,
        [](double) { return 50000.0; }, nullptr, -1.0, 0.0});

    // S2 正向阶跃 50000 -> 13192（t=5s）
    list.push_back({"S2", "50000->13192 阶跃(t=5s) 30s", 30000.0,
        [](double t) { return t < 5000.0 ? 50000.0 : 13192.0; }, nullptr, 5000.0, 13192.0});

    // S3 反向阶跃 13192 -> 50000（t=8s）
    list.push_back({"S3", "13192->50000 阶跃(t=8s) 25s", 25000.0,
        [](double t) { return t < 8000.0 ? 13192.0 : 50000.0; }, nullptr, 8000.0, 50000.0});

    // S4 连续三个同向可信窗口（同一速率，观察 trendCnt 1->2->3）
    list.push_back({"S4", "连续三同向可信窗口(30000Hz 恒定, 关注 trendCnt)", 12000.0,
        [](double) { return 30000.0; }, nullptr, -1.0, 0.0});

    // S5 趋势中途反转：50000 -> 13192 (两窗) -> 52000
    list.push_back({"S5", "趋势中途反转 50000->13192(2窗)->52000", 20000.0,
        [](double t) {
            if (t < 5000.0) return 50000.0;
            if (t < 6200.0) return 13192.0;   // 约 2 个窗口后
            return 52000.0;
        }, nullptr, 5000.0, 13192.0});

    // S6 中间插入一个不可信窗口（500Hz 连续供数 600ms，样本不足）
    list.push_back({"S6", "50000 -> 不可信窗口(500Hz/600ms) -> 50000", 20000.0,
        [](double t) {
            if (t >= 5000.0 && t < 5600.0) return 500.0;
            return 50000.0;
        }, nullptr, -1.0, 0.0});

    // S7 中间插入 stall 触发 300ms 隔离（t=5s 停数 120ms）
    list.push_back({"S7", "50000 -> stall 120ms(触发300ms隔离) -> 50000", 20000.0,
        [](double) { return 50000.0; },
        [](double t) { return !(t >= 5000.0 && t < 5120.0); }, -1.0, 0.0});

    // S8 ±6.2% 分段噪声
    list.push_back({"S8", "50000Hz +-6.2% 分段噪声(250ms/段)", 20000.0,
        [](double t) {
            static const double f[] = {1.062, 0.938, 1.031, 0.969, 1.0, 1.055, 0.945, 1.012};
            int i = static_cast<int>(t / 250.0) % 8;
            return 50000.0 * f[i];
        }, nullptr, -1.0, 0.0});

    // S9 长时间无可信窗口（全程 stall）
    list.push_back({"S9", "全程 stall 15s（长时间无可信窗口）", 15000.0,
        [](double) { return 50000.0; },
        [](double) { return false; }, -1.0, 0.0});

    // S10 输入采样率超界：96000（上界）与 1000（下界）
    list.push_back({"S10", "输入超界 50000->96000(上界)->1000(下界)", 20000.0,
        [](double t) {
            if (t < 6000.0) return 50000.0;
            if (t < 13000.0) return 96000.0;
            return 1000.0;
        }, nullptr, 6000.0, 64000.0});

    // S11 趋势链中间插入一个 fs 超界窗口（原始估计 96000 > 上限 64000），
    //     验证 D1 修复新增的 fsClamp==0 约束：超界窗口不参与趋势，且中断已累积的链
    list.push_back({"S11", "趋势链中插入超界窗口(96000 持续900ms)", 20000.0,
        [](double t) {
            if (t >= 5000.0 && t < 5900.0) return 96000.0;
            return 13192.0;
        }, nullptr, -1.0, 0.0});

    // S12 趋势链进行中（已累积 1~2 窗）插入一次数据中断（stall → 300 ms 隔离），
    //     验证隔离窗口不参与趋势判断、且中断已累积的链（D1 修复在
    //     enterRateQuarantine / 异常分支增加的 resetRateTrend）
    list.push_back({"S12", "趋势链中插入stall中断(隔离中断趋势)", 20000.0,
        [](double t) {
            if (t >= 5000.0) return 30000.0;
            return 13192.0;
        },
        [](double t) { return !(t >= 5700.0 && t < 5820.0); }, -1.0, 0.0});

    // S13/S14 阶跃相位扫描（正/反向对称性验证）
    //     同一幅度阶跃，阶跃时刻相对采样窗口边界取 0/250/500/750 ms 四种相位，
    //     比较正反向收敛时间分布是否对称（避免只对单一相位调优）
    list.push_back({"S13p0",   "正向 50000->13192 相位+0ms",   12000.0,
        [](double t) { return (t >= 5000.0) ? 13192.0 : 50000.0; }, nullptr, 5000.0, 13192.0});
    list.push_back({"S13p250", "正向 50000->13192 相位+250ms", 12000.0,
        [](double t) { return (t >= 5250.0) ? 13192.0 : 50000.0; }, nullptr, 5250.0, 13192.0});
    list.push_back({"S13p500", "正向 50000->13192 相位+500ms", 12000.0,
        [](double t) { return (t >= 5500.0) ? 13192.0 : 50000.0; }, nullptr, 5500.0, 13192.0});
    list.push_back({"S13p750", "正向 50000->13192 相位+750ms", 12000.0,
        [](double t) { return (t >= 5750.0) ? 13192.0 : 50000.0; }, nullptr, 5750.0, 13192.0});
    list.push_back({"S14p0",   "反向 13192->50000 相位+0ms",   12000.0,
        [](double t) { return (t >= 5000.0) ? 50000.0 : 13192.0; }, nullptr, 5000.0, 50000.0});
    list.push_back({"S14p250", "反向 13192->50000 相位+250ms", 12000.0,
        [](double t) { return (t >= 5250.0) ? 50000.0 : 13192.0; }, nullptr, 5250.0, 50000.0});
    list.push_back({"S14p500", "反向 13192->50000 相位+500ms", 12000.0,
        [](double t) { return (t >= 5500.0) ? 50000.0 : 13192.0; }, nullptr, 5500.0, 50000.0});
    list.push_back({"S14p750", "反向 13192->50000 相位+750ms", 12000.0,
        [](double t) { return (t >= 5750.0) ? 50000.0 : 13192.0; }, nullptr, 5750.0, 50000.0});

    // S15/S16 对称性对照阶跃：两端速率都足够高，使窗口均按 8192 样本关窗，
    //     两方向"批次量化相对粒度"相同（256/8192 = 3.125%），用于把
    //     "算法方向对称性" 与 "低速率下量化粒度差异" 分离
    list.push_back({"S15", "对称对照 20000->60000(升速, ns均达上限)", 12000.0,
        [](double t) { return (t >= 5000.0) ? 60000.0 : 20000.0; }, nullptr, 5000.0, 60000.0});
    list.push_back({"S16", "对称对照 60000->20000(降速, ns均达上限)", 12000.0,
        [](double t) { return (t >= 5000.0) ? 20000.0 : 60000.0; }, nullptr, 5000.0, 20000.0});

    printf("=== OP-4D.4B.4 源码级同源仿真（真实 mic_adc.cpp 目标码）===\n");
    printf("常量来源：MIC_POLL_US=%u, BATCH=%u, READ_MAX=%u, RING=%u, TREND_WINS=%u, "
           "DEV_PCT=%u, DEADBAND_PCT=%u, QUAR_US=%u, QUAR_START_US=%u\n\n",
           POLL_US, BATCH, READ_MAX, RING_SAMPLES,
           static_cast<unsigned>(MIC_RATE_TREND_WINS),
           static_cast<unsigned>(MIC_RATE_TREND_DEV_PCT),
           static_cast<unsigned>(MIC_RATE_STEP_DEADBAND_PCT),
           static_cast<unsigned>(MIC_RATE_QUAR_US),
           static_cast<unsigned>(MIC_RATE_QUAR_START_US));

    for (const auto &sc : list) {
        runScenario(sc, outDir + "/" + sc.id + ".csv");
    }
    return 0;
}
