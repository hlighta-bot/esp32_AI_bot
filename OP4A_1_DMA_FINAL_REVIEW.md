# OP-4A.1 ADC Continuous DMA 集成 — 最终只读复核报告

- 复核对象：`firmware/esp32/src/audio/mic_adc.cpp`、`firmware/esp32/src/audio/mic_adc.h`、`OP4A_ADC_DMA_INTEGRATION_REPORT.md`、工程所用 ESP-IDF 4.4.7 的 ADC DMA 实现与头文件
- 工程根：`/home/hqb/projects/esp32-voice-ai`
- 方式：只读静态复核（源码逐行 + 预编译库 `libdriver.a` 的 `adc.c.obj` 反汇编 + IDF 4.4.7 头文件/`soc_caps` 常量 + 与 `git HEAD` 基线比对）
- 本阶段未修改任何源码/配置，未烧录，未操作设备，未执行 Git 写操作，未升级 SDK，未触碰独立探针
- 证据等级约定：**[已确认]** = 源码/反汇编/头文件可直接证明；**[静态推断]** = 由已确认事实推导、但未在硬件上观测；**[待真机]** = 必须硬件测量或听辨

---

## 0. 结论摘要

| 核查项 | 结论 | 等级 |
|---|---|---|
| 一、`ESP_ERR_INVALID_STATE` 实际语义 | 是**驱动侧 ring buffer 写满**的**粘滞标志**（sticky latch），**不是** DMA 硬件 FIFO/描述符溢出，**不是**"未启动/已停"；**发生该错误时本次返回的数据仍然有效**，数据通路不受影响；不存在"永久读不到数据"，但**返回码会永久为 0x103**，直到 `stop→start` 或复位 | [已确认] |
| 二、样本计数三层次 | 仅存在"进入 `processSample()` 的有效原始样本数" `_statSamples`；**缺**DMA 已读字节/原始样本计数，**缺**重采样后 PCM 写入计数；无法用现有计数直接验证 16 kHz 输出 | [已确认] |
| 三、DMA 数据连续性 | 50 kHz 下 DMA 速率 200 kB/s，16 KB 存储=81.92 ms 深，`poll()` 2 ms 门限下单次读上限 4096 B（20.48 ms 音频），稳态消费能力 ≈2.0 MB/s（约 10.2 倍余量）；**不存在必然积压/必然丢样路径**；仅当主循环单次阻塞 >81.92 ms 时才会丢整块并触发粘滞标志 | [静态推断]，丢样阈值 [已确认] |
| 四、TYPE2 与通道配置 | GPIO1=ADC1_CH0、TYPE2 位域解析、12 bit、`ADC_ATTEN_DB_12`、单通道 ADC1、50 kHz（在 611~83333 Hz 合法区间）全部与代码一致；**50 kHz 为请求值，实际输出受分频整数量化，需硬件测** | 配置 [已确认]，实际采样率 [待真机] |
| 五、原算法参数 | `phaseStep=20971`、`alpha=6554/oneMinus=1638`、`>>13`、`MIC_DC_TRACK_SHIFT=8`、`MIC_GAIN_SHIFT=1`、4096 点环形缓冲（满则覆盖最旧）与 `git HEAD` 基线逐项一致，未改动 | [已确认] |

**是否阻止 OP-4B：不阻止。** 未发现会造成功能不可用或数据必然错误的代码缺陷。但存在 2 项必须在下游更正的口径问题（`OP4A_ADC_DMA_INTEGRATION_REPORT.md` 第 144/231 行对 `INVALID_STATE` 的描述与驱动实际行为不符；`_statOverflow` 的计数语义不可作为溢出量判据），以及 1 项可观测性缺口（无 PCM 输出计数），需在 OP-4B 的验证判据中按本报告第 9 节修正后执行。

---

## 1. 核查方法与证据来源

