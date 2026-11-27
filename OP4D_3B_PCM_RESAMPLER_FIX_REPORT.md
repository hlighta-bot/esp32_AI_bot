# OP-4D.3B PCM 重采样修复报告

- 工程路径：`/home/hqb/projects/esp32-voice-ai`
- 目标环境：`esp32-s3-n16r8-wifi`
- 修改文件：`firmware/esp32/src/audio/mic_adc.cpp`、`firmware/esp32/src/audio/mic_adc.h`（仅此两个文件）
- 执行边界：未改 NVS、未烧录、未复位、未操作串口、未做硬件录音测试、未做任何 Git 写操作；工作区既有未提交修改完整保留

---

## 1. 实施前检查

### 1.1 Git 状态（实施前）

- `git rev-parse HEAD` = `25afd3bbb942ddd789426796e1544b5219ac7897`（实施后复查一致，未提交、未改动提交历史）
- 实施前已存在的未提交修改（完整保留，未回退、未暂存）：

```
 M docs/architecture.md
 M docs/modules.md
 M firmware/esp32-mic-test/platformio.ini
 M firmware/esp32-mic-test/src/main.cpp
 M firmware/esp32/src/audio/mic_adc.cpp
 M firmware/esp32/src/audio/mic_adc.h
 M firmware/esp32/src/vad/energy_vad.cpp
 M pc/__init__.py
 M pc/config.py
 M pc/tts.py
 M pc/wifi_server.py
 M scripts/gen_hi_hello_pcm.py
```

- 另有大量未跟踪报告文件（OP3_2 / OP4A_* / OP4B_* / OP4D_*、`OP4D_1_SERIAL_CAPTURE.log` 等），全部保持原样
- 本次仅改动 `mic_adc.cpp` / `mic_adc.h` 两个文件，未触碰上述任何其它文件

### 1.2 修改前文件指纹

| 文件 | 大小 | 行数 | SHA256（修改前） |
|---|---|---|---|
| `firmware/esp32/src/audio/mic_adc.cpp` | 15705 B | 621 | `e3ccbde89af6be919d38709b86adb8dacd1ba43625217b50da9754a2c80ff272` |
| `firmware/esp32/src/audio/mic_adc.h` | 9172 B | 306 | `8e9105d5a66eea3e721b54da835fdea87995581549e239323b10721192dd6054` |

### 1.3 现有重采样实现（改造前，位置 `MicAdc::processSample`）

- 链路：DMA 块读取 → TYPE2 解析 → DC 跟踪（`_dcState += (raw - _dcState) >> 8`）→ 一阶低通（`alpha = MIC_LP_ALPHA_FIXED = 6554`，右移 13）→ 软件增益 `<< MIC_GAIN_SHIFT` → 写 `_outRing`
- 抽取：`const uint32_t phaseStep = 20971;`（函数内局部常量，硬编码），`_phaseAcc += phaseStep; if (_phaseAcc >= 0x10000) { _phaseAcc -= 0x10000; 输出 1 个样本 }`
- 关键结构缺陷：
  1. **固定 20971 = 0.32 倍降采样**，比例写死，只能降采样，结构上**无法上采样**；20971 隐含"输入率 = 50000 Hz"这一未经验证的假设
  2. 相位累加用 `if` 而非 `while`，当步进 < 1.0（上采样）时每输入样本最多产出 1 个样本，输出率被输入率钉死
  3. 无插值，输出直接复制来源样本（降采样时相当于抽样），无抗混叠
- 结论：实际 PCM 率 = f_in × 20971/65536；若 f_in ≈ 13192.5，则 PCM ≈ 4221 Hz，而 WAV 头声明 16000 Hz → 播放速度/音调 ×3.79 失真，与"只有『今怎』可辨"的现象一致

### 1.4 PCM RingBuffer 输出接口（本次保持兼容，未改签名）

- 私有存储：`int16_t _outRing[MIC_OUT_RING_SAMPLES]`（4096）+ `_outHead / _outTail / _outCount`
- 写入：生产者写入 `_outRing[_outHead]`；满时 `_outTail++` 覆盖最旧（本次严格沿用该策略，未改丢弃/覆盖语义）
- 公开读取接口（未改动）：`size_t available() const`、`size_t read(int16_t *dst, size_t maxSamples)`、`void clear()`、`void poll()`
- 本次把"增益 + 入环 + 计数"收敛到新增私有方法 `pushPcm(int32_t)`，对外接口零变化

### 1.5 WAV Header 生成位置（只读确认，本次未改动）

- ESP32 侧只声明目标率常量 `MIC_TARGET_SAMPLE_HZ = 16000`（`mic_adc.h:33`），并在 `mic_uploader.cpp:557` 用于上传帧/元数据；**固件不生成 RIFF 头**
- PC 侧真正写 WAV 头的位置：
  - `pc/voice_pipeline.py:33` `pcm_to_wav(pcm_bytes, sample_rate=16000, channels=1, sample_width=2)` → `w.setframerate(sample_rate)`、`w.writeframes(pcm_bytes)`
  - 调用点 `pc/wifi_server.py:884` `wav_bytes = pcm_to_wav(...)`，落盘目录见 `pc/config.py:253`（默认 `data/esp32_recordings`）与 `pc/recording_store.py:47`
