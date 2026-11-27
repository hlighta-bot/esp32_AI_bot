// ============================================================
// mic_adc.cpp - MAX9814 模拟 MEMS 麦克风 → ESP32-S3 ADC
//
// [OP-4A] 采样方式由 adc1_get_raw() 轮询改为
//         ADC Continuous (legacy) DMA 连续采集，
//         建立真实 50 kHz 采样时基。
//
// 处理链与公开接口保持不变：
//   DMA 块读取 → TYPE2 解析 → 去 DC → 一阶低通
//   → 重采样 → 软件增益 → Ring Buffer
// ============================================================

#include "mic_adc.h"

#include <esp_err.h>
#include <math.h>

// ============================================================
// [OP-4D.4B.2 P1-4] 编译期校验：估算上下限与 Q16 step 上下限必须严格同源
//
//   fs_min -> step_min 且 fs_max -> step_max，
//   任一侧被单独修改都会编译失败，
//   从根上阻止 4B 那类“96 kHz 被限幅到 64 kHz 却仍标 est”的静默不一致。
// ============================================================
static_assert(
    (static_cast<uint64_t>(MIC_FS_IN_EST_MIN_HZ) * static_cast<uint64_t>(MIC_RESAMPLE_Q16))
        / static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ)
        == static_cast<uint64_t>(MIC_STEP_Q16_MIN),
    "MIC_FS_IN_EST_MIN_HZ 与 MIC_STEP_Q16_MIN 不一致");

static_assert(
    (static_cast<uint64_t>(MIC_FS_IN_EST_MAX_HZ) * static_cast<uint64_t>(MIC_RESAMPLE_Q16))
        / static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ)
        == static_cast<uint64_t>(MIC_STEP_Q16_MAX),
    "MIC_FS_IN_EST_MAX_HZ 与 MIC_STEP_Q16_MAX 不一致");


MicAdc::MicAdc()
    : _chan(ADC1_CHANNEL_0)
    , _outHead(0)
    , _outTail(0)
    , _outCount(0)
    , _stepQ16(static_cast<uint32_t>(
        (static_cast<uint64_t>(MIC_DMA_SAMPLE_HZ) << 16)
        / static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ)))
    , _relQ16(0)
    , _prevIn(0)
    , _havePrev(false)
    , _fsInEst(static_cast<uint32_t>(MIC_DMA_SAMPLE_HZ))
    , _rateWinStartUs(0)
    , _rateWinBaseSamples(0)
    , _rateUpdates(0)
    , _aaAlpha(8192)
    , _aaState(0)
    , _statPcmOut(0)
    , _dcState(2048)
    , _lpState(0)
    , _lastRaw(0)
    , _lastPollUs(0)
    , _lastPollEnterUs(0)
    , _pollMaxGapUs(0)
    , _pollGapInit(0)
    , _started(false)
    , _gpio(-1)
    , _dmaInitialized(false)
    , _dmaStarted(false)
    , _dmaUnknown(false)
    , _dmaBuf()
    , _statReadOk(0)
    , _statTimeout(0)
    , _statInvalidState(0)
    , _statOtherErr(0)
    , _statNonMult4(0)
    , _statInvalidChannel(0)
    , _statInvalidSample(0)
    , _statOverflow(0)
    , _statRecover(0)
    , _statSamples(0)
    , _statLastLogMs(0)

    // [OP-4D.4B] 观测窗口状态（属于 P1 清单：4B 漏在初始化列表外）
    , _rateWinDrops(0)
    , _rateWinShort(0)
    , _rateWinBaseOverflow(0)
    , _readFullStreak(0)
    , _lastDataUs(0)
    , _winMaxGapUs(0)
    , _lastRc(0)
    , _lastGot(0)
    , _rateSource(static_cast<uint8_t>(MIC_RATE_SRC_NOMINAL))
    , _rateInitDone(0)

    // [OP-4D.4B.2] 隔离期 / 可信状态 / 趋势 / 限幅标记
    , _quarActive(0)
    , _quarUntilUs(0)
    , _cleanWinStreak(0)
    , _rateQuarEnter(0)
    , _rateQuarEnd(0)
    , _rateWinRange(0)
    , _trendDir(0)
    , _trendCount(0)
    , _trendRefFs(0)
    , _fsClamp(0)
    , _stepClamp(0)
    , _fsRawLast(static_cast<uint32_t>(MIC_DMA_SAMPLE_HZ))
{
}


// ============================================================
// begin
// ============================================================

void MicAdc::begin(int gpio)
{
    if (_started) {
        return;
    }

    // ESP32-S3 ADC1: GPIO1 ~ GPIO10
    if (gpio < 1 || gpio > 10) {
        Serial.printf(
            "[mic] invalid gpio %d for ADC1 (need 1..10)\n",
            gpio
        );
        return;
    }

    _chan = static_cast<adc1_channel_t>(gpio - 1);

    // --------------------------------------------------------
    // 启动 ADC Continuous DMA
    //
    // DMA 模式下 ADC 位宽 / 衰减统一由
    // adc_digi_pattern_config_t 配置，不再调用
    // adc1_config_width() / adc1_config_channel_atten()，
    // 避免与数字控制器寄存器配置互相覆盖。
    // --------------------------------------------------------

    if (!dmaStart()) {
        return;
    }

    _gpio = gpio;

    _lastPollUs = micros();

    _statLastLogMs = millis();

    _started = true;

    Serial.printf(
        "[mic] ready (ADC continuous DMA), gpio=%d chan=%d fs=%u\n",
        gpio,
        static_cast<int>(_chan),
        static_cast<unsigned>(MIC_DMA_SAMPLE_HZ)
    );
}


// ============================================================
// dmaStart
// ============================================================

