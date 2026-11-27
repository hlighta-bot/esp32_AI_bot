# OP-4D.3A 录音重采样链路只读审计报告

- 项目：`/home/hqb/projects/esp32-voice-ai`
- 阶段：OP-4D.3A（重采样链路只读审计）
- 日期：2026-11-24
- 审计对象：`firmware/esp32/src/audio/mic_adc.cpp`、`mic_adc.h`、`mic_uploader.cpp`、`mic_uploader.h`、`vad/energy_vad.cpp`、`config/device_config.cpp/.h`、`main.cpp`、`pc/voice_pipeline.py`、`pc/wifi_server.py`、`pc/config.py`
- 前置报告：`OP4D_0_AUDIO_TIMEBASE_VAD_READONLY_REPORT.md`、`OP4D_1_SERIAL_READONLY_REPORT.md`、`OP4D_2B_VAD_PCM_TRUNCATION_AUDIT.md`

## 0. 审计边界声明

本阶段**全程只读**：

- 未修改任何源码、配置、NVS 取值（`_silenceMs` 相关代码保持现状，未写入 1200 或其它值）；
- 未编译、未烧录、未复位；
- **未进行任何硬件操作**（未打开串口、未上电、未采集日志、未访问设备）；
- 未修改、未重生成、未删除任何 WAV 文件；
- 未做任何 Git 写操作，工作区未提交改动完整保留。

本报告中的所有"运行时数值"（ADC 实际转换率、`_statSamples` 观测值、NVS 实际生效值）均来自**既有观测或代码推理**，本阶段无法现场复核，已在结论中逐项标注分级。

结论分级口径：

| 分级 | 含义 |
|---|---|
| 已证实 | 由源码逐行确认，或由算术/既有落盘数据直接证明 |
| 有较强证据 | 源码路径 + 数值关系高度吻合，缺一项运行时直接观测 |
| 推断 | 逻辑自洽但缺少独立证据链 |
| 未知 | 当前只读条件下无法确定，需运行时观测 |

---

## 1. 结论摘要（先给结论）

| 编号 | 结论 | 分级 |
|---|---|---|
| C1 | `processSample()` 的"重采样"是**零阶保持抽取器（decimation + nearest）**：整数相位累加器每输入样本加 20971，跨过 65536 才输出 1 个样本，输出值直接取当前低通值，**无插值** | 已证实 |
| C2 | `phaseStep=20971` 对应比例 `20971/65536 = 0.3199921`，即**固定 0.32 倍降采样**；代码注释明确假定 ADC = 50000 Hz | 已证实 |
| C3 | 该结构**每输入样本最多产出 1 个输出**（`if` 单次递减，非 `while`），因此**在结构上不可能完成上采样**；任何"输出率 > 输入率"的目标都无法由当前算法达成 | 已证实 |
| C4 | 理论输出率 `f_PCM = f_in × 0.3199921`。若 `f_in = 50000` 则 `f_PCM = 15999.6 ≈ 16 kHz`（设计意图成立）；若 `f_in = 13192.5` 则 `f_PCM = 4221.5 ≈ 4221`（与任务给定的 4221 samples/s 完全吻合） | 已证实（算术） |
| C5 | 因此 **"4221" 不是重采样算法的 bug，而是"输入率只有约 13.2 kHz"的直接后果**：重采样忠实地把 13.2 kHz 压到 4.22 kHz | 已证实（算术一致性） |
| C6 | PCM 以 4221 Hz 产出，却被封装成 **16000 Hz 的 WAV**（`pc/voice_pipeline.py:33` `pcm_to_wav(... sample_rate=16000)`、`pc/config.py:235` `RECORD_SAMPLE_RATE=16000`），导致**时长压缩为 26.4%、播放速度 ×3.79、音调 +23.1 半音（约 +1.92 个八度）** | 已证实 |
| C7 | 除速率失真外，还存在**SPEAK 状态的匀速丢样**：`uploadBuffer` 满块时被截断的尾部样本（`mic_uploader.cpp:694-710`）**没有回填**，按 512 样本读块估算丢样率 0~21.9%（平均约 10%~20%），会啃掉音节 | 有较强证据（代码路径已确证，丢样比例依赖运行时 `n`） |
| C8 | `_silenceMs` 被 `begin()` 无条件覆盖（`energy_vad.cpp:66`），构造函数里的 `1200`（`:52`）**永远不生效**；实际生效值 = NVS `vad_sil` 或默认 `DEFAULT_VAD_SIL_MS=700` | 已证实 |
| C9 | NVS 缺键时 `prefs.getInt(key)` 返回 **0**（`device_config.cpp:240-242` 未传默认值）→ `_silenceMs=0` 会立即判 END；但只有在 `cfg_ver == CFG_VER(1)` 命中时才走该路径 | 已证实（代码）/ 未知（实际 NVS 内容） |
| C10 | Ring Buffer 满时覆盖最旧（`mic_adc.cpp:436-449`），在 4221 Hz 下 4096 样本 ≈ 970 ms 缓冲；触发条件为消费停滞，正常主循环不触发 | 已证实 |
| C11 | TCP 发送**有完整性检查**（`sendRecChunk` 校验 `write()` 返回值，`mic_uploader.cpp:290/298`），不会把"部分发送"当成功；但失败即丢弃整段 session，无重传 | 已证实 |
| C12 | `_waitingForPlayback` 期间**持续丢弃麦克风数据**（`:406-410` → `discardMicSamples()`），无超时兜底；对"内容失真"无直接贡献，但会在播放结束后吞掉用户首音 | 已证实（机制）/ 有较强证据（首音丢失） |
| C13 | "只听到今怎"的首要原因是 **C6 的 3.79 倍速率/音调失真**（ASR 面对加速+升调的语音只能解出零散音节），次要原因是 **C7 的匀速丢样** | 有较强证据 |