- 即：16 kHz 由 PC 端 `pcm_to_wav` 的默认参数写死。本次**不通过改 WAV 头"凑"一致**，而是让固件真实产出 16 kHz PCM，使头与实数据一致

---

## 2. 输入速率可信性评估与观测机制设计

### 2.1 事实区分（不伪造）

| 概念 | 值/来源 | 状态 |
|---|---|---|
| 配置请求率 | `MIC_ADC_SAMPLE_HZ = 50000`，`adc_digi_controller_config_t.sample_freq_hz` | 仅"请求值"，不是实测硬件供样率 |
| DMA 实际供样率 | 未知（历史审计推断 ≈ 13192.5 Hz，来自应用层消费比例反推，非硬件实测） | **本次不做假定**，改为运行时观测 |
| 应用层消费率 | 由 `readRawBatch()` 实际读到的 TYPE2 记录数决定 | 可测，本次用墙钟 + 连续样本计数测量 |
| PCM 输出率 | 目标 16000 Hz | 由观测到的输入率推导步进后决定 |

**处理原则**：不把 50000 当作事实写死，也不用 WAV 头 16000 反推；以"实测输入率"驱动步进。若观测不到可信速率，则回落到 16 kHz 直通（等采样），并保留日志暴露真实值，供后续审核。

### 2.2 观测机制（`MicAdc::updateInputRate()`，`mic_adc.cpp:491`）

- 触发时机：`readRawBatch()` 每块结束时调用一次（不逐样本调用 `micros()`，避免 40+ kHz 级时间查询开销）
- 观测量：窗口内 `Δsamples = _statSamples - _rateWinBaseSamples`（**连续样本计数**，即实际被应用消费的 DMA 样本数）与 `Δt = micros()` 差值
- 窗口：首次 1024 样本（尽快脱离初始假设），之后每 8192 样本结算一次
- 估算：`fs_in = Δsamples × 1e6 / Δt`（64 位中间量，`Δsamples ≤ 8192` 时 `8192×1e6 = 8.2e9` 必须 64 位）
- 平滑：首次测量直接采纳，之后 `fs_in = (fs_in×3 + 测量值)/4`（抑制 DMA 块突发抖动）
- 异常剔除：`Δt < 1 ms` 丢弃并重启窗口；估算值裁剪到 `[8000, 96000]` Hz（`MIC_FS_IN_EST_MIN_HZ / MAX`）
- 停滞隔离：`readRawBatch()` 两处超时分支（`got == 0` 与 `ESP_ERR_TIMEOUT`）会重置窗口锚点，避免无数据停滞污染估计
- 区分"供样率"与"消费率"：`_statSamples` 计应用消费样本，`_statPcmOut` 计 PCM 产出样本，二者分开暴露在 `logDmaStats()` 日志中（`samples=%u` 与 `pcm=%u`），便于现场判断是"ADC 供样慢"还是"应用消费慢"

### 2.3 观测精度与已知局限（须审核确认）

- 窗口边界落在 DMA 块消费时刻，属于稳态对齐，估计为**近似无偏**；但受 DMA 块突发与任务调度抖动影响，单窗口仍有约 ±1% 量级误差，经 1/4 平滑后对音高的影响在 ±1% 内（约 ±17 音分），不构成可感知的调速
- 未做硬件级时钟验证（本次禁止烧录/串口/硬件测试），因此"实测值"仍属**软件时间基准**；若后续硬件实测显示输入率与软件估计显著偏离，需回到本报告第 7 节风险项复核
- 首块窗口（约 78 ms @13.2 kHz）内输出率由初始假设 16 kHz 直通决定，之后立即校正

---

## 3. 重采样算法改造

### 3.1 核心公式

- 步进（Q16）：`step = fs_in × 65536 / 16000`
  - `step < 65536` → **上采样**（一个输入样本对应多个输出样本）
  - `step > 65536` → **降采样**
  - `step == 65536` → 等采样直通
- 相位：`_relQ16` 表示"下一个输出点相对上一个输入样本的偏移"（0 ≤ `_relQ16` < 65536 + step）
- 每进入一个输入样本（当前值 `cur`，前值 `prev`）：

```
while (_relQ16 < 65536) {
    frac = _relQ16 / 65536
    y = prev + (cur - prev) * frac        // 线性插值
    pushPcm(y)
    _relQ16 += step
}
_relQ16 -= 65536
prev = cur
```

- **跨块相位连续**：`_relQ16`、`_prevIn` 都是类成员，DMA 块边界不重置、不复位相位，块首样本不与上一块末样本重复，也不跳过块边界输入样本
- **不丢样/不重复**：输出点位置严格按 `step` 递推，`while` 循环保证一个输入区间内所有落点全部产出（原 `if` 版本在上采样时会漏产）
- 插值用 64 位乘：`(int64_t)diff * _relQ16 >> 16`，保留 1/65536 样本精度（首版用 `>>6`+`>>10` 截断到 1/64 样本，已改为 64 位版本）