| 证据类型 | 具体来源 | 用途 |
|---|---|---|
| 应用源码 | `mic_adc.cpp`（622 行）、`mic_adc.h`、`main.cpp:29`（`MIC_GPIO=1`） | 行为与参数确认 |
| 驱动实现 | `libdriver.a` 内 `adc.c.obj` 反汇编（`adc_digi_read_bytes` / `adc_dma_in_suc_eof_callback` / `adc_digi_start` / `adc_digi_stop` / `adc_digi_initialize`） | 错误码与状态的**真实**语义 |
| 驱动头文件 | `driver/adc.h`、`hal/adc_types.h`（esp32s3）、`soc/adc_channel.h`、`soc/soc_caps.h` | 参数合法区间、位域布局、引脚映射、位宽/字节常量 |
| 基线比对 | `git show HEAD:firmware/esp32/src/audio/mic_adc.cpp` | 原算法参数未被改动的证明 |

> 说明：该工具链（Arduino-ESP32 打包 IDF 4.4.7）只提供预编译 `libdriver.a`，无 `adc.c` 源码，故第一项核查以**反汇编 + 官方头文件注释**双证据完成，未凭错误名称推测。

---

## 2. 第一项：`ESP_ERR_INVALID_STATE` 的驱动实际状态与后续行为

### 2.1 反汇编证据（`adc_digi_read_bytes`）

```
0x03-0x17  ringbuffer = ctx[48]; size_recv = xRingbufferReceiveUpTo(rb, &item, timeout, size)
0x1c-0x23  if (size_recv == 0) { *out_length = 0; return 0x107; }   // 0x107 = ESP_ERR_TIMEOUT
0x25-0x3a  memcpy(dst, item, len);  vRingbufferReturnItem(rb, item)
0x3d-0x53  if ((len & 3) != 0) ESP_LOGE(...);        // 只打印，不改变流程
0x56       *out_length = len                          // 长度已回填
0x58-0x60  ret = 0x103;  if (ctx[56] == 0) ret = (len & 3)   // 4 字节对齐时即 ESP_OK
0x63-0x65  return ret
```

### 2.2 反汇编证据（DMA EOF 回调 `adc_dma_in_suc_eof_callback`）

```
0x2c-0x49  loop: adc_hal_get_reading_result(hal, &eof_desc, &buf, &len);
                if (有数据) ret = xRingbufferSendFromISR(rb = ctx[48], buf, len, &woken);
0x4c-0x54  if (ret == 0) { ctx[56] = 1; }   // 写入失败 → 置标志，然后继续取下一条描述符（该块被丢弃，不重试）
0x58-0x65  结束时返回 1/0（是否有高优先级任务被唤醒）
```

### 2.3 反汇编证据（`adc_digi_start` / `adc_digi_stop`）

```
adc_digi_start:
0x16-0x35  if (ctx[57] != 0) return 0x103;        // 已启动时重复调用也返回 0x103（与本错误同码，但不同路径）
0x45-0x48  ctx[56..57] = 0x0100;                  // byte56=0（清除溢出粘滞标志）、byte57=1（置已启动）

adc_digi_stop:
0x35       ctx[57] = 0;                           // 只清"已启动"，不清 byte56
```

### 2.4 逐问回答

**(a) 该错误是否意味着 DMA 内部缓冲区溢出或处理速度不足？**
- 是"**应用侧 ring buffer（由 `max_store_buf_size=16384` 创建，`ctx[48]`）写过满**"的**粘滞标志**，含义是"**至少发生过一次 ISR 写入失败**"，即瞬时出现"生产速率 > 消费速率"。**[已确认]**
- **不是** GDMA 硬件 FIFO/描述符溢出，也**不是**数据校验失败：标志置位不影响 DMA 硬件继续搬运，后续块照常进入回调。**[已确认]**
- 标志**一旦置 1 无自动清除**：只有 `adc_digi_start`（写 `0x0100`）或 `adc_digi_initialize`（`ctx` 零初始化）会清；`adc_digi_stop` 不清。**[已确认]**

**(b) 返回该错误后驱动是否仍可继续读取？**
- **可以，且本次返回的数据完整有效。** 反汇编显示：`memcpy` + `vRingbufferReturnItem` 在返回码判定**之前**完成，`*out_length` 已回填，返回码仅由 `ctx[56]` 决定。因此"有数据 + 0x103"是正常组合，不是"错误即无效"。**[已确认]**
- 无数据时返回的是 `0x107`（`ESP_ERR_TIMEOUT`），与 0x103 不同路径，二者可区分。**[已确认]**