**一句话根因**：`phaseStep=20971` 把"ADC 输入率 = 正好 50000 Hz"写死，而实际进入 `processSample()` 的样本率只有约 13192.5 Hz（配置值的 26.4%）；输出率随之掉到 4221 Hz，但 WAV 头仍宣称 16000 Hz —— 于是同一段语音被"压短 3.79 倍、升调 23 个半音"送进 Whisper，再叠加 SPEAK 状态的截断丢样，最终只识别出零星字。

---

## 2. 五个采样率概念（严格区分 + 证据）

| # | 概念 | 本工程取值 | 代码/配置位置 | 分级 | 说明 |
|---|---|---|---|---|---|
| ① | **配置采样率**（向驱动申请的 ADC 率） | `50000` | `mic_adc.h` `MIC_ADC_SAMPLE_HZ=50000`、`MIC_DMA_SAMPLE_HZ=50000`；`mic_adc.cpp:190` `cfg.sample_freq_hz = MIC_DMA_SAMPLE_HZ`；`begin()` 打印 `fs=50000` | 已证实 | 只是一个"请求值"，不等于硬件真实转换率 |
| ② | **DMA 实际转换率**（硬件真正产出的记录/s） | **未知**；由 4221 反推 ≈ **13192.5 记录/s** | 无直接代码可证；只能由 `_statSamples` 增量/时间或 DMA 日志 `ok=/ovf=` 观测 | **未知**（推断 13192.5） | 关键未知量。可能是 SAR 分频降档，也可能是 DMA ring 溢出丢块 |
| ③ | **应用层处理率**（`_statSamples` 计数率 = 进入 `processSample()` 的样本率） | **≈ 13192.5 samples/s**（任务给定观测） | `mic_adc.cpp:314` `_statSamples++`；`logDmaStats()` 每 30 s 打印 `samples=` | 有较强证据（既有观测） | `_statSamples` 语义 = **成功解析的 TYPE2 记录数**，非"总样本数"，更非硬件产生数 |
| ④ | **PCM 输出率**（写入 `_outRing` 的样本率） | 理论 `13192.5 × 0.3199921 = 4221.5` **≈ 4221 samples/s** | `mic_adc.cpp:402-406`（累加/判阈）、`:428`（写入） | 已证实（算术）/ 有较强证据（与实际吻合） | 该值决定 WAV 播放速度 |
| ⑤ | **WAV 声明率**（PC 落盘头里的 rate） | `16000` | `pc/voice_pipeline.py:33` `pcm_to_wav(pcm_bytes, sample_rate=16000, ...)` → `:49` `w.setframerate`；`pc/config.py:235` `RECORD_SAMPLE_RATE = 16000`；`pc/wifi_server.py:865` 计算时长也用该常量 | 已证实 | 声明率与实际率的比值 = 播放速度倍率 |

### 2.1 五者之间的代数关系

```
f④ = f③ × (20971 / 65536)              # 抽取比固定 0.3199921
播放速度倍率 = f⑤ / f④ = 16000 / 4221.5 = 3.7902
播放时长比   = f④ / f⑤ = 26.38 %
音调升高     = 12 × log2(3.7902) = 23.07 半音 ≈ +1.92 个八度
```

**务必不要混用**：

- `0.3199921` 是 **PCM 样本数量比例**（输入→输出），与播放速度无关；
- `3.7902` 是 **WAV 播放速度比例**（声明率/实际率），与抽取比无关；
- VAD 的 `silenceMs`/`minVoiceMs` 走 `millis()` **墙钟**（`energy_vad.cpp:168`、`:243`），比例恒为 1，与上面两者都无关。

### 2.2 ②"13192.5"的两种可能来源（必须靠观测区分）

| 假说 | 内容 | 若成立的旁证 |
|---|---|---|
| H1：硬件/SAR 分频降档 | 驱动接受 50000，但实际只按 ~13.2 k 转换 | 空闲期与说话期 `samples=` 增量率**都**≈13.2 k/s，且 `ovf=` 不增长 |
| H2：DMA ring 溢出丢块 | 硬件真按 50 k 产出，但主循环阻塞导致 `ESP_ERR_INVALID_STATE` + 丢块，`_statSamples` 只统计到被成功取走的部分 | 空闲期 `samples=` 增量率明显高于说话期；`ovf=`/`inv_state=` 持续增长 |

⚠️ 审查发现：`readRawBatch()` 单次最多读 `MIC_DMA_READ_BYTES=4096` B = **1024 条记录**，`MIC_DMA_READ_TIMEOUT_MS=0`（非阻塞）；`poll()` 节流 `MIC_POLL_US=2000`（`mic_adc.cpp:509-523`）。读取吞吐上限 ≈ 1024/2 ms = 512 k 记录/s，**远高于 50 k，不构成瓶颈**。所以"13.2 k"不能归因于读取能力不足，只能在 H1/H2 之间判定。

---

## 3. `processSample()` 逐行审计

### 3.1 控制流（`mic_adc.cpp:327-455`）

调用点：`readRawBatch()` 的 TYPE2 解析循环内，逐条记录校验 `unit==0 && channel==_chan && rawData<=MIC_ADC_MAX_VALUE(4095)` 通过后（`:314` `_statSamples++`）调用 `processSample(rawData)`。

**每个通过校验的输入样本都完整执行一遍**：钳位 → DC 跟踪 → 去 DC → 一阶低通 → 相位累加 → （条件满足时）增益 + 写 Ring。即**无早退、无抽帧跳过**，低通与 DC 跟踪是"每样本都算"的。

### 3.2 逐段核实

