# OP-4A ADC Continuous DMA 集成报告

工程：`/home/hqb/projects/esp32-voice-ai`
阶段：OP-4A（正式工程 ADC Continuous DMA 集成，仅编译验证，不烧录）
报告生成时间：2026-11-23
目标环境：`esp32-s3-n16r8-wifi`（ESP32-S3 N16R8）

---

## 0. 状态声明（先看这里）

| 项目 | 状态 | 说明 |
| --- | --- | --- |
| 源码已实现 | 是 | `mic_adc.cpp` 已由 `adc1_get_raw()` 轮询改为 ADC Continuous DMA，测试钩子与统计齐备 |
| 编译已通过 | 是 | `pio run -e esp32-s3-n16r8-wifi` → SUCCESS，0 error / 0 warning |
| 真机尚未验证 | 是 | **未烧录、未上电测试**；50kHz 实际采样精度、TYPE2 数据有效性、长时间稳定性均待 OP-4B 实测 |

> 编译通过仅代表源码可构建、API 符号可链接，**不代表 DMA 硬件采样成功**。

---

## 1. 修改前检查（基线）

| 项目 | 值 |
| --- | --- |
| Git HEAD | `25afd3bbb942ddd789426796e1544b5219ac7897` |
| 分支 | `develop` |
| 工作区状态 | `git status --porcelain` 共 45 项（11 个已跟踪修改 + 34 个未跟踪历史产物/数据目录） |
| 已跟踪修改文件 | docs/architecture.md、docs/modules.md、firmware/esp32-mic-test/platformio.ini、firmware/esp32-mic-test/src/main.cpp、firmware/esp32/src/audio/mic_adc.cpp、firmware/esp32/src/audio/mic_adc.h、pc/__init__.py、pc/config.py、pc/tts.py、pc/wifi_server.py、scripts/gen_hi_hello_pcm.py |
| PlatformIO Core | 6.1.19 |
| Arduino-ESP32（实际参与编译） | `framework-arduinoespressif32` @ `4.20017.260907+sha.dcc1105b`（Arduino core 2.0.17 线） |
| ESP-IDF | **4.4.7**（`esp_idf_version.h`：MAJOR=4 / MINOR=4 / PATCH=7） |
| 板卡配置 | `board = esp32-s3-n16r8`、`framework = arduino`、`partitions = default_16MB.csv`、PSRAM opi 8MB |

工作区保护：**未执行任何 Git 写操作**（无 reset / checkout / clean / stash / commit），未改动用户既有修改。修改前文件已双备份：

- `/mnt/c/Users/HQB/AppData/Roaming/Tencent/Marvis/User/oAN1i2dgrKQsqQ1tVbNPeSmerh10/workspace/conv_90eba22dc5de40a799cdc140e81f6ced/temp/op4a_baseline/mic_adc.cpp.bak`
- 同目录 `mic_adc.h.bak`
- WSL 内 `/tmp/mic_adc.cpp.orig`、`/tmp/mic_adc.h.orig`

---

## 2. 修改文件与变更摘要

| 文件 | 增 | 删 | 变更性质 |
| --- | --- | --- | --- |
| `firmware/esp32/src/audio/mic_adc.cpp` | 370 | 101 | 采集方式改为 legacy ADC Continuous DMA；原单样本处理逻辑迁入 `processSample()` |
| `firmware/esp32/src/audio/mic_adc.h` | 81 | 1 | 新增 DMA 宏、3 个私有方法、DMA 状态与统计成员；**公开接口零变更** |

其他文件：**零修改**。已跟踪改动中除上述两个文件外，其余 9 个文件的 mtime 均为 2026-11-18 ~ 2026-11-22（本轮之前既有改动）；`mic_adc.cpp` / `mic_adc.h` 的 mtime 为本轮时间。

### 2.1 文件 SHA256