**(c) 当前实现是否可能永久停留在无法读取状态？**
- **数据层面：不会。** 数据继续可以读到，`got>0` 的正常分支在当前代码中**没有**因 `rc==0x103` 而提前返回（`mic_adc.cpp:257-259` 仅计数，之后继续按 `got` 解析 TYPE2 记录）。**[已确认]**
- **状态层面：会。** 返回码将持续为 0x103（每次读取都可能如此），直到 `stop→start` 或复位；`_statReadOk` 在此后不再增长，日志会呈现 `read_ok=0 / invalid_state` 持续累加，**容易被误判为硬件故障或驱动卡死**。**[已确认]**

**(d) 是否存在可靠恢复办法？**
- **有，且已从反汇编确证**：
  1. `adc_digi_stop()` → `adc_digi_start()`：`start` 写入 `0x0100` 到 `ctx[56]`，**清除粘滞标志**并重新置启动位。**[已确认]**
  2. `adc_digi_deinitialize()` → `adc_digi_initialize()`：`ctx` 重新分配/清零，标志自然归零。**[已确认]**
- **注意陷阱**：在已启动状态下**直接重复调用 `adc_digi_start()` 无效**——此时它在 `ctx[57]` 检查处直接返回 0x103，**不会**执行清除标志的那条指令。必须先 `stop`。**[已确认]**
- **当前代码中不存在任何恢复路径**：`mic_adc.cpp` 全文无 `adc_digi_stop` 调用，`adc_digi_deinitialize` 仅在 `dmaStart()` 失败分支（`:177`、`:195`）使用，失败后还置 `_dmaUnknown=true` 拒绝重试（`:197`）。即：**粘滞状态只能靠整机复位清除**。**[已确认]**

**(e) 当前 `_statOverflow` 计数器是否会误导故障判断？**
- **会，属实质性误导。** `_statOverflow` 仅在 `rc == ESP_ERR_INVALID_STATE` 分支自增（`mic_adc.cpp:257-258`），而该分支的触发条件是"**本次读取返回 0x103**"，既包含 `got>0`（数据有效），也包含 `got==0`（无数据空读）。因此该值是"**粘滞标志置位期间的读取尝试次数**"，**不是丢块数、不是丢样数**：
  - 只丢 1 个块（1 KB）也可能被累计成上万次；
  - 反之若在标志置位后立刻复位，可能只记录到 1。
- 驱动侧**真实丢块数在应用层不可得**：ISR 中 `xRingbufferSendFromISR` 失败次数没有对外计数，`ctx[56]` 只有 0/1 两态。**[已确认]**
- **可用的替代判据**：`_statInvalidState > 0` 应作为"**曾经发生溢出丢块**"的布尔证据；`_statOverflow` 的**数值不应作为严重程度/丢样比例依据**。

### 2.5 本项小节

| 问题 | 结论 |
|---|---|
| 是否硬件溢出 | 否，是应用侧 ring buffer 满导致的软件粘滞标志 |
| 是否处理速度不足 | 是"曾经瞬时不足"的证据，不代表持续不足 |
| 返回后能否继续读 | 能，且该次数据有效 |
| 是否永久卡死 | 数据不卡死；返回码永久 0x103（直到 stop→start/复位） |
| 恢复办法 | `stop→start`（start 清标志）或 `deinit→init`；重复 start 无效 |
| `_statOverflow` 是否误导 | 是；应改用 `_statInvalidState>0` 作布尔判据 |

---

## 3. 第二项：原始样本 / 有效原始样本 / 重采样 PCM 三个层次的计数

### 3.1 三个层次的实际情况

| 层次 | 含义（50 kHz） | 代码中是否有计数 | 位置 |
|---|---|---|---|
| L1 DMA 实际搬出的原始样本 | 每 4 字节 1 个 TYPE2 记录 | **无**（`got` 仅用于本地解析，不累计） | `readRawBatch()` 局部变量 `got`（`:225`） |
| L2 进入 `processSample()` 的有效原始样本 | 通过 `unit==0 && channel==_chan && 值域` 校验后的记录 | **有：`_statSamples`** | 每次有效记录 `_statSamples++`（`mic_adc.cpp:314`） |
| L3 重采样后写入 `_outRing` 的 PCM 样本 | 相位累加器溢出时写入，比例 ≈0.320007 | **无** | `if (_phaseAcc >= 0x10000)` 后写 `_outRing`（`:414-448`），满时覆盖最旧且不计数 |