bool MicAdc::dmaStart()
{
    if (_dmaStarted) {
        return true;
    }

    // 状态不确定时拒绝重复启动，避免把 DMA 置于未知状态
    if (_dmaUnknown) {
        Serial.println("[mic] dma state unknown, refuse to start");
        return false;
    }

    // --------------------------------------------------------
    // 1) 初始化 DMA 驱动
    //
    // conv_num_each_intr 在 SDK 中的语义是"字节数"
    // （driver/adc.h: Bytes of data that can be converted in
    //   1 interrupt），不是样本数。
    // --------------------------------------------------------

    adc_digi_init_config_t initCfg;

    memset(&initCfg, 0, sizeof(initCfg));

    initCfg.max_store_buf_size = MIC_DMA_STORE_BYTES;
    initCfg.conv_num_each_intr = MIC_DMA_INTR_BYTES;
    initCfg.adc1_chan_mask = (1u << static_cast<unsigned>(_chan));
    initCfg.adc2_chan_mask = 0;          // 不启用 ADC2

    esp_err_t rc = adc_digi_initialize(&initCfg);

    if (rc != ESP_OK) {
        Serial.printf(
            "[mic] adc_digi_initialize failed rc=0x%x\n",
            static_cast<unsigned>(rc)
        );
        return false;
    }

    _dmaInitialized = true;

    // --------------------------------------------------------
    // 2) 配置通道与采样率
    // --------------------------------------------------------

    adc_digi_pattern_config_t pattern;

    memset(&pattern, 0, sizeof(pattern));

    pattern.atten     = ADC_ATTEN_DB_12;         // 与改造前一致
    pattern.channel   = static_cast<uint8_t>(_chan);
    pattern.unit      = 0;                       // ADC_UNIT_1
    pattern.bit_width = MIC_DMA_BIT_WIDTH;

    adc_digi_configuration_t cfg;

    memset(&cfg, 0, sizeof(cfg));

    cfg.conv_limit_en  = false;                  // 不启用 conversion limit
    cfg.conv_limit_num = 1;                      // 未启用时仍需合法值 1..255
    cfg.pattern_num    = 1;
    cfg.adc_pattern    = &pattern;
    cfg.sample_freq_hz = MIC_DMA_SAMPLE_HZ;
    cfg.conv_mode      = ADC_CONV_SINGLE_UNIT_1;
    cfg.format         = ADC_DIGI_OUTPUT_FORMAT_TYPE2;

    rc = adc_digi_controller_configure(&cfg);

    if (rc != ESP_OK) {
        Serial.printf(
            "[mic] adc_digi_controller_configure failed rc=0x%x\n",
            static_cast<unsigned>(rc)
        );

        adc_digi_deinitialize();
        _dmaInitialized = false;

        return false;
    }

    // --------------------------------------------------------
    // 3) 启动 DMA
    // --------------------------------------------------------

    rc = adc_digi_start();

    if (rc != ESP_OK) {
        Serial.printf(
            "[mic] adc_digi_start failed rc=0x%x\n",
            static_cast<unsigned>(rc)
        );

        adc_digi_deinitialize();
        _dmaInitialized = false;
        _dmaUnknown = true;                      // 禁止后续盲目重试

        return false;
    }

    _dmaStarted = true;

    Serial.printf(
        "[mic] dma started: store=%u B intr=%u B read_max=%u B timeout=%u ms\n",
        static_cast<unsigned>(MIC_DMA_STORE_BYTES),
        static_cast<unsigned>(MIC_DMA_INTR_BYTES),
        static_cast<unsigned>(MIC_DMA_READ_BYTES),
        static_cast<unsigned>(MIC_DMA_READ_TIMEOUT_MS)
    );

    return true;
}


// ============================================================
// readRawBatch
//
// 从 DMA ring buffer 读取一个数据块并解析 TYPE2。
// 单次最多读取 MIC_DMA_READ_BYTES，不长时间阻塞主循环。
// ============================================================

void MicAdc::readRawBatch()
{
    // --------------------------------------------------------
    // [OP-4D.6B] 读取分支：每圈最多连续读取 MIC_DMA_READ_LOOP_MAX 次
    //
    // 旧实现每次 poll() 只读一块（MIC_DMA_READ_BYTES），ring 有积压时
    // 有效吞吐被 poll 节流（MIC_POLL_US）限制。现改为循环读取，
    // 直到 got==0（读空）或 rc==ESP_ERR_TIMEOUT（无数据）为止。
    //
    // ESP_ERR_INVALID_STATE（0x103）处理顺序（关键）：
    //   1) 先按原有逻辑处理本次 got 携带的有效数据
    //      （粘滞溢出状态下驱动仍可能返回数据，一律丢弃会丢样本）；
    //   2) 再 adc_digi_stop() + adc_digi_start() 自愈，计 _statRecover；
    //   3) stop / start 任一返回非 0 → 计 _statOtherErr。
    // --------------------------------------------------------
    for (uint32_t iter = 0; iter < MIC_DMA_READ_LOOP_MAX; iter++) {

        uint32_t got = 0;

        const esp_err_t rc = adc_digi_read_bytes(
            reinterpret_cast<uint8_t *>(_dmaBuf),
            MIC_DMA_READ_BYTES,
            &got,
            MIC_DMA_READ_TIMEOUT_MS
        );

        // [OP-4D.4B-D] 供低频统计使用（非控制流依据）
        const uint32_t prevRc = _lastRc;
        _lastRc = static_cast<uint32_t>(rc);
        _lastGot = got;

        // ----------------------------------------------------
        // 返回码分类（语义沿用 4D.4B，逐次计数）
        //
        // ESP_ERR_INVALID_STATE（0x103）在 legacy 驱动中通常出现于
        // ring buffer 溢出的粘滞状态，此时 out_length 仍可能携带
        // 有效数据；既不能一律丢弃，也不能一律当作成功。
        // ----------------------------------------------------
        if (rc == ESP_OK) {

            if (got > 0) {
                _statReadOk++;
            } else {
                _statTimeout++;
            }
        } else if (rc == ESP_ERR_TIMEOUT) {

            // 无数据：不是致命错误
            _statTimeout++;
        } else if (rc == ESP_ERR_INVALID_STATE) {

            // _statInvalidState 逐次计（本次返回码确为 INV_STATE）
            _statInvalidState++;

            // 驱动的溢出标志是粘滞的：仅在 adc_digi_start() 中清零，
            // 此后每次读取都返回 INV_STATE。故 _statOverflow 仍按
            // “非 INV_STATE → INV_STATE”的边沿计数（一次溢出事件计一次）。
            if (prevRc != static_cast<uint32_t>(ESP_ERR_INVALID_STATE)) {
                _statOverflow++;
            }
        } else {
            _statOtherErr++;
        }

        // ---- 步骤 1：先处理本次数据 ----
        if (got > 0) {
            processRawChunk(got);
        }

        // ---- 步骤 2：0x103 自愈（必须在数据处理之后）----
        if (rc == ESP_ERR_INVALID_STATE) {

            const esp_err_t rcStop = adc_digi_stop();
            const esp_err_t rcStart = (rcStop == ESP_OK)
                                      ? adc_digi_start()
                                      : ESP_ERR_INVALID_STATE;

            if (rcStop == ESP_OK && rcStart == ESP_OK) {
                _statRecover++;
            } else {
                _statOtherErr++;
            }
        }

        // ---- 步骤 3：结束本圈（读空 / 超时）----
        if (got == 0 || rc == ESP_ERR_TIMEOUT) {
            break;
        }
    }

    // --------------------------------------------------------
    // [OP-4D.4B-A] 空读不重置观测窗口（语义保持）
    //
    // 每圈 readRawBatch() 只推进一次输入率观测；窗口何时作废仍由
    // updateInputRate() 的时间/溢出/积压判据统一裁决。
    // --------------------------------------------------------
    updateInputRate();
}