| 文件 | 修改前 | 修改后 |
| --- | --- | --- |
| `mic_adc.cpp` | `b56778c51143848c33d32c636ee0dabc579936890f6c28a86e62703f3a3d038e` | `e3ccbde89af6be919d38709b86adb8dacd1ba43625217b50da9754a2c80ff272` |
| `mic_adc.h` | `f06683cfcf394e09441cfa579567845230485f2053cc281a1430ffb1b7f05c6d` | `8e9105d5a66eea3e721b54da835fdea87995581549e239323b10721192dd6054` |

### 2.2 变更要点

- 删除 `adc1_config_width()` / `adc1_config_channel_atten()` 与 `adc1_get_raw()` 全部调用（源码中 `adc1_get_raw` 仅剩注释一处文字说明，无实际调用）。
- 新增 `MicAdc::dmaStart()`：一次性初始化 + 配置 + 启动 DMA；失败即标记 `_dmaUnknown` 并拒绝后续重试。
- `MicAdc::readRawBatch()` 改为：从 DMA ring buffer 读一个数据块 → 校验长度对齐 → 逐条解析 TYPE2 → 逐样本交给 `processSample()`。
- 新增 `MicAdc::processSample(int rawIn)`：原 `readRawBatch()` 内单样本处理链（限幅 → DC 跟踪 → 去 DC → 一阶低通 → 重采样 → 软件增益 → RingBuffer 写入）**逻辑与参数保持不变**，仅迁出成函数。
- 新增 `MicAdc::logDmaStats()`：低频（≥30 s）输出统计日志，不按块打印。
- `poll()`：保留 `MIC_POLL_US` 2000 µs 门限与"每次最多读一个块"，新增 DMA 未启动时直接返回。

---

## 3. SDK / API 兼容性结论

**结论：兼容，无需升级任何 SDK。** 依据：

1. 正式工程 SDK（IDF 4.4.7）`driver/include/driver/adc.h` 中存在 legacy ADC Continuous API 声明：
   - `esp_err_t adc_digi_initialize(const adc_digi_init_config_t *init_config);`
   - `esp_err_t adc_digi_controller_configure(const adc_digi_configuration_t *config);`
   - `esp_err_t adc_digi_start(void);` / `adc_digi_stop(void);` / `adc_digi_deinitialize(void);`
   - `esp_err_t adc_digi_read_bytes(uint8_t *buf, uint32_t length_max, uint32_t *out_length, uint32_t timeout_ms);`
2. 编译产物 `firmware.elf` 符号表中 `adc_digi_initialize` / `adc_digi_controller_configure` / `adc_digi_start` / `adc_digi_read_bytes` / `adc_digi_deinitialize` 均为已定义符号（`T`），`adc1_get_raw` **未出现在 ELF 符号表**，证明 DMA 路径已真实链接、轮询路径已彻底移除。
3. 独立性探针 `esp32-adc-dma-probe` 使用的 framework 为 `3.20017.241212`，其内置 IDF 同为 4.4.7，与正式工程属同一 API 代际；探针已验证的调用序列（initialize → configure → start → read_bytes）可直接复用。
4. 差异说明：正式工程 framework 包名为 `4.20017.260907`（PlatformIO 的 framework 包版本号），内部 Arduino core / IDF 与探针同源；`ADC_DIGI_FORMAT_*` 旧枚举在本版本已标记 deprecated，实现中统一使用 `ADC_DIGI_OUTPUT_FORMAT_TYPE2`，无 deprecated 告警（编译 0 warning）。

---

## 4. DMA 实际配置参数