补充确认：
- `_statSamples` **不是**"原始 ADC 样本"口径的完整统计：被 `unit/channel` 过滤的记录计入 `_statInvalidChannel`（`:304`）、越界值计入 `_statInvalidSample`（`:310`），这些**不会**进入 `_statSamples`。**[已确认]**
- `_outCount` 是环形缓冲当前存量，不是累计写入数；满时"新数据覆盖最旧"（`:437-447`），**覆盖事件不可见**。**[已确认]**
- 结论：现有计数器只能给出 L2；**L1 与 L3 均无独立数据**。差距确认存在，按要求本阶段**未新增任何统计代码**。

### 3.2 修正后的理论增长率（用于 OP-4B 验证计划）

常量：`SOC_ADC_DIGI_RESULT_BYTES = 4`（每样本 4 字节，已确认）、`phaseStep/65536 = 20971/65536 = 0.32000732`。

| 量 | 计算公式 | 理论值 |
|---|---|---|
| 字节速率 | 50000 × 4 B | 200,000 B/s（200 kB/s） |
| L1/L2 原始样本率 | 50000 samples/s | **50,000 /s**；每 30 s ≈ **1,500,000**；每分钟 ≈ **3,000,000** |
| PCM 输出率 | 50000 × 0.32000732 | **16,000.37 /s**；每 30 s ≈ **480,011**；每分钟 ≈ **960,022** |
| 1 个中断块 | 1024 B | 256 样本 = **5.12 ms** 音频 |
| 存储缓冲深度 | 16384 B | 4096 样本 = **81.92 ms** |
| 单次读取上限 | 4096 B | 1024 样本 = **20.48 ms** 音频 |
| 稳态每次 poll 应收 | 200,000 B/s × 2 ms | ≈ **400 B**（100 样本） |

**对 OP-4B 计划的修正要点（不改源码，仅改判据）**：
1. 串口日志中的 `samples` 是 **L2 原始样本**，期望 30 s 增量 ≈ **1.5×10⁶**；**不得**把该值当作 PCM 输出样本数。
2. PCM 输出率只能由 `samples × 20971/65536` **估算**（≈0.32 倍），不能直接测量。
3. 因 `phaseStep` 使用整数 20971 而非精确 0.32，PCM 速率比"恰好 0.32"高 **0.0023%**（每 60 s 多约 1.4 个样本），可忽略；**真正的偏差风险来自实际 ADC 采样率不等于 50 kHz**（见第 5 节），一旦实际为 F，则 PCM ≈ F×0.32，音高按比例偏移。
4. **无需改代码即可间接验证 16 kHz**：调用 `read(buf, N)` 累计消费 16000 个 PCM 样本，测量墙钟耗时，期望 ≈ **1.000 s**（±5% 视为通过，重复 3~5 次取均值）。若耗时显著偏离，说明实际 ADC 速率或重采样比异常。

---

## 4. 第三项：DMA 数据连续性（积压与丢样路径）

### 4.1 时序账（50 kHz，均已确认的配置量）

| 环节 | 参数 | 时间当量 |
|---|---|---|
| DMA 生产 | 200 kB/s | 200 B/ms |
| ISR 粒度 | `conv_num_each_intr=1024 B` | 每 5.12 ms 一次中断，每次 256 样本 |
| 存储缓冲 | `max_store_buf_size=16384 B` | 81.92 ms 深（16 个中断块） |
| 应用消费 | `poll()` 门限 `MIC_POLL_US=2000`、每次 `readRawBatch()` 最多 4096 B | 2 ms 最少间隔；单次最多 20.48 ms 音频 |
| 消费能力上限 | 4096 B / 2 ms | **≈2.05 MB/s**，对 200 kB/s 有 **≈10.2 倍**余量 |

### 4.2 结论