| 行号 | 代码 | 审计结论 |
|---|---|---|
| `:336` | `const uint32_t phaseStep = 20971;` | **函数内局部常量**（非成员、非配置），硬编码，运行期不可变 |
| `:342-345` | `alpha = MIC_LP_ALPHA_FIXED(6554)`，`oneMinus = 8192-6554 = 1638` | 定点 Q13：α = 6554/8192 = **0.80005**，一阶 IIR 系数 |
| `:355-361` | `raw` 钳位到 `[0, 4095]` | 与 12 bit ADC 一致，无越界 |
| `:363` | `_dcState += (raw - _dcState) >> 8` | DC 跟踪，时间常数 ≈ 256 输入样本（@13.2 k ≈ 19.4 ms；@50 k ≈ 5.1 ms） |
| `:369` | `centered = raw - _dcState`，钳位 int16 | 去直流，输出幅度 ≈ ±2048 |
| `:381-390` | `acc = _lastRaw*alpha + _lpState*oneMinus; _lpState = acc >> 13;` | 一阶低通，`_lpState` 为 int32（内部状态不截断，仅输出钳位到 int16） |
| `:402` | `_phaseAcc += phaseStep;` | **uint32** 相位累加器，每输入样本固定 +20971 |
| `:404` | `if (_phaseAcc >= 0x10000)` | **单次 `if`（不是 `while`）** —— 这是"只能降采样"的结构根因 |
| `:406` | `_phaseAcc -= 0x10000;` | 只在跨阈时减一次 65536 |
| `:412-421` | `amplified = _lpState << 1`，钳位 int16 | 软件增益 ×2（`MIC_GAIN_SHIFT=1`），峰值 ≈ ±4096 ≈ **-18 dBFS**，幅度偏低 |
| `:428-449` | `_outRing[_outHead] = sample`；`_outCount` 未满则 ++，满则 `_outTail++`（覆盖最旧） | 环形写，无锁（单线程主循环与 `read()` 同上下文，安全） |

### 3.3 关键算术与类型核查

| 审计项 | 结论 |
|---|---|
| 相位累加器类型 | `uint32_t _phaseAcc`（`mic_adc.h`），范围充裕 |
| 是否会整数溢出 | **不会**。因 `phaseStep(20971) < 0x10000(65536)`，减一次后 `_phaseAcc < 65536`，稳态区间 `[0, 65535]`，再加上 20971 最大 86506，仍在 uint32 内 |
| 精度损失 | 相位分辨率 = 1/65536 输入样本 ≈ 0.015 ms @13.2 k，可忽略；步长量化误差 `0.32 → 0.3199921` = **-0.0025%**，可忽略 |
| 每输入样本产出 | **0 或 1 个**（严格 ≤1），平均 0.32 |
| 是否重复样本 | **不重复**：跨阈时取的 `_lpState` 就是当前（最新）输入样本的低通值，每次跨阈前进 1 个新输入样本 |
| 是否跳样 | **跳样 2/3**：这是抽取的正常行为（decimation），不是缺陷 |
| 输出时刻抖动 | 输出间隔在 3/4 输入样本间摆动（3.125 的整数化），抽样抖动约 ±15.6% 一个输入周期；对 < 1 kHz 语音 SNR 影响小 |
| 有无插值 | **无**。零阶保持：直接用"当前样本"作输出，不取区间中点，不与前一输入样本混合 |
| 有无抗混叠 | 仅有一阶 IIR 低通，`fc = -ln(1-α)·f_in/(2π) = 0.25614 × f_in`：<br>• `f_in=50000` → `fc ≈ 12.8 kHz`（对 16 k 输出的 Nyquist 8 k 而言**偏高，阻带仅 6 dB/oct，抗混叠不足**）<br>• `f_in=13192.5` → `fc ≈ 3.38 kHz`（对 4221 输出的 Nyquist 2.11 k 而言**同样不足**，3.4~6.6 k 能量会折叠到 2.1 k 以下） |
| 是否仅支持降采样 | **是**（见 3.4） |

### 3.4 为什么结构上不可能上采样

要实现 `13.2 k → 16 k`（比例 1.2129 > 1），单输入样本平均需产出 **1.21** 个输出。而当前实现：

```
_phaseAcc += 20971;
if (_phaseAcc >= 65536) { _phaseAcc -= 65536; 输出 1 个; }
```

- 无论 `phaseStep` 取何值（<65536），**每个输入样本最多输出 1 个** → 输出率上限 = 输入率；
- 若把 `phaseStep` 改成 54037（= 13192.5/16000×65536）而不改 `while`，则跨阈需 2 个输入样本才输出 1 个，输出率反而变成 6596/s，更低；
- 即便改成 `while`，因为 `_lpState` 在同一输入样本内是常量，会输出**连续重复值**（阶梯），等效于零阶保持上采样，引入 4.2 k 镜像与"齿音"，音质不可接受。

**结论：当前算法只能降采样，且必须依赖"输入率 > 16000"这一前提。它无法完成 13192.5 → 16000 的正确上采样。**（分级：已证实）

---

## 4. 理论输出率计算与 "≈4221" 验证

### 4.1 公式与代入

```
f_PCM = f_in × phaseStep / 65536
      = f_in × 20971 / 65536
      = f_in × 0.3199920654296875

f_in = 50000.0  → f_PCM = 15999.60   (设计值，误差 -0.0025%，等效 16 kHz 正确)
f_in = 13192.5  → f_PCM =  4221.47   (≈ 4221 samples/s，与任务给定值一致)
```

反推：`f_in = 4221 × 65536 / 20971 = 13192.4`，与 `_statSamples` 观测 13192.5 吻合（差 0.1，属四舍五入）。

### 4.2 一致性校验（三条独立关系同时成立）