| 参数 | 值 | 依据 |
| --- | --- | --- |
| 采样率 `sample_freq_hz` | **50000** | `MIC_DMA_SAMPLE_HZ`；IDF 头文件允许范围 611 ~ 83333 Hz，50 kHz 在范围内 |
| ADC 单元 / 通道 | ADC1 / `_chan`（GPIO1 → ADC1_CH0） | `adc1_chan_mask = (1 << _chan)`，`adc2_chan_mask = 0` |
| 位宽 | 12 bit | `adc_pattern[0].bit_width = 12` |
| 衰减 | `ADC_ATTEN_DB_12` | 与原正式工程 `adc1_config_channel_atten(..., ADC_ATTEN_DB_12)` 一致 |
| 输出格式 | `ADC_DIGI_OUTPUT_FORMAT_TYPE2` | 每样本 4 字节 |
| 转换模式 | `ADC_CONV_SINGLE_UNIT_1` | 不启用 ADC2 |
| conversion limit | `conv_limit_en = false`（`conv_limit_num = 1` 仅占位） | 任务要求不启用 |
| `max_store_buf_size` | **16384 字节** | `MIC_DMA_STORE_BYTES` |
| `conv_num_each_intr` | **1024 字节** | `MIC_DMA_INTR_BYTES` |
| 单次读取上限 | **4096 字节** | `MIC_DMA_READ_BYTES`（= 1024 样本 = 20.48 ms 数据） |
| 读取超时 | **0 ms（非阻塞）** | `MIC_DMA_READ_TIMEOUT_MS`，保证 `poll()` 不长阻塞主循环 |

### 4.1 单位与约束核实（未机械复制探针数值）

- `adc_digi_init_config_t::max_store_buf_size`：**字节**，头文件注释 "Max length of the converted data that driver can store before they are processed"。
- `conv_num_each_intr`：**字节**，头文件注释原文 "Bytes of data that can be converted in 1 interrupt"。
- 自校验：`1024 % 4 == 0`（TYPE2 每样本 4 字节，满足对齐约束）；`16384 > 1024`（存储上限大于单次中断量）；`50000` 在 611 ~ 83333 范围内。
- 时间换算：单中断块 1024 B = 256 样本 = **5.12 ms @50 kHz**；ring buffer 16384 B = 4096 样本 = **81.92 ms** 的缓冲深度；单次最多读 4096 B = 1024 样本 = 20.48 ms。
- 与探针差异：探针 `FS_HZ=15625`、`RING=16384`、`INTR=1024`、`CHUNK=4096`；本阶段按任务要求改为 **50000 Hz**，其余缓冲区参数沿用探针已验证值（同 SDK 语义下已核对单位）。

---

## 5. TYPE2 解析逻辑

ESP32-S3（IDF 4.4.7）`adc_digi_output_data_t.type2` 位域定义（`hal/include/hal/adc_types.h`）：

```
uint32_t data        : 12;   /* ADC 实际输出数据，12 bit 分辨率 */
uint32_t reserved12  :  1;
uint32_t channel     :  4;   /* ADC 通道号；channel < ADC_CHANNEL_MAX 时数据有效 */
uint32_t unit        :  1;   /* 0 = ADC1, 1 = ADC2 */
uint32_t reserved17_31 : 14;
```

实现解析（`readRawBatch()`）：

```
rawData = v & 0x00000FFF;
channel = (v >> 13) & 0x0000000F;
unit    = (v >> 17) & 0x00000001;
```

- **不把 32 位 TYPE2 原始字直接当 ADC 值**：整字高位携带 channel/unit 位，直接当样本会造成大幅偏置与噪声。
- 仅接受 `unit == 0`（ADC1）且 `channel == _chan`（预期 CH0）的数据，其余计入 `bad_ch` 并跳过。
- `rawData > 4095` 视为无效样本计入 `bad_sample` 并跳过（12 bit 理论上不可能超出，此处为防御性校验）。
- 长度必须为 4 的倍数：`got % 4 != 0` 时计入 `non4` 并丢弃不足一条记录的尾部字节（不做跨块拼接）。

---

## 6. 错误处理与统计机制

| 计数器 | 触发条件 | 语义 |
| --- | --- | --- |
| `_statReadOk` | `adc_digi_read_bytes` 返回 `ESP_OK` | 成功读取块数 |
| `_statTimeout` | 返回 `ESP_ERR_TIMEOUT` | 无数据可取，**非致命**，不计入失败 |
| `_statInvalidState` | 返回 `ESP_ERR_INVALID_STATE` | 驱动未处于可读状态（未启动/已停），仅计数，不当成功数据 |
| `_statOtherErr` | 其他非 OK 返回 | 未知错误计数 |
| `_statOverflow` | 出现 `ESP_ERR_INVALID_STATE` 时同步累加 | 作为"读取未能拿到数据"的累计指示 |
| `_statNonMult4` | `got % 4 != 0` | 非 4 字节对齐次数 |
| `_statInvalidChannel` | `unit != 0` 或 `channel != _chan` | 异常单元/通道样本数 |
| `_statInvalidSample` | `rawData > MIC_ADC_MAX_VALUE` | 无效样本数 |
| `_statSamples` | 成功送入 `processSample()` | 累计有效样本数 |