1. **不存在必然的积压路径。** 稳态下每 2 ms 只有约 400 B 新增，单次读取上限 4096 B 远大于该值，缓冲不会随时间线性增长。**[静态推断，依据确定参数]**
2. **不存在必然的丢样路径。** 唯一丢样入口是 ISR 中 `xRingbufferSendFromISR` 失败（第 2.2 节），即**16 KB 缓冲被占满**。按 200 kB/s 计算，占满需要 **≥81.92 ms 的消费停滞**。**[已确认的阈值 + 静态推断的触发条件]**
3. **次日风险（非必然）**：主循环若出现 >81.92 ms 的单次阻塞（TCP 重传、Wi-Fi 扫描、TTS/HTTP 下载、日志刷盘、`Serial` 阻塞等），会丢**整块 1024 B（5.12 ms 音频）**，并**永久置位**粘滞标志。此后：
   - 数据继续流动，但串口日志将长期显示 `invalid_state` 增长（见 2.4(e)）；
   - 波形上出现 **5.12 ms 硬切（相位跳变）**，代码中**无丢样标记/时间戳**，下游算法只能表现为一次咔哒或音高抖动。**[静态推断]**
4. **积压恢复能力**：即使积压到 16 KB，按每次 2 ms 读 4 KB 计算，**4 次 poll（约 8 ms）即可清空**，不会形成持续恶化。**[静态推断]**
5. **`poll()` 的调度门限不构成瓶颈**：门限只限制调用频率下限；执行时间取决于 `xRingbufferReceiveUpTo` 的非阻塞返回（`timeout=0` ms → tick 0，立即返回）。**`readRawBatch()` 不存在阻塞式等待**。**[已确认]**

> 以上第 1/4 条为静态推断，本报告**不宣称**真机已出现或未出现丢样；OP-4B 需以 `_statInvalidState` 是否出现非零值作为客观判据。

---

## 5. 第四项：TYPE2、通道与采样率配置复核

| 项目 | 代码值 | 驱动/SoC 依据 | 结论 |
|---|---|---|---|
| 引脚→通道 | `main.cpp:29` `MIC_GPIO=1`；`mic_adc.cpp:67` `_chan = gpio - 1 = 0` | `soc/adc_channel.h`：`ADC1_GPIO1_CHANNEL = ADC1_CHANNEL_0`、`ADC1_CHANNEL_0_GPIO_NUM = 1` | [已确认] 一致 |
| TYPE2 位域 | `data = v & 0xFFF`；`channel = (v>>13)&0xF`；`unit = (v>>17)&0x1`（`:289-295, 302`） | esp32s3 `hal/adc_types.h`：TYPE2 = `data[11:0]`、`reserved12[1]`、`channel[13:16]`、`unit[17]` | [已确认] 一致 |
| 位宽 | `pattern.bit_width = MIC_DMA_BIT_WIDTH = 12` | `SOC_ADC_DIGI_MAX_BITWIDTH = 12`；该字段在 `adc_digi_pattern_config_t` 中为 `uint8_t`（**原始位宽值，非枚举**） | [已确认] 合法 |
| 衰减 | `pattern.atten = ADC_ATTEN_DB_12` | `adc_atten_t`：`ADC_ATTEN_DB_12 = 3`（12 dB，约 0~3.1 V） | [已确认] 与改造前一致 |
| 输出格式 | `cfg.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2` | S3 支持 TYPE2（12 bit 下 `data` 12 位） | [已确认] |
| 转换模式 | `cfg.conv_mode = ADC_CONV_SINGLE_UNIT_1`；`adc1_chan_mask = 1<<0`；`adc2_chan_mask = 0`；`pattern_num = 1` | 单通道、仅 ADC1 | [已确认] 单一 unit/channel，与解析时 `unit==0 && channel==0` 的过滤自洽 |
| 采样率 | `cfg.sample_freq_hz = 50000` | `driver/adc.h`：合法区间 611~83333 Hz；`SOC_ADC_SAMPLE_FREQ_THRES_HIGH=83333` | [已确认] 在区间内 |
| 缓冲自校验 | `1024 % 4 == 0`、`4096 % 4 == 0`、`16384 > 1024` | 驱动内部对 `size % 4` 有断言（反汇编 `extui len,0,2` + 错误日志 501 行）；`SOC_ADC_DIGI_RESULT_BYTES = 4` | [已确认] 不会触发断言 |

### 5.1 采样率的边界（必须区分的两点）