// ============================================================
// processRawChunk
//
// 处理一次 adc_digi_read_bytes 拿到的有效字节（got > 0）。
// 内容由原 readRawBatch() 的“读到数据”后半段原样搬移，
// 音频算法与全部常数未改动；输入率观测仍由 readRawBatch() 统一调用。
// ============================================================

void MicAdc::processRawChunk(uint32_t got)
{

    // --------------------------------------------------------
    // 读到数据：维护"最近有效数据时刻"（微秒，与 _rateWinStartUs
    // 同源，避免 ms / us 混用）以及窗口内的最大数据间断。
    //
    // 间断必须在刷新 _lastDataUs **之前**计算：阻塞恢复后的第一次
    // 读取会立刻刷新 _lastDataUs，若不先记账，1.8 s 的间断会被
    // "洗掉"，C1 就永远看不到它。
    // --------------------------------------------------------
    {
        const uint32_t nowDataUs = micros();
        const uint32_t gapUs = nowDataUs - _lastDataUs;

        if (gapUs > _winMaxGapUs) {
            _winMaxGapUs = gapUs;
        }
        _lastDataUs = nowDataUs;
    }

    if (got > MIC_DMA_READ_BYTES) {
        got = MIC_DMA_READ_BYTES;
    }

    // 单次读满 = ring 仍有积压（读取被 MIC_DMA_READ_BYTES 限幅）
    if (got >= static_cast<uint32_t>(MIC_DMA_READ_BYTES)) {
        if (_readFullStreak < 0xFFFFFFFFu) {
            _readFullStreak++;
        }
    } else {
        _readFullStreak = 0;
    }

    // --------------------------------------------------------
    // 只处理完整的 4 字节 TYPE2 记录
    // --------------------------------------------------------
    if ((got % 4u) != 0u) {
        _statNonMult4++;
        got -= (got % 4u);
    }

    const uint32_t records = got / 4u;

    for (uint32_t i = 0; i < records; i++) {

        const uint32_t v = _dmaBuf[i];

        // ----------------------------------------------------
        // ESP32-S3 TYPE2（hal/adc_types.h）：
        //   data    : bit[11:0]
        //   reserved: bit12
        //   channel : bit[16:13]
        //   unit    : bit17（0 = ADC1，1 = ADC2）
        //
        // 严禁把 32 位原始字直接当作 ADC 值使用。
        // ----------------------------------------------------

        const uint32_t rawData = v & 0x00000FFFu;
        const uint32_t channel = (v >> 13) & 0x0000000Fu;
        const uint32_t unit    = (v >> 17) & 0x00000001u;

        if (unit != 0u || channel != static_cast<uint32_t>(_chan)) {

            _statInvalidChannel++;
            continue;
        }

        if (rawData > static_cast<uint32_t>(MIC_ADC_MAX_VALUE)) {

            _statInvalidSample++;
            continue;
        }

        _statSamples++;

        processSample(static_cast<int>(rawData));
    }
}


// ============================================================
// processSample
//
// 原 readRawBatch() 中的单样本处理逻辑，算法与参数未改动。
// ============================================================