| 关系 | 计算 | 结论 |
|---|---|---|
| 抽取比 | 20971/65536 = 0.3199921 | 恒定 |
| 观测/理论 | 13192.5 × 0.3199921 = 4221.5 vs 实测 4221 | 偏差 0.01%，**成立** |
| 播放倍率 | 16000/4221.5 = 3.7902 | WAV 播放加速 3.79 倍 |

因此 **"约 4221 samples/s" 已被验证**（分级：已证实，算术层面）。

### 4.3 这个数值对时间尺度的影响（全部按实际 4221 Hz 折算）

| 逻辑量（按 16 k 名义） | 代码取值 | @4221 Hz 的真实时长 |
|---|---|---|
| pre-roll 250 ms | 4000 样本（`mic_uploader.cpp:34-35`） | **947.6 ms** |
| 上传累积块 100 ms | 1600 样本（`:33`） | **379.1 ms** |
| 单次读块 32 ms | 512 样本（`:495`） | **121.3 ms** |
| 输出 Ring | 4096 样本 | **970.4 ms** |
| VAD 静音判定 700 ms | 墙钟（唯一正确的量） | 700 ms（对应 2955 样本） |

这解释了为什么"250 ms 余量"实际能盖住近 1 秒：pre-roll 被放大了 3.79 倍。它不造成内容丢失，但会让 WAV 前段出现很长静音，并让 ASR 前处理的 50 ms 分段（`voice_pipeline.py:_trim_wav_for_asr`）实际变成 190 ms。

---

## 5. 能否正确上采样到 16 kHz —— 结论与最小可行方案

### 5.1 结论

**不能**（已证实）：当前是固定比例降采样器，无插值、无 `while`、相位步长硬编码，且其正确性完全建立在"ADC 真的 50 kHz"这一未验证假设上。

### 5.2 三条可选路线（含资源与风险）

| 方案 | 做法 | 涉及改动 | 计算量 | RAM | 音质 | S3 实时性 | 风险 |
|---|---|---|---|---|---|---|---|
| **M1 修 DMA（首选）** | 先查清为何实际只有 13.2 k（`ovf`/`inv_state` 是否增长、`sample_freq_hz` 是否被降档）。若修好使真实率回到 50 k，**`phaseStep=20971` 原值即正确，重采样代码一行不用改** | 仅 DMA 配置/主循环阻塞（`mic_adc.cpp` dmaStart、`main.cpp` loop） | 0 | 0 | 最好（接近真 16 k 抽取） | 无影响 | 需硬件在环观测；若硬件上限就是 13.2 k 则无效 |
| **M2 自适应重采样（改动最小且能兜底）** | 运行期用 `_statSamples` 增量/micros 估算 `f_in`（EMA 平滑），令 `phaseStep = round(f_in/16000×65536)`，并把 `if` 改 `while`，同时用上一输入样本做**线性插值** | `mic_adc.cpp:327-455`（processSample 主体）、新增 `_prevLp`、`_phaseStepEff` 两个成员 | 每输入样本 ≤2 次输出 + 1 次乘法插值，@240 MHz 可忽略 | +8 B | 良好（线性插值足够语音） | 无压力（最大 16 k×2 次乘加） | 需要 `f_in` 估计稳定，否则音调缓慢漂移（EMA 时间常数 2~5 s 可接受） |
| **M3 改 WAV 头 / PC 侧重采样** | 把真实率传给 PC，让 PC 重采样到 16 k | PC 协议 + 固件上报率 | PC 侧 | 0 | 取决于插值质量 | — | **明确不建议**：任务已禁止"改 WAV Header 掩盖"，且不解决固件端丢样 |

**推荐顺序：先做 M1 的判据观测（低成本、决定后续），无论观测结果如何都实施 M2 作为兜底**（M2 在 `f_in` 真为 50 k 时会算出 `phaseStep≈20971`，与现状等价，不会变差）。

### 5.3 M2 的最小实现要点（仅说明，不改代码）

1. 新增成员：`int32_t _prevLp`（上一输入样本低通值）、`uint32_t _phaseStepEff = 20971`、`uint32_t _rateWinSamples` / `_rateWinStartMs`。
2. 在 `poll()`/`logDmaStats()` 处每 N 秒（建议 5 s）计算 `f_est = Δ_statSamples × 1000 / Δt_ms`，`EMA: f_est_s = f_est_s×0.8 + f_est×0.2`，`phaseStepEff = (uint32_t)(f_est_s × 65536.0f / 16000.0f + 0.5f)`，限幅到 `[50000, 70000]`（16 k 目标下，输入不允许低于 12.2 k）。
3. `processSample()` 里把 `if` 换 `while (_phaseAcc >= 0x10000)`，循环体内用跨阈位置做 `_prevLp + (cur - _prevLp)×t` 线性插值；每次 `- 0x10000`。
4. 每输入样本末尾 `_prevLp = _lpState;`。
5. Ring 容量匹配：`MIC_OUT_RING_SAMPLES=4096` 在 16 k 下只有 **256 ms**，比现在的 970 ms 短。若 M2 上线后 `sendRecChunk()`（含 `flush()`）阻塞超过 256 ms，就会触发覆盖丢样 → 建议同步把 `MIC_OUT_RING_SAMPLES` 提到 8192（512 ms，+8 KB RAM，S3 可承受），或在 speak 期间放宽 `MIC_POLL_US`。

### 5.4 相位连续性 / 计算量 / RAM / 音质 / 实时性 逐项说明