- **请求值 50000 Hz 合法且被驱动接受**。[已确认]
- **实际输出速率不等于请求值**：头文件明确 `Fs = Fd / interval / 2`，`interval` 为**整数**、`Fd` 由时钟分频得到，因此存在量化误差；`Fd`/`interval` 的具体取值在预编译 `libhal.a` 内，静态无法给出精确结果。**[待真机]** 这也解释了为什么不能仅凭"配置了 50000"就断言 PCM 恰好 16 kHz。
- 影响传导：若实测实际采样率为 F，则 PCM 输出率 ≈ F × 0.320007，语音音高按 F/50000 缩放（F=48 kHz 时约低 4%）。

### 5.2 需注意的隐式假设（非本阶段缺陷）

- `_chan = static_cast<adc1_channel_t>(gpio - 1)`（`:67`）依赖"**S3 上 GPIO1~GPIO10 线性对应 ADC1_CH0~CH9**"这一前提，对 `MIC_GPIO=1` 成立；若将来改用 GPIO11 以上或 ADC2 引脚，该映射会**静默错误**。建议在换脚时显式映射（本阶段不改）。

---

## 6. 第五项：原算法参数未被改动

与 `git show HEAD:firmware/esp32/src/audio/mic_adc.cpp`（OP-4A 之前基线）逐项比对，`processSample()` 与旧 `readRawBatch()` 循环体**算法等价**：

| 参数/步骤 | 基线（HEAD） | 当前 | 一致性 |
|---|---|---|---|
| DC 跟踪 | `_dcState += (raw - _dcState) >> MIC_DC_TRACK_SHIFT`（shift=8） | 同（`:363`） | 一致 |
| 输入限幅 | `0 ~ MIC_ADC_MAX_VALUE(4095)` | 同（`:350-358`） | 一致 |
| 去 DC 后限幅 | `±32767/-32768` | 同（`:371-377`） | 一致 |
| 一阶低通 | `alpha = MIC_LP_ALPHA_FIXED(6554)`、`oneMinus = 8192 - alpha(1638)`、`_lpState = acc >> 13` | 同（`:344-391`） | 一致 |
| 重采样 | `phaseStep = 20971`（0.32×65536≈20971） | 同（`:336`） | 一致 |
| 软件增益 | `_lpState << MIC_GAIN_SHIFT(1)` + 限幅 | 同（`:404-412`） | 一致 |
| 环形缓冲 | `MIC_OUT_RING_SAMPLES = 4096`，满则覆盖最旧 | 同（`:425-448`） | 一致 |
| 输出计数 | `_outCount` / `_outTail` 推进逻辑 | 同 | 一致 |

结论：**算法层零改动**，仅"取样本来源"从 `adc1_get_raw` 轮询替换为 DMA 批量读取。**[已确认]**

---

## 7. 缺陷与风险清单（按是否影响 OP-4B 分级）

| 编号 | 类型 | 描述 | 影响 | 是否阻止 OP-4B |
|---|---|---|---|---|
| D1 | 文档缺陷 | `OP4A_ADC_DMA_INTEGRATION_REPORT.md:144` 将 `INVALID_STATE` 描述为"驱动未可读状态（未启动/已停）"；`:231` 又称其为"未能取到数据"。二者均与驱动实际行为（ring buffer 满的粘滞标志，且该次数据有效）不符 | 会误导故障判断与 OP-4B 判据 | 否，但**必须更正口径** |
| D2 | 统计语义缺陷（代码级，不阻塞） | `_statOverflow`（`:257-258`）统计的是"0x103 返回次数"，含空读，且粘滞后持续累加，与丢块/丢样数无对应关系 | 日志会显示巨大 overflow 值，误判为硬件异常 | 否，改为以 `_statInvalidState>0` 作布尔判据 |
| D3 | 可观测性缺口 | 无 L1（已读原始样本）与 L3（PCM 写入）计数 | PCM 输出率只能估算 | 否，用第 3.2 节 `read()` 计时法间接验证 |
| D4 | 设计缺口 | 无 `adc_digi_stop` / 运行时重配路径；粘滞标志只能靠复位清除；`dmaStart` 失败后 `_dmaUnknown=true` 永不重试（`:197`） | 无法运行时静音/换采样率；一次启动失败需重启 | 否（OP-4B 不涉及动态重配） |
| D5 | 音频质量风险 | 缓冲满时 ISR 丢**整块 1024 B（5.12 ms）**，波形硬切且无丢样标记 | 可能被听辨为咔哒/相位跳变 | 否，需真机听辨 |
| D6 | 隐含假设 | `_chan = gpio - 1` 仅对 GPIO1~GPIO10 成立 | 换脚会静默错误 | 否 |
| D7 | 参数不确定 | 50 kHz 为请求值，实际速率受 `Fd/interval` 整数量化 | PCM 实际可能偏离 16 kHz，影响音高 | 否，OP-4B 首项即验证 |
| D8 | 使用约束 | 驱动 `adc_digi_read_bytes` 反汇编中**无 `ctx` 空指针校验**，未初始化即调用会访问非法地址 | 崩溃风险 | 否（`_dmaStarted` 守卫有效，**勿移除**） |