void MicAdc::processSample(int rawIn)
{
    // --------------------------------------------------------
    // 1) DC 偏置跟踪 + 基础一阶低通（参数与实现沿用原有版本）
    // --------------------------------------------------------

    const int32_t alpha = MIC_LP_ALPHA_FIXED;
    const int32_t oneMinus = 8192 - alpha;

    int raw = rawIn;
    if (raw < 0) raw = 0;
    if (raw > MIC_ADC_MAX_VALUE) raw = MIC_ADC_MAX_VALUE;

    _dcState += (raw - _dcState) >> MIC_DC_TRACK_SHIFT;

    int32_t centered = raw - _dcState;
    if (centered > 32767) centered = 32767;
    if (centered < -32768) centered = -32768;
    _lastRaw = static_cast<int16_t>(centered);

    int32_t acc = static_cast<int32_t>(_lastRaw) * alpha + _lpState * oneMinus;
    _lpState = acc >> 13;
    if (_lpState > 32767) _lpState = 32767;
    if (_lpState < -32768) _lpState = -32768;

    int32_t in = _lpState;

    // --------------------------------------------------------
    // 2) 抗混叠低通（仅降采样时启用；_aaAlpha == 8192 表示直通）
    //    系数由 applyInputRate() 依实测输入率计算
    // --------------------------------------------------------

    if (_aaAlpha < 8192) {

        const int32_t aaOneMinus = 8192 - _aaAlpha;
        const int32_t aaAcc = in * _aaAlpha + _aaState * aaOneMinus;

        _aaState = aaAcc >> 13;
        if (_aaState > 32767) _aaState = 32767;
        if (_aaState < -32768) _aaState = -32768;

        in = _aaState;

    } else {

        _aaState = in;
    }

    // --------------------------------------------------------
    // 3) 自适应重采样（线性插值，跨 DMA 块相位连续）
    //
    //    _stepQ16 : 每个 16 kHz 输出样本对应的源样本间隔（Q16）
    //               < 65536 → 上采样；> 65536 → 降采样
    //    _relQ16  : 下一个输出点相对"上一个输入样本"的位置（Q16）
    //
    //    每进入一个输入样本，输出所有落在 [prev, cur) 内的点；
    //    相位余数与 _prevIn 跨块保留，不因 DMA 块边界重置，
    //    因此不丢块边界样本、不重复、不无故跳样。
    // --------------------------------------------------------

    if (!_havePrev) {

        _prevIn = static_cast<int16_t>(in);
        _havePrev = true;
        return;
    }

    const int32_t prev = static_cast<int32_t>(_prevIn);
    const int32_t diff = in - prev;

    while (_relQ16 < 65536) {

        // frac = _relQ16 / 65536；用 64 位乘保证 1/65536 样本的插值精度
        const int32_t interpolated = prev + static_cast<int32_t>(
            (static_cast<int64_t>(diff) * static_cast<int64_t>(_relQ16)) >> 16
        );

        pushPcm(interpolated);

        _relQ16 += static_cast<int32_t>(_stepQ16);
    }

    // 转入下一个输入区间（保留相位余数，保证跨块连续）
    _relQ16 -= 65536;

    _prevIn = static_cast<int16_t>(in);
}


// ============================================================
// pushPcm
//
// 软件增益 → 输出 Ring Buffer。
// 满时覆盖最旧样本的策略保持原样，接口未改动。
// ============================================================

void MicAdc::pushPcm(int32_t value)
{
    int32_t amplified = value << MIC_GAIN_SHIFT;
    if (amplified > 32767) amplified = 32767;
    if (amplified < -32768) amplified = -32768;

    const int16_t sample = static_cast<int16_t>(amplified);

    _outRing[_outHead] = sample;
    _outHead++;
    if (_outHead >= MIC_OUT_RING_SAMPLES) {
        _outHead = 0;
    }

    if (_outCount < MIC_OUT_RING_SAMPLES) {

        // 缓冲区还没满
        _outCount++;

    } else {

        // 缓冲区已满：新数据覆盖最旧数据
        _outTail++;

        if (_outTail >= MIC_OUT_RING_SAMPLES) {
            _outTail = 0;
        }
    }

    _statPcmOut++;
}


// ============================================================
// updateInputRate
//
// 输入率观测：墙钟（micros）+ 连续样本计数。
// [OP-4D.4B] 得到的是 **DMA 读取速率 R_read**，
// 它只在无积压、无溢出、无丢样时才等于 ADC 生产速率 R_prod；
// 配置值 MIC_DMA_SAMPLE_HZ 只作为名义值（src=nom）使用，
// 不得表述为实测；也不由 WAV 头 16000 反推。
// ============================================================

void MicAdc::resetRateWindow(uint32_t nowUs)
{
    _rateWinStartUs      = nowUs;
    _rateWinBaseSamples  = _statSamples;
    _rateWinBaseOverflow = _statOverflow;
    _winMaxGapUs         = 0;
}


// [OP-4D.4B.4 D1] 清零连续趋势链。
// 调用点：首次可信估算、快速跟随生效、隔离期入口、
//         以及两类不可信窗口（样本太少 / dt 过短）。
// 语义：任何一个"不可信窗口"或"非同类窗口"出现，都必须让
//       连续同向计数从头开始，避免跨窗口拼接出不存在的趋势。
void MicAdc::resetRateTrend()
{
    _trendDir   = 0;
    _trendCount = 0;
    _trendRefFs = 0;
}


void MicAdc::enterRateQuarantine(uint32_t nowUs, uint32_t durUs)
{
    if (_quarActive == 0u) {
        _rateQuarEnter++;
    }
    _quarActive     = 1u;
    _quarUntilUs    = nowUs + durUs;
    _cleanWinStreak = 0;
    resetRateTrend();
}