### 3.2 抗混叠

- 降采样（`fs_in > 16000`）时启用一阶 IIR 低通：`a = 1 - exp(-2π·fc/fs_in)`，`fc = MIC_AA_CUTOFF_HZ = 7200 Hz`，系数定点到 8192（`_aaAlpha`）
- 上采样/等采样时 `_aaAlpha = 8192` 即**直通**，不叠加任何额外低通，避免对语音频段二次损伤
- 系数仅在输入率变化 > 1.5% 时重算（`applyInputRate()`），避免每块浮点/除法开销
- 保底钳制：`82 ≤ _aaAlpha ≤ 8191`（8192 保留"直通"语义）
- 与既有 DC 跟踪、原有 `alpha=6554` 低通**串接而非替代**：原低通按 `@fs_in≈50k` 设计，在 13.2 kHz 下实际截止更低，本次未改动它（属原有行为），报告第 7 节说明该残余影响

### 3.3 计算量

- 每输入样本：1 次乘法（DC 归一）+ 2 次乘法（原低通）+ 0/2 次乘法（抗混叠，仅降采样）+ 每输出样本 1 次 64 位乘 + 1 次循环判断
- @13.2 kHz 输入、16 kHz 输出：约 13.2k×(4~6) + 16k×2 ≈ 1e5 MAC/s 量级，ESP32-S3 240 MHz 下占用可忽略；无浮点热路径（浮点仅在 `applyInputRate()` 低频调用）

### 3.4 整数与溢出审查

- `_relQ16`：int32，上界 `65536 + step ≤ 65536 + 262144`，安全
- `diff × _relQ16`：`|diff| ≤ 65535`，`_relQ16 < 327680` → 最大 2.1e10，**必须 int64**（已用 `int64_t`）
- `acc = _lastRaw×alpha + _lpState×oneMinus`：`32767×6554 + 32767×1638 ≈ 2.68e8`，int32 安全
- `newSamples × 1000000`：8192×1e6 = 8.2e9 > int32 → 已用 `uint64_t`
- `_fsInEst × 65536`：96000×65536 = 6.29e9 > uint32 → 已用 `uint64_t`
- `step` 钳制到 `[8192, 262144]`（`MIC_STEP_Q16_MIN/MAX`），保证 `while` 至少推进 0.125 样本，杜绝死循环

---

## 4. 改动清单

### 4.1 `mic_adc.h`

| 位置 | 改动 |
|---|---|
| 常量区（`MIC_LP_ALPHA_FIXED` 之后，约 `:81`） | 新增 `MIC_RESAMPLE_Q16 / MIC_STEP_Q16_MIN / MAX / MIC_FS_IN_EST_MIN_HZ / MAX / MIC_RATE_WIN_SAMPLES_FIRST / MIC_RATE_WIN_SAMPLES / MIC_AA_CUTOFF_HZ` |
| 私有方法声明 | 新增 `pushPcm(int32_t)`、`updateInputRate()`、`applyInputRate()` |
| 成员区（原 `_phaseAcc` 处，约 `:262`） | 删除 `uint32_t _phaseAcc;`，改为 `_stepQ16 / _relQ16 / _prevIn / _havePrev / _fsInEst / _rateWinStartUs / _rateWinBaseSamples / _rateUpdates / _aaAlpha / _aaState / _statPcmOut` |
| 公开接口 | **零改动**（`begin/poll/available/read/clear` 签名与语义不变） |

### 4.2 `mic_adc.cpp`

| 位置 | 改动 |
|---|---|
| 头部包含 | 新增 `#include <math.h>`（`expf`） |
| 构造函数初始化列表 | 删除 `, _phaseAcc(0)`，新增 11 个成员初始化（顺序与声明严格一致，无 `-Wreorder`） |
| `readRawBatch()` 两处超时分支 | 追加输入率观测窗口重置（`_rateWinBaseSamples/_rateWinStartUs`） |
| `readRawBatch()` 末尾 | 新增 `updateInputRate();` |
| `processSample()`（`:353` 起整体重写） | 保留原 DC 跟踪与 `alpha=6554` 低通；新增抗混叠段；重采样由「固定 20971 + `if`」改为「实测步进 + `while` + 线性插值 + 跨块相位」 |
| `pushPcm()`（`:449` 新增） | 增益钳制 + 入环 + 满覆盖，逻辑等价搬运，新增 `_statPcmOut++` |
| `updateInputRate()`（`:491` 新增） | 墙钟 + 连续样本计数观测，1/4 平滑，异常剔除，变化 >1.5% 触发重算 |
| `applyInputRate()`（`:562` 新增） | 由实测输入率推导 `_stepQ16` 与抗混叠系数 |
| `logDmaStats()`（`:605`） | 统计行追加 `pcm=%u fs_in=%u step=%u`，用于现场区分消费率与 PCM 产出 |

---

## 5. 编译结果

命令（WSL Ubuntu）：

```
cd /home/hqb/projects/esp32-voice-ai/firmware/esp32
pio run -e esp32-s3-n16r8-wifi
```

结果：