| 维度 | 说明 |
|---|---|
| 相位连续性 | `_phaseAcc` 为跨调用持久成员（`mic_adc.h`），跨 DMA 块、跨 Ring 读不重置，相位天然连续；M2 只需保证 `phaseStepEff` 更新时**不重置** `_phaseAcc`（平滑切换即可） |
| 计算量 | 16 k 输出、每输入样本 ≤2 输出 × (1 乘 + 2 加) ≈ 每秒 13 k×2×3 ≈ 78 k 次整数运算，S3 @240 MHz 占用 <0.1% |
| RAM | M2 增 8~16 B；Ring 扩容（可选）增 8 KB |
| 音质 | 一阶低通 `fc≈0.256×f_in` 对 16 k 目标仍偏宽（12.8 k vs Nyquist 8 k），若追求音质可级联二阶（α 取两级），但非本阶段必要 |
| S3 实时性 | `poll()` 2 ms 节流下每次读 1024 记录，16 k 输出时 Ring 填充速度 16 k/s，256 ms 缓冲 → 主循环只要每 200 ms 至少跑一次 `run()` 即安全 |
| Ring 容量匹配 | 见 5.3 第 5 点：**必须同步评估**，否则修好采样率反而暴露覆盖丢样 |

---

## 6. 同步排查项（逐项：位置 / 触发条件 / 影响 / 分级）

### 6.1 Ring Buffer 满覆盖最旧

- **位置**：`mic_adc.cpp:428-449`（`_outRing[_outHead]=sample`；满则 `_outTail++`）；`read()` `:548-586`；`clear()` `:610-619`
- **触发条件**：`_outCount` 达到 `MIC_OUT_RING_SAMPLES=4096` 时仍继续写入（消费者停止 970 ms @4221 / 256 ms @16 k）
- **影响**：**静默丢弃最旧音频**，无计数、无日志、无告警 → 表现为"句子中间少一截"且完全不可观测
- **当前是否触发**：正常主循环（`main.cpp:1158 g_mic.poll()` + `:1186 g_uploader.run()`，尾部 `delay(1)`，`mic_uploader.cpp:495` 每轮读 512）消费能力 512 样本/1~3 ms ≫ 4.2 k/s，**稳态不触发**；仅在 `sendRecChunk()` 的 `flush()`、`receiveBytes()` 等阻塞时长超过缓冲时长时触发
- **分级**：已证实（机制）；当前是否发生 → 未知（无日志）

### 6.2 VAD 开始时是否清空 / 遗漏 PCM

- **位置**：`mic_uploader.cpp:568-596`（IDLE → `pushPreRoll`）、`:608-688`（SPEAK 首次排空 pre-roll）
- **机制**：IDLE 期间样本持续写入 `preRollRing`（4000 样本）；SPEAK 首帧一次性 `sendRecChunk` 把 pre-roll 全量发出，随后 `clearPreRoll()`；**不清 `_outRing`，不丢弃当前 `samples`**
- **结论**：起点**无遗漏**（pre-roll 覆盖触发前音频）；但 pre-roll 名义 250 ms 实际 947 ms，会把大量前置静音/环境音一起送出，增加 ASR 噪声与幻觉风险
- **分级**：已证实（无遗漏）；pre-roll 时长失真 → 已证实

### 6.3 VAD 结束时是否漏最后一块

- **位置**：`mic_uploader.cpp:781-895`（`VAD_END` 分支）
- **机制**：`uploadCount > 0` 时发尾块并累加 `_sessionBytes`，随后 `sendReport(total)` → `_waitingForPlayback = true`
- **结论**：**尾块有发送、不遗漏**；但 END 那一帧的 `samples`（≤512，实际 121 ms）**未进入 uploadBuffer**，被直接丢弃（该段属静音，影响可忽略）
- **分级**：已证实（尾块已发）/ 已证实（END 帧样本丢弃，影响可忽略）

### 6.4 `_waitingForPlayback` 是否持续丢样

- **位置**：`mic_uploader.cpp:406-410` → `discardMicSamples()` `:203-222`（`_mic->poll(); _mic->clear();`）；置位 `:930`；解除 `notifyPlaybackDone()` `:118`；冷却 `MIC_PLAYBACK_COOLDOWN_MS=500`（`mic_uploader.h:67`，`mic_uploader.cpp:179`）
- **机制**：播放期间每轮 loop 都"读走一批 + 清空"，**无超时兜底**（若 `PLAY`/`RPTF` 丢失，将永久停留在此状态并持续丢样）
- **影响**：对"内容失真"无直接贡献；但播放/冷却结束后 `_mic->clear()` + `clearPreRoll()` 会**吃掉用户起音**（首字），表现为"开头丢字"
- **分级**：机制已证实；"首音丢失"有较强证据（依赖用户是否在提示音后立刻开口）

### 6.5 TCP 是否只发部分 PCM

- **位置**：`sendRecChunk()` `mic_uploader.cpp:283-303`（`write(header,10) != 10` → false；`write(samples, chunkBytes) != chunkBytes` → false）、`:250-256`（`FRAME_CHUNK_SIZE=4096` 上限，1600 样本=3200 B **不触发截断**）；失败处理 `:670-690`（pre-roll 失败）、`:779-800`（chunk 失败）、`:846-860`（尾块失败）→ 一律**丢弃整个 session**，不发 RPTF
- **结论**：**不存在"部分发送被当作成功"**；但 `WiFiClient::write` 返回值小于请求长度时（TCP 背压/超时）剩余字节不重发，整段作废 → 表现为"整句丢失"，与"只听到今怎"的现象不匹配
- **分级**：已证实

### 6.6 PCM 输出与 VAD 消费速率失配