void MicAdc::updateInputRate()
{
#if MIC_RESAMPLE_BYPASS_1TO1

    // ========================================================
    // [OP-4D.6A] 1:1 直采旁路（开关见 mic_adc.h
    //            MIC_RESAMPLE_BYPASS_1TO1）
    //
    //   ADC 直接请求 16 kHz，_stepQ16 由构造函数算出 65536 = 1.0，
    //   本函数若照常运行会用墙钟重算 fs 并改写 _stepQ16 / _aaAlpha，
    //   从而破坏 1:1。故在旁路模式下：
    //     - 不做任何输入率估算（_fsInEst 保持名义值 MIC_DMA_SAMPLE_HZ）
    //     - 不调用 applyInputRate()，_stepQ16 恒为 65536、_aaAlpha 恒为 8192
    //     - 不进入 quarantine，不驱动趋势链，不丢弃窗口
    //   原自适应实现完整保留在下方 #else 分支。
    // ========================================================
    _rateSource = static_cast<uint8_t>(MIC_RATE_SRC_NOMINAL);
    return;

#else

    const uint32_t nowUs = micros();

    // ========================================================
    // [OP-4D.4B-B] 初始化：名义比兜底 + 启动隔离期
    //
    // 取得第一个可信窗口之前，step 用名义比
    //   fs_nom = MIC_DMA_SAMPLE_HZ（请求值，**不是**实测值）
    // 启动阶段 DMA 已开始转换但 poll 尚未跑起来，
    // ring 会先积压一段（满容量 4096 样本 ~ 82 ms）；
    // 若首窗立即计时，排空阶段的高速读取会被当成 ADC 生产率，
    // 估算值会被抬高（P1-1 根因）。
    // 因此先置一段启动隔离期，首窗起点必须在隔离期结束之后。
    // ========================================================
    if (_rateInitDone == 0u) {

        _rateInitDone = 1u;
        _lastDataUs   = nowUs;   // 起始视为“数据新鲜”，避免启动期误判停滞

        _fsInEst   = static_cast<uint32_t>(MIC_DMA_SAMPLE_HZ);
        _fsRawLast = static_cast<uint32_t>(MIC_DMA_SAMPLE_HZ);
        _rateSource = static_cast<uint8_t>(MIC_RATE_SRC_NOMINAL);
        _fsClamp = 0u;
        _stepClamp = 0u;
        applyInputRate();

        resetRateWindow(nowUs);
        enterRateQuarantine(nowUs, static_cast<uint32_t>(MIC_RATE_QUAR_START_US));
        return;
    }

    // --------------------------------------------------------
    // 窗口度量（无符号减法在 2^32 回绕点仍给出正确差值）
    // --------------------------------------------------------
    const uint32_t dtUs = nowUs - _rateWinStartUs;
    const uint32_t newSamples =
        static_cast<uint32_t>(_statSamples - _rateWinBaseSamples);

    const bool firstWin = (_rateUpdates == 0u);

    // ========================================================
    // [OP-4D.4B-C / 4B.2 P1-2] 异常识别 → 进入隔离期
    //
    // 与 4B 的本质区别：4B 只是“丢弃当前窗口”，
    // 下一个窗口立即开始计时，仍处于排空尾段；
    // 尾包高速读取会被当成真实采样率（实测 8448 样本 / 152 ms
    // → 55579 Hz，+11.2%，P1-2）。
    // 现在一旦命中异常就开启一段时长隔离期，
    // 隔离期内：数据**照常进入音频处理**（processSample 不受影响），
    // 但不更新任何估算；隔离结束后还要重新凑满一个
    // 可信窗口才恢复动态估算。
    // ========================================================
    const uint32_t stallUs = nowUs - _lastDataUs;
    const bool stall = (stallUs > static_cast<uint32_t>(MIC_RATE_MAX_GAP_US))
        || (_winMaxGapUs > static_cast<uint32_t>(MIC_RATE_MAX_GAP_US));
    const bool overflowed = (_statOverflow != _rateWinBaseOverflow);
    const bool backlog =
        (_readFullStreak >= static_cast<uint32_t>(MIC_RATE_BACKLOG_FULL_STREAK));

    if (stall) {

        if (newSamples >= static_cast<uint32_t>(MIC_RATE_WIN_MIN_SAMPLES)) {
            _rateWinDrops++;
        }
        enterRateQuarantine(nowUs, static_cast<uint32_t>(MIC_RATE_QUAR_US));
        resetRateWindow(nowUs);
        return;
    }

    if (overflowed) {

        if (newSamples >= static_cast<uint32_t>(MIC_RATE_WIN_MIN_SAMPLES)) {
            _rateWinDrops++;
        }
        enterRateQuarantine(nowUs, static_cast<uint32_t>(MIC_RATE_QUAR_US));
        resetRateWindow(nowUs);
        return;
    }

    if (backlog) {

        // 连续读满 = ring 仍有积压，此刻的读取速率由读取节奏决定，
        // **不能**冒充 ADC 生产速率；也不能仅凭 fullStreak 归零就认定排空。
        if (newSamples >= static_cast<uint32_t>(MIC_RATE_WIN_MIN_SAMPLES)) {
            _rateWinDrops++;
        }
        enterRateQuarantine(nowUs, static_cast<uint32_t>(MIC_RATE_QUAR_US));
        resetRateWindow(nowUs);
        return;
    }

    // ========================================================
    // [OP-4D.4B.2 P1-2] 隔离期状态机
    // ========================================================
    if (_quarActive != 0u) {

        // int32 相减处理 micros() 71.6 min 回绕
        if (static_cast<int32_t>(nowUs - _quarUntilUs) < 0) {
            return;   // 隔离期内：不更新估算，窗口继续累积
        }

        _quarActive = 0u;
        _rateQuarEnd++;

        // 以“隔离结束时刻”为新窗口起点：
        // 绝不让窗口跨越恢复瞬间（尾包永远落在隔离期内）
        resetRateWindow(nowUs);
        return;
    }

    // ========================================================
    // [OP-4D.4B.2 P1-1] 首窗：样本数 AND 观测时长双门槛
    //
    // 4B 首窗只要 1024 样本（50 kHz 下 20.5 ms），正好与排空尾包重叠。
    // 现在要求至少 MIC_RATE_FIRST_MIN_US = 100 ms 的观测时长
    // **且** 至少 MIC_RATE_FIRST_MIN_SAMPLES 个样本。
    // 100 ms 内的正式计时起点已在启动隔离期之后，
    // 因此 50000 Hz 下 5000 样本 / 100 ms 的相位误差 < 0.05%（~25 Hz）。
    // 不满足时不会重置窗口（否则低到 2 kHz 的真实输入会永远凑不满），
    // 只是继续等待，期间继续用名义值 50000 Hz。
    // ========================================================
    if (firstWin) {

        if (newSamples < static_cast<uint32_t>(MIC_RATE_FIRST_MIN_SAMPLES)) {
            return;
        }
        if (dtUs < static_cast<uint32_t>(MIC_RATE_FIRST_MIN_US)) {
            return;
        }

    } else {

        const uint32_t winTargetUs = static_cast<uint32_t>(MIC_RATE_WIN_US);

        if (newSamples < static_cast<uint32_t>(MIC_RATE_WIN_SAMPLES)
            && dtUs < winTargetUs) {
            return;
        }

        // 样本下限：时间到了但样本太少 → 测量不可信，丢弃重建
        if (newSamples < static_cast<uint32_t>(MIC_RATE_WIN_MIN_SAMPLES)) {

            _rateWinShort++;
            // [OP-4D.4B.4 D1] 不可信窗口（时间到了但样本太少）：中断连续趋势链
            resetRateTrend();
            resetRateWindow(nowUs);
            return;
        }

        // 时间过短：micros 量化误差与批次相位误差过大
        if (dtUs < static_cast<uint32_t>(MIC_RATE_MIN_DT_US)) {

            // [OP-4D.4B.4 D1] 不可信窗口（观测时长过短）：中断连续趋势链
            resetRateTrend();
            resetRateWindow(nowUs);
            return;
        }
    }

    // ========================================================
    // [OP-4D.4B.2 P1-4] 估算值与限幅状态
    //
    // fs = samples / dt，64 位中间量：
    //   newSamples <= 2^32-1，newSamples * 1e6 <= 4.3e15 << 1.8e19（uint64 上限）
    // fs 与 step 的上下限已在头文件与 static_assert 中统一，
    // 超范围时**明确限幅并标记**（_rng++ / clp=…），不再静默使用。
    // ========================================================
    const uint32_t fsRaw = static_cast<uint32_t>(
        (static_cast<uint64_t>(newSamples) * 1000000ULL)
        / static_cast<uint64_t>(dtUs)
    );

    _fsRawLast = fsRaw;

    uint32_t fs = fsRaw;
    uint8_t fsClamp = 0u;

    if (fs < static_cast<uint32_t>(MIC_FS_IN_EST_MIN_HZ)) {
        fs = static_cast<uint32_t>(MIC_FS_IN_EST_MIN_HZ);
        fsClamp = 1u;
    } else if (fs > static_cast<uint32_t>(MIC_FS_IN_EST_MAX_HZ)) {
        fs = static_cast<uint32_t>(MIC_FS_IN_EST_MAX_HZ);
        fsClamp = 2u;
    }

    if (fsClamp != 0u) {
        _rateWinRange++;
    }
    _fsClamp = fsClamp;

    // ========================================================
    // [OP-4D.4B.2 P1-3] 估算更新策略
    //
    // 数学依据：fs = N*1e6/dt，N 为计数（无误差），
    //   dt 的误差上限 ± 1 us + 1 个批次相位（1024 样本一块）。
    //   计数误差极小（N 精确，dt 仅 micros 量化 1 us，8192 样本窗口下 < 0.001%），
    //   但批内残留相位不可忽略：窗口收尾时最多 256 样本尚未交付，
    //   单窗随机偏差可达 ±256/8192 = ±3.1%（首窗 N=5000 时 ±5.1%）。
    //   → 1/4 EMA 仍明显过量平滑：
    //     残余偏差每窗乘 3/4，从 3.79 倍偏差（50000 vs 13192）降到 5%
    //     需 log(0.05/2.79)/log(0.75) ≈ 13 个窗口 ≈ 2.1 s（与 P1-3 实测 0.82~2.1 s 一致）。
    //
    // 策略：
    //   1) 首次可信估算：直接赋值（不平滑，快速初始化）
    //   2) 稳态 |偏差| < 2%：1/4 EMA（抑制 step 抖动，听感稳定）
    //   3) 连续 3 个窗口同向偏离 >= 2% 且彼此相差 < 1%：判定为真实变化，
    //      直接跟随；一致性判据压制 ±3.1% 批内残留噪声的串通触发，
    //      真实阶跃（50000 -> 13192）每窗彼此相差 < 0.1%，可立即满足。
    //   4) 不可信 / 隔离期窗口：不更新 _fsInEst，也不更新 fsApplied
    // ========================================================
    if (firstWin) {

        _fsInEst = fs;
        resetRateTrend();

    } else {

        const uint64_t diff = (fs >= _fsInEst)
            ? static_cast<uint64_t>(fs - _fsInEst)
            : static_cast<uint64_t>(_fsInEst - fs);

        // PCT 常量单位为 0.01%，两侧同乘 10000 => diff/fs >= 200/10000 = 2.00%
        const bool significant =
            (diff * 10000ULL)
            >= (static_cast<uint64_t>(_fsInEst)
                * static_cast<uint64_t>(MIC_RATE_TREND_DEV_PCT));

        // [OP-4D.4B.4 D1] 参与趋势链的窗口必须同时满足：
        //   (a) 本窗 raw 估算未超界被钳制（采样率异常窗口不参与趋势）
        //   (b) 与 _fsInEst 的偏离 >= MIC_RATE_TREND_DEV_PCT（2.00%）
        if ((significant) && (fsClamp == 0u)) {

            const int8_t dir = (fs > _fsInEst) ? 1 : -1;

            // [4B.2 自检补强] 一致性判据
            //
            // DMA 每批交付 256 样本（MIC_DMA_INTR_BYTES = 1024 B），窗口收尾时残留
            // 未交付批次最多 256 样本，使单窗原始估算产生 ±256/N 的随机偏差：
            // N = 8192 时 ±3.1%，首窗 N = 5000 时 ±5.1%。该量级远大于 2.00% 阈值，
            // 若只看"同向 3 窗"，噪声可能串通触发快速跟随，让 step 跟随噪声尖峰跳变。
            // 故额外要求连续计入趋势的窗口彼此相差 < 1.00%（真实阶跃变化稳定，
            // 噪声尖峰不会连续落在 1% 带内），否则视为抖动、重新计数。
            const bool consistent =
                (_trendCount > 0u)
                && (dir == _trendDir)
                && (_trendRefFs != 0u)
                && ((static_cast<uint64_t>(
                        (fs > _trendRefFs) ? (fs - _trendRefFs) : (_trendRefFs - fs))
                     * 10000ULL)
                    <= (static_cast<uint64_t>(_trendRefFs) * 100ULL));  // 1.00%

            if (consistent) {
                if (_trendCount < 0xFFFFu) {
                    _trendCount++;
                }
            } else {
                _trendDir = dir;
                _trendCount = 1;
            }

            _trendRefFs = fs;

        } else {

            // [OP-4D.4B.4 D1] 本窗不构成同向趋势链的一环
            //（偏离 < 2.00% 或 raw 超界），连续趋势中断，计数清零重计。
            // 4B.2 此处原为无条件 `_trendCount = 0;`，位于 858/862 自增之后，
            // 使 _trendCount 永远无法达到 MIC_RATE_TREND_WINS，
            // 快速跟随分支成为死代码（4B.3 审查 D1）。
            resetRateTrend();
        }

        if (_trendCount >= static_cast<uint32_t>(MIC_RATE_TREND_WINS)) {

            // 连续同向明显偏离 → 快速跟随
            _fsInEst = fs;
            resetRateTrend();

        } else {

            // 稳态：1/4 EMA
            _fsInEst = static_cast<uint32_t>(
                (static_cast<uint64_t>(_fsInEst) * 3ULL
                 + static_cast<uint64_t>(fs)) / 4ULL
            );
        }
    }

    _rateSource = static_cast<uint8_t>(MIC_RATE_SRC_ESTIMATED);
    _rateUpdates++;
    _cleanWinStreak++;

    resetRateWindow(nowUs);

    // --------------------------------------------------------
    // 应用：首测必应用；此后 step 变化 >= 1.5% 才重算
    // --------------------------------------------------------
    const uint32_t stepNew = static_cast<uint32_t>(
        (static_cast<uint64_t>(_fsInEst)
         * static_cast<uint64_t>(MIC_RESAMPLE_Q16))
        / static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ)
    );

    const uint64_t stepDiff = (stepNew > _stepQ16)
        ? static_cast<uint64_t>(stepNew - _stepQ16)
        : static_cast<uint64_t>(_stepQ16 - stepNew);

    // 同理：150 (1.50%) => stepDiff/step >= 150/10000 = 1.50%
    const bool stepChanged =
        (stepDiff * 10000ULL)
        >= (static_cast<uint64_t>(_stepQ16)
            * static_cast<uint64_t>(MIC_RATE_STEP_DEADBAND_PCT));

    if (firstWin || stepChanged) {
        applyInputRate();
    }