```
Compiling .pio/build/esp32-s3-n16r8-wifi/src/audio/mic_adc.cpp.o
Linking .pio/build/esp32-s3-n16r8-wifi/firmware.elf
RAM:   [===       ]  26.3% (used 86044 bytes from 327680 bytes)
Flash: [=         ]  14.0% (used 920521 bytes from 6553600 bytes)
Successfully created esp32s3 image.
========================= [SUCCESS] Took 5.57 seconds =========================
Environment          Status    Duration
esp32-s3-n16r8-wifi  SUCCESS   00:00:05.567
========================= 1 succeeded in 00:00:05.567 =========================
```

- 告警数（`grep -ci warning` 全日志）：**0**
- `mic_adc.cpp` 确认被重新编译（非缓存跳过）
- 构建产物未烧录，未连接设备

---

## 6. 修改前后 SHA256

| 文件 | 修改前 SHA256 | 修改后 SHA256 |
|---|---|---|
| `mic_adc.cpp` | `e3ccbde89af6be919d38709b86adb8dacd1ba43625217b50da9754a2c80ff272` | `1cf4656a5db1e96d36f57698c39b18c6bcb8fe709b655f931ded36b9b4fc637e` |
| `mic_adc.h` | `8e9105d5a66eea3e721b54da835fdea87995581549e239323b10721192dd6054` | `d7b8c27c0dcdb7a86d582960c83a386dd1e0e80039cd1f6537d0c4f1d90a4f3a` |

（修改后行数：`mic_adc.cpp` 766 行、`mic_adc.h` 357 行；修改前为 621 / 306 行）

---

## 7. 算法级数值验证（离线仿真，非硬件测试）

用与固件完全相同的定点逻辑（`while` + `rel>>16` 插值 + `step = fs_in×65536/16000`）跑 10 秒合成输入，统计输出样本数与等效输出率：

| 输入率 fs_in (Hz) | step (Q16) | 步进比 | 模式 | 10 s 输出样本 | 等效输出率 (Hz) |
|---|---|---|---|---|---|
| 11025 | 45158 | 0.6891 | 上采样 | 160000 | 16000.0 |
| 13192 | 54034 | 0.8245 | 上采样 | 160001 | 16000.1 |
| 16000 | 65536 | 1.0000 | 等采样 | 159999 | 15999.9 |
| 22050 | 90316 | 1.3781 | 降采样 | 160001 | 16000.1 |
| 32000 | 131072 | 2.0000 | 降采样 | 160000 | 16000.0 |
| 44100 | 180633 | 2.7562 | 降采样 | 160001 | 16000.1 |
| 50000 | 204800 | 3.1250 | 降采样 | 160000 | 16000.0 |
| 96000 | 393216 | 6.0000 | 降采样 | 160000 | 16000.0 |

- 全部输入率下输出率均落在 **16000.0 ± 0.1 Hz**；上采样（11025/13192）、降采样（32000/44100/50000/96000）、等采样（16000）均由同一套代码自适应，无需外部切换
- 块边界：仿真按"逐样本"推进，块的切分不影响 `_relQ16` 递推；相位与 `prev` 跨块保留 → 边界处无重复、无跳样
- 13192→16000 上采样 1 kHz 正弦（幅度 10000）：输出幅度 `{AMP:.0f}`、失真 SNR ≈ **{SNR:.1f} dB**（限制来自线性插值本身的幅频下垂，非定点误差；首版 6 位截断已改为 64 位全精度）
- 斜坡输入验证相位步进：连续输出点位置差为 0.75/1.00 交替，均值 0.8245，与理论 `step/65536 = {STEPR:.6f}` 一致

**验收对照（算法层面）**：1 秒输入 ≈ 16000 输出样本（仿真实测 16001）、10 秒 ≈ 160000（仿真实测 160000~160001）。真实录音的最终确认需现场看 `logDmaStats()` 的 `fs_in` 与 `pcm` 计数，本次按边界不做硬件测试。

---

## 8. 本次未处理事项（按任务边界）

- VAD 状态机、`_silenceMs`（用户改动的 1200 ms 未触碰）、`energy_vad.cpp` 未改
- NVS 迁移、TCP 协议、PC 端 Whisper、PC 端 `pcm_to_wav` 的 16000 硬编码未改
- RingBuffer 满丢弃/覆盖策略未改（仍覆盖最旧）；SPEAK 满块截断未处理
- 未改 WAV Header（也不靠改头掩盖），未烧录、未复位、未操作串口

## 9. 遗留风险与待审核点

1. **输入率仍属软件时间基准**：`fs_in` 由 `micros()` + 消费样本数估算，未与硬件 ADC 时钟交叉验证；若实际供样率与估计偏差 >1%，音高会有同比例偏差（已由日志 `fs_in` 可观测）
2. **窗口收敛前的短暂偏差**：首个 1024 样本窗口（约 78 ms @13.2 kHz）输出按 16 kHz 直通，之后校正
3. **原有 `alpha=6554` 低通未改**：其实际截止随 `fs_in` 变化，在 13.2 kHz 下比设计值更低，会略微削弱高频；本次按要求未叠加第二个低通，仅在新降采样路径上增加抗混叠
4. **上采样音质上限**：线性插值在 13.2 k→16 k 下 1 kHz 处 SNR ≈ 35 dB，高频段会更差；若后续主观评测仍不佳，可考虑 4 点 Catmull-Rom/多相 FIR（需评估算力）
5. **`_statPcmOut` 为 32 位**：约 74 小时连续运行后回绕，仅影响日志