- **位置**：VAD 窗口固定 512 样本（`mic_uploader.cpp:489-497` + `_vad->update(samples, n, MIC_TARGET_SAMPLE_HZ)` `:552-556`）；VAD 内部计时用 `millis()`（`energy_vad.cpp:168/243`），`sampleRate` 被 `(void)` 忽略（`:108`）
- **失配 1（时基）**：PCM 用样本计数（4221/s），VAD 用墙钟（1/s）→ 两者"时间"不同刻度，`minVoiceMs=200` 在 4221 Hz 下需 2 个窗口（242 ms），响应偏钝但功能正常
- **失配 2（丢样）**：`uploadCount + n > UPLOAD_ACCUM_SAMPLES(1600)` 时只拷 `copyCount = 1600 - uploadCount`，**剩余 `n - copyCount` 样本被直接丢弃，无回填**（`:694-710`、`:778-780`）。按 `n=512` 估算每 4 轮丢 448 样本 → **丢样率 21.9%**；`n` 恰为 400/800/1600 时丢 0；实际 `n` 浮动 → 平均约 10%~20%
- **影响**：**匀速、周期性啃样本** → 语音出现"断续/吞字"，是"只听到今怎"的次要贡献者，且用户把 `silenceMs` 从 700 调到 1200 也无法改善（与静音门限无关）
- **分级**：丢样路径已证实；丢样率有较强证据（依赖运行时 `n` 分布）

### 6.7 其他发现（次要，但影响 ASR 质量）

| 项 | 位置 | 说明 | 分级 |
|---|---|---|---|
| 输出幅度偏低 | `mic_adc.cpp:412` `<< MIC_GAIN_SHIFT(1)` | 12 bit 去 DC 后 ±2048，×2 后峰值 ±4096 ≈ **-18 dBFS**，PC 侧 RMS 偏低；`ASR_PRETRIM_MIN_RMS=260`（`voice_pipeline.py`）可能误裁 | 已证实 |
| DC 跟踪吃低频 | `mic_adc.cpp:363` `>>8` | @13.2 k 时 τ≈19.4 ms，接近语音基频周期（100 Hz=10 ms），会削弱低音区能量，降低 VAD 灵敏度 | 推断 |
| pre-roll 与 END 帧 | 见 6.2 / 6.3 | 时长按 16 k 名义计算，实际放大 3.79 倍 | 已证实 |

---

## 7. `_silenceMs(1200)` 与 NVS 审计

### 7.1 覆盖链（已证实）

```
EnergyVad::EnergyVad()  : _silenceMs(1200)          energy_vad.cpp:52   ← 用户改的 1200 在这里
EnergyVad::begin(rms,min,sil) { _silenceMs = silenceMs; }  energy_vad.cpp:66  ← 无条件覆盖
调用方: main.cpp:902-905  g_vad.begin(cfg.vad_rms, cfg.vad_min_ms, cfg.vad_sil_ms)
cfg 来源: DeviceConfig::begin() → loadFromNVS() 或 loadDefaults()
```

→ **构造函数里的 1200 永远不生效**。`begin()` 在本工程只被 `main.cpp:902` 调用一次，且传入的是配置值。

### 7.2 `cfg.vad_sil_ms` 的两个可能来源（已证实）

| 路径 | 条件 | `vad_sil_ms` 取值 |
|---|---|---|
| `loadFromNVS()` | NVS 存在 `cfg_ver` **且** `== CFG_VER(1)`（`device_config.cpp:60-72`） | `(uint32_t)prefs.getInt("vad_sil")` —— **无默认值参数** |
| `loadDefaults()` | NVS 无 `cfg_ver` 或版本不符 | `DEFAULT_VAD_SIL_MS = 700`（`device_config.h:47`） |

### 7.3 NVS 缺键时 `getInt()` 行为（已证实）

`device_config.cpp:240-242`：

```cpp
_config.vad_rms    = (uint32_t)prefs.getInt(NVS_KEY_VAD_RMS);
_config.vad_min_ms = (uint32_t)prefs.getInt(NVS_KEY_VAD_MIN);
_config.vad_sil_ms = (uint32_t)prefs.getInt(NVS_KEY_VAD_SIL);
```

ESP32 `Preferences::getInt(key)` 在**键不存在**时返回 **0**（无默认值重载）。后果：

- `_silenceMs = 0` → `SPEAK` 状态下第一个"低于 end 阈值"的窗口立即判 `VAD_END`（`energy_vad.cpp:243` `now - _lastVoiceMs >= 0` 恒真）→ 录音只剩触发前后的极短片段；
- 同理 `vad_rms=0`、`vad_min_ms=0` 会使 VAD 一触即发、一触即停。

**但**：`save()`（`device_config.cpp:126-150`）总是同时写入 8 个键，因此"存在 `cfg_ver` 而缺 `vad_sil`"只可能出现在**旧固件保存过配置、新固件新增键**的场景。当前 `CFG_VER=1` 未变，若历史固件同样写全 8 键，则不缺键。

**结论**：`_silenceMs` 实际生效值 = **NVS `vad_sil`（很可能是 700）** 或 **默认 700**，两者都不是 1200（分级：已证实代码路径；实际 NVS 内容 → 未知，需串口 `[vad] END ... silence=` 打印确认）。

### 7.4 `vad_rms` 计算与静音判定方向（已证实）

- 计算：`energy_vad.cpp:110-166`，**AC RMS**（先减窗口均值再平方），uint64 累加，整数二分开方 → 无溢出、无浮点
- 阈值：`_endThreshold = _rmsThreshold × 6 / 10`（`:79-84`），默认 400 → 240；若 NVS 缺键则 0 → 有下限保护
- 方向：`aboveStart = rms >= _rmsThreshold`、`aboveEnd = rms >= _endThreshold`（`:171-177`），**高于阈值 = 有声**，方向正确
- 迟滞：start 400 / end 240，有 160 的迟滞带，合理