- `timeout` 不视为致命错误，不重试、不忙等。
- 启动失败（`adc_digi_initialize` / `controller_configure` / `adc_digi_start` 任一失败）：`adc_digi_deinitialize()` 清理 → `_dmaInitialized=false` → `_dmaUnknown=true` → 打印明确失败原因；此后 `dmaStart()` 直接拒绝启动，`poll()` 在 `!_dmaStarted` 时立即返回，**不会无限重试、不会阻塞主循环**。
- 日志频率：`logDmaStats()` 受 `MIC_DMA_STAT_LOG_MS = 30000` 限制，最坏 30 s 一条，不按块打印。
- 日志格式：`[mic] dma ok=%u timeout=%u inv_state=%u ovf=%u non4=%u bad_ch=%u bad_sample=%u other=%u samples=%u dc=%ld`。

---

## 7. 原有音频算法保持情况

原 `readRawBatch()` 中 for 循环体（单样本处理链）与新 `processSample()` 已做**归一化逐行比对**（去注释、去空白、统一变量名后 diff）：差异仅为原多行断句合并为单行，**语句顺序与语义完全一致**，无逻辑增删。

| 算法环节 | 参数 | 修改后 |
| --- | --- | --- |
| ADC 限幅 | 0 ~ 4095（`MIC_ADC_MAX_VALUE`） | 保持 |
| DC 偏置跟踪 | `_dcState += (raw - _dcState) >> MIC_DC_TRACK_SHIFT(8)` | 保持 |
| 去 DC | `centered = raw - _dcState`，限幅 ±32768/32767 | 保持 |
| 一阶低通 | `alpha = MIC_LP_ALPHA_FIXED = 6554`，`oneMinus = 8192 - 6554`，`acc >> 13`，限幅 ±32768/32767 | 保持 |
| 重采样 | `phaseStep = 20971`（0.32 × 65536，50 kHz → 16 kHz），`_phaseAcc >= 0x10000` 时减 0x10000 | 保持 |
| 软件增益 | `MIC_GAIN_SHIFT = 1`（`<< 1`），限幅 ±32768/32767 | 保持 |
| RingBuffer | `MIC_OUT_RING_SAMPLES = 4096`，写入 `_outHead` 环形推进，满时 `_outTail` 前移覆盖最旧样本 | 保持 |
| VAD / 静音裁剪 / TCP 上传 | 未触碰 | 保持 |

`mic_uploader`、`energy_vad`、`wifi_client`、TCP 协议、PC 端服务、Edge TTS/LLM、独立 DMA 探针：**零修改**。

---

## 8. 并发与生命周期语义

| 关注点 | 实现 |
| --- | --- |
| 独立采样任务 | 未引入，仍由主循环调用 `g_mic.poll()`（`main.cpp` 处调用点未改） |
| `begin(gpio)` 重复调用 | 保留原有 `if (_started) return;` 语义，不会重复初始化 DMA |
| `begin()` 中 DMA 失败 | 打印失败原因；`_started` 仍置 true（与原 begin 成功的后续路径一致），但 `_dmaStarted=false`，`poll()` 直接返回，不采集不阻塞 |
| `poll()` 未初始化/未启动 | `!_started` 或 `!_dmaStarted` → 立即返回 |
| `poll()` 阻塞性 | `adc_digi_read_bytes` timeout = 0（非阻塞），单次最多 4096 B（一个块） |
| `clear()` | 仅清理软件 RingBuffer，**不触碰 DMA**（注释中已明确标注） |
| `available()` / `read()` | 代码未改动，语义保持不变 |
| `adc_digi_stop()` | 本阶段未调用（无停止流程需求）；如需运行时停机/重配，需在后续阶段补充 |
| 与 I2S 播放 / Wi-Fi / TCP 兼容 | 仅占用 ADC1_CH0 + legacy ADC DIGI DMA，不新增任务、不新增中断服务函数；风险见 §11 |