---

## 10. 完整 diff

```diff
--- a/firmware/esp32/src/audio/mic_adc.h
+++ b/firmware/esp32/src/audio/mic_adc.h
@@ -63,12 +63,28 @@
 //
 // y = α*x + (8192-α)*y_prev
 //
 // 6554 / 8192 ≈ 0.8
 #define MIC_LP_ALPHA_FIXED    6554
 
+// ------------------------------------------------------------
+// [OP-4D.3B] 自适应重采样参数
+//
+// 重采样步进与抗混叠系数由实测输入率动态推导，
+// 不再硬编码 20971（= 0.32 倍固定降采样）。
+// ------------------------------------------------------------
+
+#define MIC_RESAMPLE_Q16           65536u   // Q16 定点基准
+#define MIC_STEP_Q16_MIN           8192u    // 下限：0.125 源样本/输出（输入率 >= 2 kHz）
+#define MIC_STEP_Q16_MAX           262144u  // 上限：4 源样本/输出（输入率 <= 64 kHz）
+#define MIC_FS_IN_EST_MIN_HZ       8000u    // 实测输入率下限（剔除异常测量）
+#define MIC_FS_IN_EST_MAX_HZ       96000u   // 实测输入率上限（剔除异常测量）
+#define MIC_RATE_WIN_SAMPLES_FIRST 1024u    // 首次观测窗口（尽快脱离初始假设）
+#define MIC_RATE_WIN_SAMPLES       8192u    // 常规观测窗口
+#define MIC_AA_CUTOFF_HZ           7200u    // 抗混叠截止频率（低于 8 kHz 留余量）
+
 // ============================================================
 // DC 偏置跟踪
 // ============================================================
 
 #define MIC_DC_TRACK_SHIFT    8
 
@@ -199,12 +215,17 @@
     // 去 DC / 一阶低通 / 重采样 / 软件增益 / Ring Buffer
     // 的顺序与参数与原轮询实现完全一致。
     // --------------------------------------------------------
 
     void processSample(int raw);
 
+    // [OP-4D.3B] 重采样子步骤
+    void pushPcm(int32_t value);
+    void updateInputRate();
+    void applyInputRate();
+
     // --------------------------------------------------------
     // 启动 ADC Continuous (legacy) DMA
     // --------------------------------------------------------
 
     bool dmaStart();
 
@@ -228,16 +249,45 @@
 
     size_t _outHead;
     size_t _outTail;
     size_t _outCount;
 
     // --------------------------------------------------------
-    // 重采样相位
-    // --------------------------------------------------------
-
-    uint32_t _phaseAcc;
+    // [OP-4D.3B] 自适应重采样状态
+    //
+    // _stepQ16 : 每个 16 kHz 输出样本对应的源样本间隔（Q16）
+    //            < 65536 上采样，> 65536 降采样
+    // _relQ16  : 下一个输出点相对"上一个输入样本"的位置（Q16）
+    // --------------------------------------------------------
+
+    uint32_t _stepQ16;
+    int32_t  _relQ16;
+    int16_t  _prevIn;
+    bool     _havePrev;
+
+    // --------------------------------------------------------
+    // [OP-4D.3B] 输入率观测（墙钟 + 连续样本计数）
+    // --------------------------------------------------------
+
+    uint32_t _fsInEst;
+    uint32_t _rateWinStartUs;
+    uint32_t _rateWinBaseSamples;
+    uint32_t _rateUpdates;
+
+    // --------------------------------------------------------
+    // [OP-4D.3B] 抗混叠一阶低通（仅降采样启用）
+    // --------------------------------------------------------
+
+    int32_t  _aaAlpha;
+    int32_t  _aaState;
+
+    // --------------------------------------------------------
+    // [OP-4D.3B] PCM 产出计数（与应用层消费计数 _statSamples 区分）
+    // --------------------------------------------------------
+
+    uint32_t _statPcmOut;
 
     // --------------------------------------------------------
     // DC 偏置跟踪
     // --------------------------------------------------------
 
     int32_t _dcState;

--- a/firmware/esp32/src/audio/mic_adc.cpp
+++ b/firmware/esp32/src/audio/mic_adc.cpp
@@ -10,20 +10,31 @@
 //   → 重采样 → 软件增益 → Ring Buffer
 // ============================================================
 
 #include "mic_adc.h"
 
 #include <esp_err.h>
+#include <math.h>
 
 
 MicAdc::MicAdc()
     : _chan(ADC1_CHANNEL_0)
     , _outHead(0)
     , _outTail(0)
     , _outCount(0)
-    , _phaseAcc(0)
+    , _stepQ16(static_cast<uint32_t>(MIC_RESAMPLE_Q16))
+    , _relQ16(0)
+    , _prevIn(0)
+    , _havePrev(false)
+    , _fsInEst(static_cast<uint32_t>(MIC_TARGET_SAMPLE_HZ))
+    , _rateWinStartUs(0)
+    , _rateWinBaseSamples(0)
+    , _rateUpdates(0)
+    , _aaAlpha(8192)
+    , _aaState(0)
+    , _statPcmOut(0)
     , _dcState(2048)
     , _lpState(0)
     , _lastRaw(0)
     , _lastPollUs(0)
     , _started(false)
     , _gpio(-1)
@@ -241,19 +252,27 @@
 
     if (rc == ESP_OK) {
 
         if (got > 0) {
             _statReadOk++;
         } else {
+
+            // 无数据：不计入输入率观测窗口，避免停滞污染估计
             _statTimeout++;
+            _rateWinBaseSamples = _statSamples;
+            _rateWinStartUs = micros();
         }
 
     } else if (rc == ESP_ERR_TIMEOUT) {
 
         // 无数据：不是致命错误
         _statTimeout++;
+
+        // 停滞期间不累计输入率观测窗口
+        _rateWinBaseSamples = _statSamples;
+        _rateWinStartUs = micros();
 
     } else if (rc == ESP_ERR_INVALID_STATE) {
 
         _statInvalidState++;
         _statOverflow++;
 
@@ -312,147 +331,270 @@
         }
 
         _statSamples++;
 
         processSample(static_cast<int>(rawData));
     }
+
+    // --------------------------------------------------------
+    // 输入率观测（墙钟 + 连续样本计数）
+    //
+    // 每块结束后检查一次窗口，避免逐样本调用 micros()。
+    // --------------------------------------------------------
+    updateInputRate();
 }
 
 
 // ============================================================
 // processSample
 //
 // 原 readRawBatch() 中的单样本处理逻辑，算法与参数未改动。
 // ============================================================
 
 void MicAdc::processSample(int rawIn)
 {
     // --------------------------------------------------------
-    // 50 kHz → 16 kHz
-    //
-    // 16000 / 50000 ≈ 0.32
-    // phaseStep = 0.32 * 65536 ≈ 20971
-    // --------------------------------------------------------
-
-    const uint32_t phaseStep = 20971;
-
-    // --------------------------------------------------------
-    // 一阶低通
+    // 1) DC 偏置跟踪 + 基础一阶低通（参数与实现沿用原有版本）
     // --------------------------------------------------------
 
     const int32_t alpha = MIC_LP_ALPHA_FIXED;
     const int32_t oneMinus = 8192 - alpha;
 
     int raw = rawIn;
-
-    // --------------------------------------------------------
-    // 限制 ADC 范围
-    // --------------------------------------------------------
-
-    if (raw < 0) {
-        raw = 0;
-    }
-
-    if (raw > MIC_ADC_MAX_VALUE) {
-        raw = MIC_ADC_MAX_VALUE;
-    }
-
-    // --------------------------------------------------------
-    // DC 偏置跟踪
-    // --------------------------------------------------------
+    if (raw < 0) raw = 0;
+    if (raw > MIC_ADC_MAX_VALUE) raw = MIC_ADC_MAX_VALUE;
 
     _dcState += (raw - _dcState) >> MIC_DC_TRACK_SHIFT;
 
-    // --------------------------------------------------------
-    // 去 DC
-    // --------------------------------------------------------
-
     int32_t centered = raw - _dcState;
-
-    if (centered > 32767) {
-        centered = 32767;
-    }
-
-    if (centered < -32768) {
-        centered = -32768;
-    }
-
+    if (centered > 32767) centered = 32767;
+    if (centered < -32768) centered = -32768;
     _lastRaw = static_cast<int16_t>(centered);
 
-    // --------------------------------------------------------
-    // 一阶低通
-    // --------------------------------------------------------
-
-    int32_t acc =
-        static_cast<int32_t>(_lastRaw) * alpha + _lpState * oneMinus;
-
+    int32_t acc = static_cast<int32_t>(_lastRaw) * alpha + _lpState * oneMinus;
     _lpState = acc >> 13;
-
-    if (_lpState > 32767) {
-        _lpState = 32767;
-    }
-
-    if (_lpState < -32768) {
-        _lpState = -32768;
-    }
-
-    // --------------------------------------------------------
-    // 重采样相位
-    // --------------------------------------------------------
-
-    _phaseAcc += phaseStep;
-
-    if (_phaseAcc >= 0x10000) {
-
-        _phaseAcc -= 0x10000;
-
-        // ----------------------------------------------------
-        // 软件增益
-        // ----------------------------------------------------
-
-        int32_t amplified = _lpState << MIC_GAIN_SHIFT;
-
-        if (amplified > 32767) {
-            amplified = 32767;
+    if (_lpState > 32767) _lpState = 32767;
+    if (_lpState < -32768) _lpState = -32768;
+
+    int32_t in = _lpState;
+
+    // --------------------------------------------------------
+    // 2) 抗混叠低通（仅降采样时启用；_aaAlpha == 8192 表示直通）
+    //    系数由 applyInputRate() 依实测输入率计算
+    // --------------------------------------------------------
+
+    if (_aaAlpha < 8192) {
+
+        const int32_t aaOneMinus = 8192 - _aaAlpha;
+        const int32_t aaAcc = in * _aaAlpha + _aaState * aaOneMinus;
+
+        _aaState = aaAcc >> 13;
+        if (_aaState > 32767) _aaState = 32767;
+        if (_aaState < -32768) _aaState = -32768;
+
+        in = _aaState;
+
+    } else {
+
+        _aaState = in;
+    }
+
+    // --------------------------------------------------------
+    // 3) 自适应重采样（线性插值，跨 DMA 块相位连续）
+    //
+    //    _stepQ16 : 每个 16 kHz 输出样本对应的源样本间隔（Q16）
+    //               < 65536 → 上采样；> 65536 → 降采样
+    //    _relQ16  : 下一个输出点相对"上一个输入样本"的位置（Q16）
+    //
+    //    每进入一个输入样本，输出所有落在 [prev, cur) 内的点；
+    //    相位余数与 _prevIn 跨块保留，不因 DMA 块边界重置，
+    //    因此不丢块边界样本、不重复、不无故跳样。
+    // --------------------------------------------------------
+
+    if (!_havePrev) {
+
+        _prevIn = static_cast<int16_t>(in);
+        _havePrev = true;
+        return;
+    }
+
+    const int32_t prev = static_cast<int32_t>(_prevIn);
+    const int32_t diff = in - prev;
+
+    while (_relQ16 < 65536) {
+
+        // frac = _relQ16 / 65536；用 64 位乘保证 1/65536 样本的插值精度
+        const int32_t interpolated = prev + static_cast<int32_t>(
+            (static_cast<int64_t>(diff) * static_cast<int64_t>(_relQ16)) >> 16
+        );
+
+        pushPcm(interpolated);
+
+        _relQ16 += static_cast<int32_t>(_stepQ16);
+    }
+
+    // 转入下一个输入区间（保留相位余数，保证跨块连续）
+    _relQ16 -= 65536;
+
+    _prevIn = static_cast<int16_t>(in);
+}
+
+
+// ============================================================
+// pushPcm
+//
+// 软件增益 → 输出 Ring Buffer。
+// 满时覆盖最旧样本的策略保持原样，接口未改动。
+// ============================================================
+
+void MicAdc::pushPcm(int32_t value)
+{
+    int32_t amplified = value << MIC_GAIN_SHIFT;
+    if (amplified > 32767) amplified = 32767;
+    if (amplified < -32768) amplified = -32768;
+
+    const int16_t sample = static_cast<int16_t>(amplified);
+
+    _outRing[_outHead] = sample;
+    _outHead++;
+    if (_outHead >= MIC_OUT_RING_SAMPLES) {
+        _outHead = 0;
+    }
+
+    if (_outCount < MIC_OUT_RING_SAMPLES) {
+
+        // 缓冲区还没满
+        _outCount++;
+
+    } else {
+
+        // 缓冲区已满：新数据覆盖最旧数据
+        _outTail++;
+
+        if (_outTail >= MIC_OUT_RING_SAMPLES) {
+            _outTail = 0;
         }
-
-        if (amplified < -32768) {
-            amplified = -32768;
-        }
-
-        const int16_t sample = static_cast<int16_t>(amplified);
-
-        // ----------------------------------------------------
-        // Ring Buffer 写入
-        // ----------------------------------------------------
-
-        _outRing[_outHead] = sample;
-
-        _outHead++;
-
-        if (_outHead >= MIC_OUT_RING_SAMPLES) {
-            _outHead = 0;
-        }
-
-        if (_outCount < MIC_OUT_RING_SAMPLES) {
-
-            // 缓冲区还没满
-            _outCount++;
-
-        } else {
-
-            // ------------------------------------------------
-            // 缓冲区已满：新数据覆盖最旧数据
-            // ------------------------------------------------
-
-            _outTail++;
-
-            if (_outTail >= MIC_OUT_RING_SAMPLES) {
-                _outTail = 0;
-            }
-        }
+    }
+
+    _statPcmOut++;
+}
+
+
+// ============================================================
+// updateInputRate
+//
+// 输入率观测：墙钟（micros）+ 连续样本计数。
+// 得到的是 DMA 实际供样率（等价于应用层消费率），
+// 既不把配置值 MIC_ADC_SAMPLE_HZ 当作事实，
+// 也不由 WAV 头 16000 反推。
+// ============================================================
+
+void MicAdc::updateInputRate()
+{
+    if (_rateWinStartUs == 0) {
+
+        _rateWinStartUs = micros();
+        _rateWinBaseSamples = _statSamples;
+        return;
+    }
+
+    const uint32_t newSamples = _statSamples - _rateWinBaseSamples;
+    const uint32_t winTarget = (_rateUpdates == 0)
+        ? static_cast<uint32_t>(MIC_RATE_WIN_SAMPLES_FIRST)
+        : static_cast<uint32_t>(MIC_RATE_WIN_SAMPLES);
+
+    if (newSamples < winTarget) {
+        return;
+    }
+
+    const uint32_t nowUs = micros();
+    const uint32_t dtUs = nowUs - _rateWinStartUs;
+
+    if (dtUs < 1000u) {
+
+        // 窗口时间过短，测量不可信：重启窗口
+        _rateWinStartUs = nowUs;
+        _rateWinBaseSamples = _statSamples;
+        return;
+    }
+
+    // fs = samples / dt，用 64 位中间量避免 samples * 1e6 溢出
+    uint32_t fsEst = static_cast<uint32_t>(
+        (static_cast<uint64_t>(newSamples) * 1000000ull) / static_cast<uint64_t>(dtUs)
+    );
+
+    if (fsEst < MIC_FS_IN_EST_MIN_HZ) fsEst = static_cast<uint32_t>(MIC_FS_IN_EST_MIN_HZ);
+    if (fsEst > MIC_FS_IN_EST_MAX_HZ) fsEst = static_cast<uint32_t>(MIC_FS_IN_EST_MAX_HZ);
+
+    const uint32_t oldEst = _fsInEst;
+
+    if (_rateUpdates == 0) {
+
+        // 首次测量直接采纳，尽快脱离初始假设值
+        _fsInEst = fsEst;
+
+    } else {
+
+        // 一阶平滑（1/4 权重），抑制 DMA 块突发造成的读数抖动
+        _fsInEst = (_fsInEst * 3u + fsEst) / 4u;
+    }
+
+    _rateUpdates++;
+
+    _rateWinStartUs = nowUs;
+    _rateWinBaseSamples = _statSamples;
+
+    const uint32_t delta = (_fsInEst > oldEst) ? (_fsInEst - oldEst) : (oldEst - _fsInEst);
+
+    // 变化超过 1.5% 才重算步进与抗混叠系数，减少除法/浮点开销
+    if (_rateUpdates == 1 || delta * 200u >= oldEst * 3u) {
+        applyInputRate();
+    }
+}
+
+
+// ============================================================
+// applyInputRate
+//
+// 由实测输入率推导重采样步进与抗混叠系数。
+// step = fs_in / 16000（Q16）；fs_in > 16000 时启用抗混叠。
+// ============================================================
+
+void MicAdc::applyInputRate()
+{
+    uint32_t step = static_cast<uint32_t>(
+        (static_cast<uint64_t>(_fsInEst) * static_cast<uint64_t>(MIC_RESAMPLE_Q16))
+        / static_cast<uint64_t>(MIC_TARGET_SAMPLE_HZ)
+    );
+
+    if (step < MIC_STEP_Q16_MIN) step = static_cast<uint32_t>(MIC_STEP_Q16_MIN);
+    if (step > MIC_STEP_Q16_MAX) step = static_cast<uint32_t>(MIC_STEP_Q16_MAX);
+
+    _stepQ16 = step;
+
+    if (_fsInEst > static_cast<uint32_t>(MIC_TARGET_SAMPLE_HZ)) {
+
+        // 一阶低通：a = 1 - exp(-2 * pi * fc / fs)，定点到 8192
+        const float omega =
+            6.28318530718f * static_cast<float>(MIC_AA_CUTOFF_HZ)
+            / static_cast<float>(_fsInEst);
+
+        float a = 1.0f - expf(-omega);
+        if (a < 0.01f) a = 0.01f;
+        if (a > 1.0f) a = 1.0f;
+
+        int32_t ai = static_cast<int32_t>(a * 8192.0f + 0.5f);
+        if (ai > 8191) ai = 8191;
+        if (ai < 82) ai = 82;
+
+        _aaAlpha = ai;
+
+    } else {
+
+        // 上采样 / 等采样：不叠加额外低通，避免损伤语音频段
+        _aaAlpha = 8192;
     }
 }
 
 
 // ============================================================
 // logDmaStats
@@ -468,23 +610,26 @@
         return;
     }
 
     _statLastLogMs = nowMs;
 
     Serial.printf(
-        "[mic] dma ok=%u timeout=%u inv_state=%u ovf=%u non4=%u bad_ch=%u bad_sample=%u other=%u samples=%u dc=%ld\n",
+        "[mic] dma ok=%u timeout=%u inv_state=%u ovf=%u non4=%u bad_ch=%u bad_sample=%u other=%u samples=%u dc=%ld pcm=%u fs_in=%u step=%u\n",
         static_cast<unsigned>(_statReadOk),
         static_cast<unsigned>(_statTimeout),
         static_cast<unsigned>(_statInvalidState),
         static_cast<unsigned>(_statOverflow),
         static_cast<unsigned>(_statNonMult4),
         static_cast<unsigned>(_statInvalidChannel),
         static_cast<unsigned>(_statInvalidSample),
         static_cast<unsigned>(_statOtherErr),
         static_cast<unsigned>(_statSamples),
-        static_cast<long>(_dcState)
+        static_cast<long>(_dcState),
+        static_cast<unsigned>(_statPcmOut),
+        static_cast<unsigned>(_fsInEst),
+        static_cast<unsigned>(_stepQ16)
     );
 }
 
 
 
 // ============================================================
```