#endif  // MIC_RESAMPLE_BYPASS_1TO1
}


// ============================================================
// applyInputRate
//
// 由实测输入率推导重采样步进与抗混叠系数。
// step = fs_in / 16000（Q16）；fs_in > 16000 时启用抗混叠。
// ============================================================

void MicAdc::applyInputRate()
{
    uint32_t step = static_cast<uint32_t>(
        (static_cast<uint64_t>(_fsInEst) * static_cast<uint64_t>(MIC_RESAMPLE_Q16))
        / static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ)
    );

    // [OP-4D.4B.2 P1-4] step 限幅明确标记（正常情况下不会触发：
    // fs 上下限已与 step 上下限同源，这里是最后一道安全网）
    uint8_t stepClamp = 0u;

    if (step < static_cast<uint32_t>(MIC_STEP_Q16_MIN)) {
        step = static_cast<uint32_t>(MIC_STEP_Q16_MIN);
        stepClamp = 1u;
    } else if (step > static_cast<uint32_t>(MIC_STEP_Q16_MAX)) {
        step = static_cast<uint32_t>(MIC_STEP_Q16_MAX);
        stepClamp = 2u;
    }

    _stepClamp = stepClamp;
    _stepQ16 = step;

    if (_fsInEst > static_cast<uint32_t>(MIC_TARGET_SAMPLE_HZ)) {

        // 一阶低通：a = 1 - exp(-2 * pi * fc / fs)，定点到 8192
        const float omega =
            6.28318530718f * static_cast<float>(MIC_AA_CUTOFF_HZ)
            / static_cast<float>(_fsInEst);

        float a = 1.0f - expf(-omega);
        if (a < 0.01f) a = 0.01f;
        if (a > 1.0f) a = 1.0f;

        int32_t ai = static_cast<int32_t>(a * 8192.0f + 0.5f);
        if (ai > 8191) ai = 8191;
        if (ai < 82) ai = 82;

        _aaAlpha = ai;

    } else {

        // 上采样 / 等采样：不叠加额外低通，避免损伤语音频段
        _aaAlpha = 8192;
    }
}