---

## 9. 编译与静态检查结果

```
Environment          Status    Duration
esp32-s3-n16r8-wifi  SUCCESS   00:00:11.751
RAM:   26.2% (used 86000 bytes from 327680 bytes)
Flash: 14.0% (used 919237 bytes from 6553600 bytes)
firmware.bin: 919600 bytes  SHA256=1276b45ad5c1d5b4bfe19ff5532d6fec23f8fbfa2e836cc34ffe9d48aa1ed657
```

- 编译输出中 `warning` / `error` 关键字检索结果为空（0 警告 0 错误，全量重编 + 强制重编均验证）。
- 静态检查结论：
  - `adc1_get_raw()` 采集调用：**0 处**（仅文件头注释一处文字说明）。
  - `adc_digi_initialize / controller_configure / start / read_bytes`：源码均存在且已链接（ELF 符号 `T`）。
  - 错误返回值：全部按 `esp_err_t` 分支处理，无忽略返回值。
  - TYPE2 解析：按位域字段取值，非整字使用。
  - 其他音频算法：无改动（见 §7）。
- 未执行上传（`pio run -t upload` 未调用），未复位设备，未改动硬件连接。

### 9.1 Git diff 摘要

```
 firmware/esp32/src/audio/mic_adc.cpp | 471 ++++++++++++++++++++++++++--------
 firmware/esp32/src/audio/mic_adc.h   |  82 +++++++++-
 2 files changed, 451 insertions(+), 102 deletions(-)
```

hunk 分布：`mic_adc.cpp` 集中于文件头注释、构造函数初始化列表、`begin()`、`readRawBatch()`（含新增 `dmaStart()` / `processSample()` / `logDmaStats()`）、`clear()` 注释；`available()` / `read()` 无任何 hunk。`mic_adc.h` 集中于宏定义区、public 注释 1 行、private 方法与成员区；公开接口声明未变。

---

## 10. 未解决风险（真机验证前必须知悉）

1. **50 kHz 实际采样率未验证**：`sample_freq_hz=50000` 是驱动期望值，IDF 4.4 legacy ADC DIGI 通过分频实现，实际输出速率与精度需 OP-4B 用硬件手段测量。P2-A 已证明探针运行期 rate 打印公式存在整数取整缺陷（`(diff+999999)/1e6`），**不可用该日志判断真实采样率**。
2. **块粒度 5.12 ms**：`conv_num_each_intr=1024 B` 意味着数据以 256 样本为块交付，`poll()` 每 2 ms 调用一次时会有部分轮次读不到数据（计为 `timeout`，属正常）。若下游对连续块敏感，需在 OP-4B 评估是否需要缩小 `conv_num_each_intr`。
3. **缓冲深度缩短**：ring buffer 16384 B 在 50 kHz 下仅 81.92 ms，而探针 15625 Hz 时为 262 ms。主循环若出现 >82 ms 的阻塞（如 TCP 重传、Wi-Fi 扫描、TTS 下载），可能溢出丢样本。溢出会以 `ESP_ERR_INVALID_STATE`/`timeout` 及样本数异常体现，需真机观察。
4. **非 4 字节尾部直接丢弃**：不做跨块拼接，若驱动返回非对齐长度（理论不应发生），每块最多丢 3 字节（<1 样本），由 `non4` 计数观测。
5. **`ESP_ERR_INVALID_STATE` 与 `overflow` 同时累加**：该计数语义为"未能取到数据"，不等价于硬件 FIFO 溢出，解读日志时勿混淆。
6. **`adc_digi_stop()` 未调用**：当前无停机路径，`begin()` 重复调用也不会重新配置 DMA。若后续需要在运行时切换采样率或释放 ADC，需补充 stop/deinitialize 流程。
7. **RAM 增加约 4 KB**：`_dmaBuf[1024]`（uint32_t）= 4096 B 静态占用（全局对象），当前 RAM 使用 26.2%，余量充足。
8. **衰减/偏置一致性**：MAX9814 输出带 1.25 V 级直流偏置，沿用 `ADC_ATTEN_DB_12` 与原有 DC 跟踪逻辑；若真机出现削顶，需在 OP-4B 评估衰减档位，本阶段不改。