⚠️ 但注意：`_silenceMs` 只控制"尾部长短"，**不控制内容完整性**。用户把 700 改 1200 后问题依旧，正是因为：
1. 1200 根本没生效（7.1）；
2. 即便生效，也只会让录音尾部多出 500 ms 静音，对"只听到今怎"（速率失真 + 丢样）毫无改善。

---

## 8. 原因排序（对"说『你好，今天怎么样』只听到『今怎』"的贡献度）

| 排名 | 原因 | 机制 | 贡献度 | 分级 |
|---|---|---|---|---|
| **1** | **速率/音调失真 ×3.79** | 实际 4221 Hz 的 PCM 被标为 16000 Hz：语音被压缩到 26.4% 时长、升调 23 半音。Whisper 对"加速+升调"语音的鲁棒性差，只能抓到少数能量最强的音节 | **决定性** | 有较强证据（数值链完整，缺 WAV 实测比对） |
| **2** | **SPEAK 满块截断丢样（0~21.9%）** | `uploadBuffer` 满块后剩余样本无回填（`mic_uploader.cpp:694-710`），周期性啃掉半块 → 音节碎片化 | **高** | 有较强证据（路径已证实，比例待 `n` 观测） |
| 3 | pre-roll 时长放大 3.79× | 947 ms 前置音频混入，增加噪声/幻觉，但不是"丢字"主因 | 中低 | 已证实 |
| 4 | 输出幅度 -18 dBFS + DC 跟踪吃低频 | ASR 输入偏弱、低音区被削，进一步降低可懂度 | 中低 | 已证实 / 推断 |
| 5 | `_silenceMs` 未生效（1200 无效） | 只影响尾部长短，**不改变内容丢失** | 低（对"丢字"无贡献） | 已证实 |
| 6 | `_waitingForPlayback` 无超时 + 播放后清空 | 可能吞首字；若 PLAY 丢失则永久丢样 | 低~中 | 已证实（机制） |
| 7 | Ring 覆盖最旧 | 仅在长阻塞时触发，无日志 | 低（未证实发生） | 未知 |
| 8 | TCP 部分发送 | 有完整性检查，失败即整段丢弃（表现为整句丢失，非"只听到今怎"） | 低 | 已证实 |

---

## 9. 修改建议（具体到文件与函数）

### 9.1 必做

| # | 文件 / 函数 | 建议 | 说明 |
|---|---|---|---|
| R1 | `mic_adc.cpp` `processSample()`（`:327-455`） | ① `if` → `while`；② 新增线性插值；③ `phaseStep` 由成员变量 `_phaseStepEff` 提供 | 使能正确上/下采样，摆脱"写死 50000" |
| R2 | `mic_adc.cpp` `poll()/logDmaStats()` | 每 5 s 用 `Δ_statSamples/Δt` 估算 `f_in`（EMA 0.2），换算 `_phaseStepEff = f_in×65536/16000`（限幅 50000~70000） | 让算法对"实际率偏离"自愈；若真回到 50 k，算出的值≈20971，与现状等价 |
| R3 | `mic_adc.cpp` `readRawBatch()` / `logDmaStats()` | 已有 `ovf`/`inv_state`/`samples` 三项统计：把 `ovf` 增长升级为显式告警 `[mic] DMA OVERFLOW` | 用于判定 H1/H2（见 2.2） |
| R4 | `mic_uploader.cpp` `SPEAK` 分支（`:694-712`） | 满块发送后把 `samples[copyCount..n-1]` `memmove` 回 `uploadBuffer[0..]` 并设 `uploadCount = n - copyCount`（或改循环 memcpy 直到耗尽） | **消除匀速丢样**，独立于 R1/R2 都该修 |
| R5 | `energy_vad.cpp` + `device_config.h` | 若确需 1200 ms：改 `DEFAULT_VAD_SIL_MS`（`device_config.h:47`）或经 Web 写入 NVS；**不要只改 `EnergyVad` 构造函数** | 否则永远被 `begin()` 覆盖 |
| R6 | `device_config.cpp:240-242` | 改为 `prefs.getInt(key, DEFAULT_xxx)`，并对 0 值做下限钳制（如 `vad_sil < 100 → 700`） | 消除"缺键=0=立即判停"的隐患 |
| R7 | `mic_adc.h` | `MIC_OUT_RING_SAMPLES` 4096 → 8192（+8 KB） | 16 k 输出下缓冲仅 256 ms，需与 R1 同步评估 |

### 9.2 建议

| # | 文件 | 建议 |
|---|---|---|
| R8 | `mic_adc.h` | `MIC_GAIN_SHIFT` 1 → 3（×8，峰值 ±16384 ≈ -6 dBFS）；需同步复核 VAD 阈值 |
| R9 | `mic_adc.cpp` `processSample()` | 一阶低通改二阶（级联相同 α）或让 `MIC_LP_ALPHA_FIXED` 随 f_in 自适应，改善 16 k 抗混叠 |
| R10 | `mic_uploader.cpp:406-410` | `_waitingForPlayback` 增加超时（如 15 s 自动 `notifyPlaybackDone()`），避免永久丢样 |
| R11 | `main.cpp:1150-1186` | 缩短 loop 阻塞路径（`receiveBytes()` 前已用 `available()<4` 门控，保持；`sendRecChunk` 的 `flush()` 可考虑降级为按需） |

### 9.3 明确不建议

- ❌ 把 WAV 头从 16000 改成 4221 "掩盖"问题（只改播放速度，不恢复被丢弃的内容，且与任务边界冲突）；
- ❌ 只调 `silenceMs` / `vad_rms`（与内容丢失无因果关系，已实际验证无效）；
- ❌ 在 PC 侧对 4221→16000 做重采样（只能把"加速语音"拉回原速，但 SPEAK 丢样造成的碎片无法恢复）。