// ============================================================
// logDmaStats
//
// 低频输出（周期 MIC_DMA_STAT_LOG_MS），不每块打印。
// ============================================================

void MicAdc::logDmaStats()
{
    const uint32_t nowMs = millis();

    if (nowMs - _statLastLogMs < MIC_DMA_STAT_LOG_MS) {
        return;
    }

    _statLastLogMs = nowMs;

    Serial.printf(
        "[mic] dma ok=%u timeout=%u inv_state=%u ovf=%u non4=%u bad_ch=%u bad_sample=%u other=%u samples=%u dc=%ld pcm=%u fs_in=%u step=%u recover=%u maxgap_us=%u\n",
        static_cast<unsigned>(_statReadOk),
        static_cast<unsigned>(_statTimeout),
        static_cast<unsigned>(_statInvalidState),
        static_cast<unsigned>(_statOverflow),
        static_cast<unsigned>(_statNonMult4),
        static_cast<unsigned>(_statInvalidChannel),
        static_cast<unsigned>(_statInvalidSample),
        static_cast<unsigned>(_statOtherErr),
        static_cast<unsigned>(_statSamples),
        static_cast<long>(_dcState),
        static_cast<unsigned>(_statPcmOut),
        static_cast<unsigned>(_fsInEst),
        static_cast<unsigned>(_stepQ16),
        static_cast<unsigned>(_statRecover),
        static_cast<unsigned>(_pollMaxGapUs)
    );

    // [OP-4D.6B] maxgap 每输出一行后清零；语义为“与上一行之间的最大间隔”
    _pollMaxGapUs = 0;

    // --------------------------------------------------------
    // [OP-4D.4B-D] 观测窗口与三速率分层（新增独立行，既有字段语义不变）
    //
    //   fs_nom : MIC_DMA_SAMPLE_HZ，ADC 配置请求值（名义值，非实测）
    //   fs_est : 观测器给出的 DMA 读取速率 R_read，**不是** ADC 生产速率
    //            （仅在无积压、无溢出时 R_read ≡ R_prod）
    //   fs_app : 由 _stepQ16 反推的重采样器实际采用率（真正作用于输出）
    //   upd    : _rateUpdates，若长期为 0 即"自适应从未生效"
    //   win_s / win_us : 当前窗口累计样本数与墙钟，用于判断窗口是否被清空
    //   full   : 连续读满次数（ring 积压代理指标；SDK 无可读字节接口）
    //   drop / short : 窗口被丢弃 / 样本不足下限的次数
    //   stale  : 最近一次读到数据的距今毫秒数（识别停滞）
    // --------------------------------------------------------
    {
        const uint32_t nowUs = micros();

        const uint32_t winS =
            static_cast<uint32_t>(_statSamples - _rateWinBaseSamples);
        const uint32_t winUs =
            static_cast<uint32_t>(nowUs - _rateWinStartUs);
        const uint32_t staleMs =
            static_cast<uint32_t>((nowUs - _lastDataUs) / 1000u);
        const uint32_t fsApp = static_cast<uint32_t>(
            (static_cast<uint64_t>(_stepQ16)
             * static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ))
            / static_cast<uint64_t>(MIC_RESAMPLE_Q16)
        );

        // [OP-4D.4B.2] 隔离期剩余时长与限幅状态文本
        uint32_t qms = 0u;
        if (_quarActive != 0u) {
            const int32_t left = static_cast<int32_t>(_quarUntilUs - nowUs);
            qms = (left > 0) ? static_cast<uint32_t>(left / 1000) : 0u;
        }

        const char *clampStr = "none";
        if (_stepClamp == 1u) {
            clampStr = "step_lo";
        } else if (_stepClamp == 2u) {
            clampStr = "step_hi";
        } else if (_fsClamp == 1u) {
            clampStr = "fs_lo";
        } else if (_fsClamp == 2u) {
            clampStr = "fs_hi";
        }

        Serial.printf(
            "[mic] obs rc=0x%x got=%u win_s=%u win_us=%u upd=%u "
            "drop=%u short=%u full=%u stale=%u qar=%u qms=%u "
            "clean=%u trend=%d/%u rng=%u qent=%u qend=%u clp=%s "
            "fs_raw=%u fs_est=%u fs_app=%u src=%s\n",
            static_cast<unsigned>(_lastRc),
            static_cast<unsigned>(_lastGot),
            static_cast<unsigned>(winS),
            static_cast<unsigned>(winUs),
            static_cast<unsigned>(_rateUpdates),
            static_cast<unsigned>(_rateWinDrops),
            static_cast<unsigned>(_rateWinShort),
            static_cast<unsigned>(_readFullStreak),
            static_cast<unsigned>(staleMs),
            static_cast<unsigned>(_quarActive),
            static_cast<unsigned>(qms),
            static_cast<unsigned>(_cleanWinStreak),
            static_cast<int>(_trendDir),
            static_cast<unsigned>(_trendCount),
            static_cast<unsigned>(_rateWinRange),
            static_cast<unsigned>(_rateQuarEnter),
            static_cast<unsigned>(_rateQuarEnd),
            clampStr,
            static_cast<unsigned>(_fsRawLast),
            static_cast<unsigned>(_fsInEst),
            static_cast<unsigned>(fsApp),
            (_rateSource == static_cast<uint8_t>(MIC_RATE_SRC_ESTIMATED))
                ? "est" : "nom"
        );
    }

}