---

## 11. 真机验证步骤建议（OP-4B，需用户审核后执行）

1. 烧录 `esp32-s3-n16r8-wifi` 固件（本轮禁止，待批准）。
2. 上电观察串口启动日志，确认出现：
   - `[mic] ready (ADC continuous DMA), gpio=1 chan=0 fs=50000`
   - `[mic] dma started: store=16384 B intr=1024 B read_max=4096 B timeout=0 ms`
   - 若出现 `[mic] dma state unknown, refuse to start` 或 configure/start 失败原因 → 立即停止并回报。
3. 静音环境挂机 ≥60 s，观察 `[mic] dma ...` 统计：`ok` 持续增长、`timeout` 可能非零（正常）、`non4` / `bad_ch` / `bad_sample` 应保持 0 或极小、`samples` 增长速率应与 50 kHz × 秒数 × 0.32（重采样后 16 kHz）近似匹配。
4. 语音输入测试：确认 VAD 触发、TCP 上传 PCM 时长与实际说话时长一致（对比 OP-3 基线录音），主观听感无明显变速/变调（变速即说明真实采样率与 50 kHz 不符）。
5. 长时稳定性：连续 10 min 录音，观察 `timeout` 是否异常放大、`samples` 增长是否线性、有无看门狗复位。
6. 采样率实测：用信号发生器/已知频率音源做频域核验（或对比 16 kHz PCM 的频谱峰值位置），确认时基误差 <1%。
7. 若 §10 风险 2/3 在实际运行中显著（大量 timeout 或丢样本），回调方向为：减小 `conv_num_each_intr`（如 256/512 字节）或增大 `max_store_buf_size`，需另行评审。

---

## 12. 回滚方式（无需 Git 操作）

```
cp /mnt/c/Users/HQB/AppData/Roaming/Tencent/Marvis/User/oAN1i2dgrKQsqQ1tVbNPeSmerh10/workspace/conv_90eba22dc5de40a799cdc140e81f6ced/temp/op4a_baseline/mic_adc.cpp.bak \
   /home/hqb/projects/esp32-voice-ai/firmware/esp32/src/audio/mic_adc.cpp
cp /mnt/c/Users/HQB/AppData/Roaming/Tencent/Marvis/User/oAN1i2dgrKQsqQ1tVbNPeSmerh10/workspace/conv_90eba22dc5de40a799cdc140e81f6ced/temp/op4a_baseline/mic_adc.h.bak \
   /home/hqb/projects/esp32-voice-ai/firmware/esp32/src/audio/mic_adc.h
```

回滚后 SHA256 应恢复为 `b56778c5...`（cpp）与 `f06683cf...`（h）。

---

## 13. 附录：本轮执行的动作清单

1. 采集基线：Git HEAD、分支、工作区 45 项状态、两文件 SHA256、PlatformIO/Arduino/IDF 版本。
2. 备份原始 `mic_adc.cpp` / `mic_adc.h`（Windows temp + WSL `/tmp`）。
3. 研读 `driver/include/driver/adc.h`、`hal/include/hal/adc_types.h`，核实 API 存在性与 TYPE2 位域。
4. 生成 DMA 版 `mic_adc.cpp` / `mic_adc.h` 并写入工程（仅这两个文件）。
5. 编译 `esp32-s3-n16r8-wifi`：SUCCESS，0 error / 0 warning；解析 ELF 符号验证 DMA 路径已链接、`adc1_get_raw` 已移除。
6. 算法等价性归一化 diff：`processSample()` 与原循环体语义一致。
7. 校验改动范围：仅 2 个文件 mtime 为本轮，其余已跟踪改动均为历史状态。
8. 生成本报告。**未烧录、未复位、未 commit、未升级任何依赖。**