**结论：无阻止 OP-4B 的代码缺陷。** D1/D2 属口径与判据问题，D3 属观测能力问题，三者均不要求本阶段改代码。

---

## 8. 对 `OP4A_ADC_DMA_INTEGRATION_REPORT.md` 的勘误

| 报告位置 | 原表述（摘要） | 复核结论 | 建议表述 |
|---|---|---|---|
| 第 144 行 | `_statInvalidState`：驱动未可读状态（未启动/已停），仅计数 | **错误**。`read_bytes` 反汇编中不含"是否已启动"检查（`ctx[57]`）；0x103 的唯一来源是 `ctx[56]` 溢出粘滞标志。0x103 也出现在"重复调用 `adc_digi_start`"，但那条路径与 `read_bytes` 无关 | "ring buffer 曾写满的粘滞标志；返回该码时本次数据仍有效" |
| 第 146 行 | `_statOverflow` 与 `INVALID_STATE` 同步累加 | 事实正确，但未说明"该计数 ≠ 丢块数" | 补充语义说明（见 D2） |
| 第 231 行 | 该计数语义为"未能取到数据"，不等价于硬件 FIFO 溢出 | 前半句不准确（有数据时也会返回该码） | "该计数为粘滞标志置位期间的读取次数，既非丢块数也非丢样数" |
| 第 229 行 | 缓冲深度 81.92 ms，>82 ms 阻塞可能溢出丢样本 | **正确**，与本次时序账一致 | 保留 |
| 第 227 行 | 50 kHz 未验证，实际输出速率需硬件测量 | **正确**，并被本次 `Fs=Fd/interval/2` 分析强化 | 保留 |

---

## 9. OP-4B 待真机验证清单（判据已按本报告修正）

| 编号 | 验证项 | 方法（不改代码） | 期望/判据 |
|---|---|---|---|
| V1 | 实际 ADC 采样率 | 串口 `samples` 在已知墙钟窗口内的增量 | 30 s 增量 ≈ **1.5×10⁶**（±5%）；显著偏低说明 `Fs` 量化或丢样 |
| V2 | PCM 输出率 ≈16 kHz | 连续 `read(buf, N)` 累计 16000 样本的耗时 | ≈ **1.000 s**（±5%，3~5 次均值） |
| V3 | 是否发生溢出丢块 | `_statInvalidState` 是否出现非零 | 稳态静默 + 稳态联网两种场景下均应为 0；非零即"曾丢 ≥1 块（5.12 ms）" |
| V4 | 长阻塞敏感性 | 制造 100~200 ms 主循环阻塞（如触发一次大文件下载/扫描）后观察 V3 | 允许出现非零，但不得持续增长到"每秒都在增加"（那意味着持续消费不足） |
| V5 | 音频连续性 | 录制 10 s 语音，听辨咔哒/断字；对比 V3 | 无咔哒 且 V3=0 → 通过 |
| V6 | 音高一致性 | 播放 1 kHz 校准音或比对已知语音 | 与改造前基线无明显音高偏差（若 V1 偏差 >0.5%，则需评估重采样比修正，属下一阶段议题） |
| V7 | 信号质量 | 静默 RMS、有语音 RMS、DC 偏移 | 静默 RMS 与改造前基线同量级；DC 偏移被跟踪正常收敛 |
| V8 | 日志可读性 | 检查 `logDmaStats()` 每 30 s 输出 | `read_ok` 应持续增长（若见 `read_ok=0` 且 `invalid_state` 增长，按第 2.4(c)(e) 节解读为粘滞，而非硬件损坏） |