// ============================================================
// poll
// ============================================================

void MicAdc::poll()
{
    if (!_started) {
        return;
    }

    // --------------------------------------------------------
    // DMA 未启动或启动失败：
    // 不采集、不重试、不阻塞主循环
    // --------------------------------------------------------

    if (!_dmaStarted) {
        return;
    }

    const uint32_t now = micros();

    if (now - _lastPollUs < MIC_POLL_US) {
        return;
    }

    _lastPollUs = now;

    // --------------------------------------------------------
    // [OP-4D.6B] 相邻两次 poll 的间隔观测（micros）
    //
    // 首圈只记录基准，不计入 maxgap（否则会把 begin 以来的时间算进去）。
    // --------------------------------------------------------
    if (_pollGapInit != 0u) {

        const uint32_t pollGapUs = now - _lastPollEnterUs;

        if (pollGapUs > _pollMaxGapUs) {
            _pollMaxGapUs = pollGapUs;
        }
    } else {
        _pollGapInit = 1u;
    }

    _lastPollEnterUs = now;

    // 每次 poll 最多连读 MIC_DMA_READ_LOOP_MAX 个数据块
    readRawBatch();

    logDmaStats();
}



// ============================================================
// available
// ============================================================

bool MicAdc::available() const
{
    return _outCount > 0;
}


// ============================================================
// read
// ============================================================

size_t MicAdc::read(
    int16_t *buf,
    size_t max_samples)
{
    if (buf == nullptr ||
        max_samples == 0 ||
        _outCount == 0) {

        return 0;
    }

    size_t take =
        (_outCount < max_samples)
            ? _outCount
            : max_samples;

    // --------------------------------------------------------
    // 从最旧数据开始读取
    // --------------------------------------------------------

    size_t tail = _outTail;

    size_t space =
        MIC_OUT_RING_SAMPLES - tail;

    size_t first =
        (take < space)
            ? take
            : space;

    memcpy(
        buf,
        &_outRing[tail],
        first * sizeof(int16_t)
    );

    // --------------------------------------------------------
    // 如果跨越 Ring 尾部
    // --------------------------------------------------------

    if (take > first) {

        const size_t rest =
            take - first;

        memcpy(
            buf + first,
            &_outRing[0],
            rest * sizeof(int16_t)
        );
    }

    // --------------------------------------------------------
    // 更新读指针
    // --------------------------------------------------------

    tail += take;

    if (tail >= MIC_OUT_RING_SAMPLES) {
        tail -= MIC_OUT_RING_SAMPLES;
    }

    _outTail = tail;

    _outCount -= take;

    return take;
}


// ============================================================
// clear
//
// 丢弃当前 Ring Buffer 中已经缓存的所有 PCM。
// 不停止 ADC，也不触碰 DMA ring buffer。
// ============================================================

void MicAdc::clear()
{
    _outHead = 0;
    _outTail = 0;
    _outCount = 0;
}