---

## 10. 最小修复方案（不改 WAV Header）

**分三步，先修丢样、再修速率**：

### Step 1（1 处改动，零风险，立即可做）：R4 —— 消除匀速丢样

- 文件：`mic_uploader.cpp`，`SPEAK` 分支满块发送后
- 改法：发送成功后不直接 `uploadCount = 0`，而是把剩余样本前移：

```
残留 = n - copyCount;
if (残留 > 0) { memmove(uploadBuffer, samples + copyCount, 残留 * 2); uploadCount = 残留; }
else uploadCount = 0;
```

- 预期效果：语音不再被周期性"剪断"，即使速率仍失真，ASR 得到的也是一段完整但加速的语音（识别率显著好于碎片）

### Step 2（核心）：R1 + R2 —— 自适应相位步长 + 插值 + while

- 文件：`mic_adc.cpp` `processSample()` + 新增成员
- 关键点：
  1. `while (_phaseAcc >= 0x10000)` 替代 `if`；
  2. 循环体用 `_prevLp`↔`_lpState` 线性插值（插值系数由跨阈位置决定）；
  3. `_phaseStepEff` 由 `_statSamples` 估算的 `f_in` 反推（`f_in×65536/16000`），5 s 平滑一次，更新时不重置 `_phaseAcc`；
  4. 每输入样本末尾 `_prevLp = _lpState`。
- 预期效果：无论 `f_in` 是 13.2 k 还是 50 k，输出恒为 ~16 k，WAV 头 16000 名副其实，播放速度与用户原声一致

### Step 3（可选但推荐）：R7 + R8 —— Ring 扩容 + 增益

- `MIC_OUT_RING_SAMPLES` 8192、`MIC_GAIN_SHIFT` 2~3，保证 16 k 下有 512 ms 缓冲与健康幅度

---

## 11. 验收方法（不需改代码即可先做前 3 项）

| # | 验收项 | 方法 | 判据 |
|---|---|---|---|
| V1 | 判定 H1/H2（ADC 真实率） | 串口观察 `[mic] dma ok=… timeout=… inv_state=… ovf=… samples=…`（每 30 s 一行），分别在**空闲 60 s** 与**持续说话 60 s** 两种状态下取 `samples=` 增量 | 空闲期增量/s ≈ 50 k → H2（溢出丢块）；≈ 13.2 k → H1（硬件率不足）；两状态差异 >30% → H2 |
| V2 | `_silenceMs` 实际生效值 | 串口等 `[vad] END rms=… silence=…ms` 打印 | 打印 1200 → 生效；700 → 仍是默认；0 → NVS 缺键 |
| V3 | PCM 实际率（端到端） | 说一句已知时长的话（如 5 s），读 `[mic] RPTF total=… B` 与 PC 侧 `session end, pcm=… B, ~x.xs` | `实际率 = total_bytes/2 / 说话时长`，应 ≈16 k；当前预期 ≈4.2 k |
| V4 | 速率失真（听感/客观） | 播放落盘 WAV 与用户原声对比；或用 `pc/support/analyze_audio_pitch.py` 比较录音 F0 与实时说话 F0 | 比值应在 0.95~1.05；当前预期 3.79 |
| V5 | 丢样率 | 说话时对比 `Σ SENT samples` 与 `_statSamples` 增量；统计 `[mic] SEND chunk=… samples=…` 分布 | `Σchunk样本 × 3.125` 应 ≈ `_statSamples` 增量；差值即丢样 |
| V6 | Ring 覆盖 | 修好后长时间说话（>60 s）检查 WAV 是否连续（无跳变）+ 无 `[mic] DMA OVERFLOW` | 无跳变、无 OVERFLOW |
| V7 | 修复后验收（金标准） | 说"你好，今天怎么样"5 遍，比较 ASR 输出与 WAV 时长 | 5/5 完整识别；WAV 时长与说话时长偏差 <5%；F0 比 0.95~1.05 |

---

## 12. 未知项清单（需运行时/硬件才能确定）

| # | 未知项 | 为什么只读无法确定 | 需要的观测 |
|---|---|---|---|
| U1 | **ADC DMA 实际转换率** | 无串口、无日志、无硬件操作权限；`_statSamples` 既有观测值同时也能被"溢出丢块"解释 | V1 |
| U2 | `_statSamples ≈ 13192.5` 是否在"说话期间"测得 | 若为空闲期测得，则 H2（说话期更严重）成立 | V1 两状态对比 |
| U3 | `n`（`mic.read` 返回值）的真实分布 | 静态数组上限 512，实返取决于 `_outCount`，无运行时数据 | V5 |
| U4 | NVS `vad_sil` / `vad_rms` 实际存储值 | 只读边界内不访问设备 NVS | V2 |
| U5 | 是否存在 `ovf` / `inv_state` 计数增长 | 同上 | V1 |
| U6 | 现存 WAV 的 F0 与用户原声的实际比值 | 本阶段禁止读取/重生成 WAV | V4 |

---

## 13. 本阶段产出与后续建议

- 本报告：`/home/hqb/projects/esp32-voice-ai/OP4D_3A_RESAMPLER_AUDIT.md`
- 建议下一步（OP-4D.3B）：
  1. 用 V1/V2 在硬件在环条件下拿到 `samples=`、`ovf=`、`silence=` 三项实测，闭合 U1/U4/U5；
  2. 按 Step 1（R4）先修丢样，单独验证听感改善；
  3. 再按 Step 2（R1+R2）修重采样，用 V3/V4/V7 验收。

**本阶段未进行任何硬件操作，未修改任何源代码、配置或 NVS，未触及 WAV 文件与 Git 状态。**