---

## 10. 附录：证据出处索引

**应用源码**（`firmware/esp32/src/audio/`）
- `mic_adc.h:87/90/94/98/102/106/109` — `MIC_DMA_SAMPLE_HZ=50000`、`BIT_WIDTH=12`、`STORE_BYTES=16384`、`INTR_BYTES=1024`、`READ_BYTES=4096`、`READ_TIMEOUT_MS=0`、`STAT_LOG_MS=30000`
- `mic_adc.h:32/33/53/60/67/73/80` — 50000/16000 目标率、`OUT_RING=4096`、`GAIN_SHIFT=1`、`LP_ALPHA=6554`、`DC_TRACK_SHIFT=8`、`POLL_US=2000`
- `mic_adc.cpp:132/142` — `adc_digi_initialize` 成功；`:169-177` 配置失败即 deinit；`:187-197` 启动失败即 deinit + `_dmaUnknown`；`:202` `_dmaStarted=true`
- `mic_adc.cpp:225-265` — 读取与返回码分类（0x103 分支仅计数，不早退）
- `mic_adc.cpp:278/304/310/314` — 非 4 字节、通道不符、值越界、`_statSamples++`
- `mic_adc.cpp:336/344/363/391/404/425-448` — 算法参数与环形缓冲覆盖逻辑
- `mic_adc.cpp:494-521` — `poll()` 的 `MIC_POLL_US` 门限与"每次读一块"
- `main.cpp:29` — `MIC_GPIO = 1`；`main.cpp:488/1158` — `poll()` 调用点

**驱动反汇编**（`libdriver.a` → `adc.c.obj`，`esp32s3` 目标）
- `adc_digi_read_bytes`：0x1c（超时 0x107）、0x25-0x3a（memcpy/return item）、0x56（回填长度）、0x58-0x60（按 `ctx[56]` 选 0x103 或 `len&3`）
- `adc_dma_in_suc_eof_callback`：0x2c-0x49（send/loop）、0x4c-0x54（失败置 `ctx[56]=1` 并丢块）
- `adc_digi_start`：0x16-0x35（已启动→0x103）、0x45-0x48（写 `0x0100` 清标志 + 置启动）
- `adc_digi_stop`：0x35（仅清 `ctx[57]`）

**IDF 4.4.7 头文件**
- `driver/adc.h:443-445` — `sample_freq_hz` 区间 611~83333 与 `Fs = Fd/interval/2`
- `driver/adc.h` — `adc_digi_read_bytes` 文档：`ESP_ERR_INVALID_STATE`"通常意味着采样率高于任务处理速度"（与本次反汇编一致）
- `hal/adc_types.h`（esp32s3）— TYPE2 位域、`adc_atten_t`（`ADC_ATTEN_DB_12 = 3`）、`adc_digi_pattern_config_t.bit_width` 为 `uint8_t`
- `soc/adc_channel.h` — `ADC1_GPIO1_CHANNEL = ADC1_CHANNEL_0`、`ADC1_CHANNEL_0_GPIO_NUM = 1`
- `soc/soc_caps.h:62-64` — `SOC_ADC_DIGI_MAX_BITWIDTH=12`、`SOC_ADC_DIGI_RESULT_BYTES=4`、`SOC_ADC_DIGI_DATA_BYTES_PER_CONV=4`

**基线比对**
- `git show HEAD:firmware/esp32/src/audio/mic_adc.cpp`（第 95/98/104/105/131/161/175/186/203 行）— 与当前参数逐项一致

---

## 11. 只读声明

本次复核全过程仅执行读取、列目录、反汇编、`git show`/`git status`（只读）操作：
- 未修改 `mic_adc.cpp` / `mic_adc.h` 或任何其他源码、配置文件；
- 未烧录、未连接或操作设备；
- 未执行任何 Git 写操作（无 add/commit/checkout/stash）；
- 未修改独立 DMA 探针工程；
- 未升级 SDK。

本报告为唯一新增文件（工程根目录）。
