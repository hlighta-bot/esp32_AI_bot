# OP-4D.3D 定点只读审查报告
## ADC 返回码语义 × 采样率锚点 × M1 裁定 × M3 日志字段设计

| 项 | 内容 |
|---|---|
| 阶段 | OP-4D.3D（OP-4D.3C 的定点延伸审查） |
| 对象 | `firmware/esp32/src/audio/mic_adc.cpp`（766 行）、`firmware/esp32/src/audio/mic_adc.h`（355 行） |
| 工程 | `/home/hqb/projects/esp32-voice-ai`，`HEAD=25afd3bbb942ddd789426796e1544b5219ac7897` |
| 目标芯片 | ESP32-S3 N16R8（env `esp32-s3-n16r8-wifi`），Arduino framework 预编译 `tools/sdk/esp32s3/lib/libdriver.a` |
| 审查性质 | **只读**：未改源码、未编译、未烧录、未复位、未操作串口、未改 NVS、未做 Git 写操作、未删除/移动任何既有报告 |
| 审查时间 | 2026-11-24 |
| 结论摘要 | **有限通过**。M1 裁定为「**不应按 3C 原提案实施，改为按实际有效数据与时间间隔判断**」；另发现 2 项高于 M1 优先级的观测项（P0-obs-1 空读清零窗口进度、P0-obs-2 消费节奏决定自适应是否生效），均为静态推断，须以 M3 日志真机值确认 |

---

## 1. 对象与哈希核对（A0）

### 1.1 SHA256 实测值

| 文件 | 实测 SHA256 | OP-4D.3B 交付值 | 判定 |
|---|---|---|---|
| `mic_adc.cpp` | `1cf4656a5db1e96d36f57698c39b18c6bcb8fe709b655f931ded36b9b4fc637e` | `1cf4656a…fc637e` | **一致** |
| `mic_adc.h` | `d7b8c27c0dcdb7a86d582960c83a386dd1e0e80039cd1f6537d0c4f1d90a4f3a` | `d7b8c27c…aa4f3a` | **一致** |

核对结论：本次审查对象与 OP-4D.3B 交付物为同一份代码内容，审查结论可直接适用于 3B 交付基线。`git status` 显示两文件为 `M`（相对 HEAD 有工作区改动），说明 3B 的改动仍处于未提交状态；这与"哈希与交付值一致"不冲突，未触发停止条件。

### 1.2 审查基线常量（全部取自 `mic_adc.h`，未做任何修改）

| 宏 | 值 | 行号 | 物理含义 |
|---|---|---|---|
| `MIC_DMA_SAMPLE_HZ` | 50000 | 100 | ADC 请求采样率（设计假设，非实测事实） |
| `MIC_TARGET_SAMPLE_HZ` | 16000 | 33 | 重采样目标率 |
| `MIC_RESAMPLE_Q16` | 65536 | 76 | Q16 基准（step=65536 ⇔ 1:1 等采样） |
| `MIC_DMA_STORE_BYTES` | 16384 | 110 | DMA ring 容量 = 4096 样本 = **81.92 ms** 生产量 |
| `MIC_DMA_INTR_BYTES` | 1024 | 114 | 每次 ISR 搬运 = 256 样本 = **5.12 ms** 生产量 |
| `MIC_DMA_READ_BYTES` | 4096 | 118 | 单次应用读取上限 = 1024 样本 = 20.48 ms 生产量 |
| `MIC_DMA_READ_TIMEOUT_MS` | 0 | 122 | 非阻塞读取（timeout=0） |
| `MIC_POLL_US` | 2000 | 95 | poll 门限 2 ms |
| `MIC_RATE_WIN_SAMPLES_FIRST` | 1024 | 81 | 首窗样本阈值 |
| `MIC_RATE_WIN_SAMPLES` | 8192 | 82 | 常规窗样本阈值 |
| `MIC_FS_IN_EST_MIN/MAX_HZ` | 8000 / 96000 | 79-80 | 估计钳位区间 |
| `MIC_AA_CUTOFF_HZ` | 7200 | 83 | 抗混叠截止 |

---

## 2. A. `adc_digi_read_bytes` 返回值处理逐行追踪

### 2.1 应用层逐行路径（`mic_adc.cpp`）

| 行号 | 语句 | 作用 |
|---|---|---|
| 234 | `void MicAdc::readRawBatch()` | 单批读取入口 |
| 236 | `uint32_t got = 0;` | 局部输出参数，**每批清零** |
| 238-243 | `adc_digi_read_bytes(_dmaBuf, MIC_DMA_READ_BYTES, &got, MIC_DMA_READ_TIMEOUT_MS)` | 非阻塞读取，`timeout=0` |
| 253 | `if (rc == ESP_OK) {` | 分支 1 |
| 255-256 | `if (got > 0) { _statReadOk++; }` | 有数据成功 |
| 257-263 | `else { _statTimeout++; _rateWinBaseSamples=_statSamples; _rateWinStartUs=micros(); }` | 零字节成功（**已在 §2.2 证明不可达**），锚点重置 |
| 265-273 | `else if (rc == ESP_ERR_TIMEOUT) { _statTimeout++; 锚点重置 }` | 超时无数据，锚点重置 |
| 274-279 | `else if (rc == ESP_ERR_INVALID_STATE) { _statInvalidState++; _statOverflow++; }` | **仅计数，不动锚点、不丢弃 `got`** |
| 280-282 | `else { _statOtherErr++; }` | 其它返回码，同样不丢弃 `got` |
| 284-286 | `if (got == 0) return;` | 唯一的"提前返回"判据，**依据 `got` 而非 `rc`** |
| 288-290 | `got` 上限钳位到 4096 | 防御性 |
| 296-299 | `(got % 4) != 0 → _statNonMult4++, 截断余数` | 只处理完整 TYPE2 记录 |
| 301 | `records = got / 4` | 待解析记录数 |
| 305-330 | 逐条解析 `unit/channel/range` 校验，失败则 `continue` | 无效样本次类计数 |
| 333 | `_statSamples++;` | **有效样本累计（唯一累加点）** |
| 335 | `processSample(rawData)` | 进入 DC 跟踪 / 重采样链路 |
| 343 | `updateInputRate();` | 每批末尾一次率观测 |

### 2.2 驱动层指令级事实（本次现场复现，esp32s3 `libdriver.a`）

对 `adc_digi_read_bytes` 反汇编（成员 `m29_/m30_`，本次重新提取）：

```
 0x14  callx8  xRingbufferReceiveUpTo(rb, &size, timeout, 4096)   // rb = ctx[48]
 0x1c  bnez    a10, 0x25            // a10 = item 指针；NULL 走超时路径
 0x1e  *out_length = 0
 0x20  return  0x107                // ESP_ERR_TIMEOUT（唯一能返回 got==0 的出口）
 0x25  memcpy(buf, item, size)      // 数据先落地
 0x31  vRingbufferReturnItem(rb, item)
 0x3f  a3 = size & 3
 0x42  beqz    a3, 0x56
 0x44..0x53  __assert_func(..., 0x1f5)   // size 非 4 字节对齐 → 断言（默认 panic）
 0x56  *out_length = size           // got 在返回码判定之前写入
 0x5a  a4 = 0x103                   // 预置 ESP_ERR_INVALID_STATE
 0x5d  a2 = byte[ctx+56]            // 溢出粘滞标志
 0x60  moveqz a4, a3, a2            // ctx[56]==0 → a4=size&3（0 或 1..3），否则保持 0x103
 0x65  return a4
```

同时现场复现三条相关事实（与 OP-4A.1 §2.1/§2.3 结论一致）：

| 函数 | 指令证据 | 语义 |
|---|---|---|
| `adc_dma_in_suc_eof_callback` | `callx8 xRingbufferSendFromISR; bnez a10, 循环; movi a2,1; s8i a2, a4, 56` | 单块入队失败 → **`ctx[56]=1`（粘滞溢出）**，该块被丢弃，ISR 继续处理后续块 |
| `adc_digi_start` | `movi a8, 0x100; s16i a8, a2, 56` | 16-bit 写 `ctx+56 = 0x0100` ⇒ **byte56=0（清粘滞）、byte57=1（置已启动）** |
| `adc_digi_stop` | `movi a2,0; s8i a2, a10, 57` | 仅清 `ctx[57]`，**不清 `ctx[56]`** |
| `adc_digi_initialize` | `movi a11, 2 → xRingbufferCreate(size, RINGBUF_TYPE_BYTEBUF)` | ring 为**字节流**类型，`ReceiveUpTo` 可跨多个 1 KB 块拼接返回 |

### 2.3 各返回码行为矩阵（结论表）

| 返回码 | 值 | `got` | 是否含有效数据 | 是否调用 `processSample` | `_statSamples` | 锚点是否重置 | 应用层是否丢弃 |
|---|---|---|---|---|---|---|---|
| `ESP_OK` | 0 | `>0`（1024 的整数倍，≤4096） | **是** | 是（逐条校验通过者） | **累加** | 否 | 否 |
| `ESP_OK` | 0 | `==0` | **不可达**（驱动唯一 `got=0` 出口先写 `*out_length=0` 并返回 0x107） | 否 | 不变 | 该分支虽写了重置，但为**死代码** | 提前 return |
| `ESP_ERR_TIMEOUT` | 0x107 | `==0`（结构必然） | **否** | 否 | 不变 | **是**（271-272） | 提前 return（284） |
| `ESP_ERR_INVALID_STATE` | 0x103 | **`>0` 且必然**（切到 0x5a 的前提是 `item != NULL`，而 `*out_length` 于 0x56 已赋值） | **是（非"可能"）** | 是 | **累加** | **否**（274-279 只计数） | 否 |
| `size & 3` | 1..3 | `>0` | 是 | 是（余数字节被 298 行截断） | 累加 | 否 | 否，但 **0x44 处 `__assert_func` 会先触发**（默认 panic），故实践不可达 |
| 其它 | — | 未定义 | 否（`got==0` 时 284 行提前返回） | 否 | 不变 | 否 | 由 `got` 决定 |

**A 部分结论**：应用层的"是否处理数据"完全由 `got` 决定，与 `rc` 解耦；`rc` 只影响统计计数与"两处锚点重置"。`ESP_ERR_INVALID_STATE` 分支**在结构上不可能出现 `got==0`**，因此该分支被执行的每一批都携带真实有效样本，并被正常解析、计数、送入重采样。

---

## 3. B. 状态变量追踪与锚点行为分析

### 3.1 变量读写表

| 变量 | 声明 | 语义 | 写入点 | 读取点 |
|---|---|---|---|---|
| `_statSamples` | h:351 | 累计有效样本 | cpp:333（唯一） | 261/271/496/516/544/605 日志 |
| `_rateWinBaseSamples` | h:273 | 窗口起点样本锚点 | cpp:261, 271, 496, 516, 544 | cpp:500（`newSamples` 差） |
| `_rateWinStartUs` | h:272 | 窗口起点墙钟锚点 | cpp:262, 272, 495, 514, 543 | cpp:493, 510（`dtUs`） |
| `_rateUpdates` | h:274 | 已采纳窗口数 | cpp:541 | cpp:501, 530, 549 |
| `_fsInEst` | h:271 | 平滑后输入率估计（初值 16000） | cpp:532, 536 | cpp:526, 534, 564, 579, 605 |
| `_stepQ16` | h:257/262 | 重采样步进 Q16（初值 65536） | cpp:572（`applyInputRate`） | 重采样消费端 |
| `_aaAlpha` | h:280 | 抗混叠一阶系数（初值 8192） | cpp:596, 601 | 重采样链路 |
| `_lastPollUs` | h:311 | poll 门限时间戳 | cpp:645 | cpp:644 |
| `_statReadOk/_statTimeout/_statInvalidState/_statOverflow/_statOtherErr/_statNonMult4/_statInvalidChannel/_statInvalidSample` | h:343-350 | 分项计数 | 见 §2.1 | 605 日志 |
| 异常窗口状态 | — | **代码中不存在**显式的"窗口作废/丢弃"状态；唯一的窗口重置动作就是 `_rateWinStartUs/_rateWinBaseSamples` 双写 | — | — |

### 3.2 `updateInputRate()` 伪代码（现状，含行号）

```
updateInputRate():                                  // 491
  if _rateWinStartUs == 0:                          // 493 首调用
      _rateWinStartUs = micros(); _rateWinBaseSamples = _statSamples; return
  newSamples = _statSamples - _rateWinBaseSamples   // 500
  winTarget  = (_rateUpdates == 0) ? 1024 : 8192    // 501-503
  if newSamples < winTarget: return                 // 505（窗口未满，进度保留）
  nowUs = micros(); dtUs = nowUs - _rateWinStartUs  // 509-510
  if dtUs < 1000: 重置锚点; return                  // 512-517
  fsEst = clamp(newSamples * 1e6 / dtUs, 8000, 96000)   // 519-524
  if _rateUpdates == 0: _fsInEst = fsEst            // 530-532 首窗直接采纳
  else:                 _fsInEst = (_fsInEst*3 + fsEst)/4   // 534-536 一阶平滑
  _rateUpdates++                                    // 541
  重置锚点                                          // 543-544
  if 首窗 或 变化≥1.5%: applyInputRate()            // 547-550
```

### 3.3 五类情形下锚点行为与风险

| # | 情形 | 驱动 `rc` / `got` | 锚点行为（现状） | 估计影响 | 风险判定 |
|---|---|---|---|---|---|
| S1 | **INV_STATE 且伴有效样本**（正常粘滞流） | 0x103 / 1024~4096 | **不重置**，窗口按真实节奏推进，样本持续累加 | 无偏差：样本数与墙钟同步增长，`fsEst` 自洽 | **无风险**。这正是 §2.3 证明的"必然伴数据"常态，不存在停滞 |
| S2 | **确无样本**（ring 空） | 0x107 / 0 | 每次空读都重置双锚点 | 该次空读期间积累的窗口进度**全部作废**（最多丢 8192 样本进度） | **中风险（P0-obs-1）**：进度清零是"沿用 3B 设计"（注释称"停滞不污染估计"），但稳态空读频繁时会使窗口**永不达标** |
| S3 | **应用阻塞 100 ms** | 恢复首批 0x103 / 1024（**必溢出**，>81.92 ms） | **不重置** → 窗口跨越阻塞段 → 分母含 100 ms，分子只含 recovery 批的样本 | 按 §3.4 定量：`fsEst` 低估 **30%~44%**（首窗场景可达 66%~90%）；平滑后 `_fsInEst` 下移 → `step` 变小 → 输出率偏低 | **高风险**，是 3C-A1 的真实关切点 |
| S4 | **DMA 停产 100 ms**（ADC 停转/驱动异常） | 持续 0x107 / 0 | 每次空读重置双锚点 → 恢复首窗从新起点开始 | 无污染：停产段被排除在窗口外 | **无风险**。这说明"零数据停滞"已被现有设计覆盖 |
| S5 | **积压集中读取**（poll 慢于生产） | 0x103 或 0 / 4096 连续多批 | 不重置，窗口按"消费节奏"推进 | 每次读到的是**历史数据**，但 `dtUs` 是**消费时间**：256 样本/2 ms ⇒ `fsEst`=128 kHz → 钳位 96 kHz → 高估 92%；窗口结束时 `fsEst` 被钳位污染 | **中风险（P0-obs-2）**：`fsEst` 用"读取时刻"当"生产时刻"，积压时系统性高估 |

### 3.4 S3 / S5 定量（`fs`真实=50 kHz、读上限 1024 样本/批）

主循环阻塞 `T=100 ms`（DMA 生产 5000 样本，ring 仅容 4096 ⇒ 丢 ≥904 样本），恢复首批读走 256 或 1024 样本：

| 窗口起点已累计 `n0` | 阻塞前时长 | 恢复批 `got` | 窗口 `dt` | `fsEst` | 相对 50 kHz 低估 |
|---|---|---|---|---|---|
| 256 | 5.1 ms | 256 | 105 ms | 4.9 kHz | **90.3%**（触发下限钳位 8 kHz） |
| 1024（首窗阈值） | 20.5 ms | 256 | 121 ms | 10.6 kHz | **78.8%** |
| 1024 | 20.5 ms | 1024 | 121 ms | 17.0 kHz | **66.0%** |
| 8192（常规窗） | 163.8 ms | 256 | 264 ms | 32.0 kHz | **36.0%** |
| 8192 | 163.8 ms | 1024 | 264 ms | 34.9 kHz | **30.1%** |

即：**窗口越接近满阈值时被停滞截断，低估率越小（30%~36%）；窗口越新，低估越剧烈（66%~90%）**。OP-4D.3C 记录的"约 38% 低估"落在满窗场景上界附近，与本次计算量级一致，但 3C 报告原文在本次只读范围内**未找到落盘副本**（工程根目录、temp、output 均无 `OP4D_3C_review.md`），故该数值按"历史证据未复核"处理。

S5 定量（消费节奏 vs 生产节奏）：

| poll 有效间隔 | 每次可读 | 消费能力 | 与生产 200 kB/s 对比 | 结果 |
|---|---|---|---|---|
| 2 ms（门限） | 0 或 1024 B | 512 kB/s | 2.6× 余量 | 约 **61% 的 poll 为空读**（1024 B 块需 5.12 ms 才攒够） |
| 5.12 ms | 1024 B | 200 kB/s | 1.0× | 临界平衡 |
| >5.12 ms | 1024~4096 B | <200 kB/s | 不足 | **持续积压 → 溢出 → `ctx[56]` 粘滞 → 0x103 成为稳态** |

**关键推论（P0-obs-1）**：若 poll 有效间隔 < 5.12 ms，则每两次"有数据"之间**必然插入空读**，而每次空读都执行 261-262 行的锚点重置 ⇒ `newSamples` 始终只等于单批样本数（≤256）< `winTarget`（1024/8192）⇒ **`_rateUpdates` 恒为 0，`_fsInEst` 恒为初始 16000，`_stepQ16` 恒为 65536（1:1 等采样）**，自适应重采样从未生效。若 poll 有效间隔 > 5.12 ms，则走向持续积压与 0x103 粘滞。**两种稳态都不健康**，且这是比 3C-M1 优先级更高的缺陷。

上述为静态代码 + 时序推演结论，`_rateUpdates` 的真机值可一次性判定属于哪一支（见 §5 M3 字段 `upd`），故标注为**待真机确认**。

---

## 4. C. OP-4A.1 / OP-4A.2 证据的适用性复核

| 历史结论 | 出处 | 本次复核方式 | 复核结果 | 适用条件 |
|---|---|---|---|---|
| `0x103` 为"ring buffer 满"粘滞标志，发生时数据仍有效 | 4A.1 §2.1 | 现场反汇编 `adc_dma_in_suc_eof_callback`：`SendFromISR` 失败 → `s8i 1, ctx+56`；`adc_digi_start` 用 `s16i 0x0100` 同时清 byte56 | **成立（已复核）** | 仅对 ESP32-S3 + legacy `adc_digi` 驱动 + 该 framework 预编译库成立；IDF 5.x `adc_continuous` 新 API 不适用 |
| 粘滞期持续返回 `0x103`，直至 `stop→start` 或复位 | 4A.1 §2.3 | `adc_digi_stop` 只清 `ctx[57]`，不清 `ctx[56]`；`adc_digi_start` 才写 `0x0100` | **成立（已复核）** | 同上 |
| `0x103` 时 `got>0` **必然**（数据 memcpy 先于返回码判定） | 4A.2 §2.2 | 本次反汇编 0x56 处 `*out_length=size` 在 0x5a 预置 0x103 之前；`got==0` 唯一出口在 0x1e-0x20 且返回 0x107 | **成立（已复核）**——本次独立复现，**不是"可能"而是"必然"** | 调用方需 `timeout` 参数任意值均可（`item==NULL` 时一律 0x107），`timeout=0` 只是不阻塞 |
| `0x103` 既含 `got>0` 也含 `got==0`（无数据空读） | 4A.1 §2.4(e) | 与上一条直接冲突；指令级不成立 | **不成立**，且 4A.2 §9 已把该项列为勘误 | 属 4A.1 早期未反汇编到 `*out_length` 写入时序时的推测 |
| 应用层不因 `rc` 丢弃数据；`_statOverflow` 语义为"粘滞期带数据读取次数"而非丢块数 | 4A.2 §4 | 应用层 284 行只依 `got` 判断，274-279 不动 `got` | **成立（已复核）** | 与本次 A 部分结论一致 |
| 稳态消费能力充裕（2 MB/s，10× 余量） | 4A.1 §4 | 该结论假定单次可读满 4096 B；但 `MIC_POLL_US=2000` 时 ring 平均只有 ~400 B，且 `ReceiveUpTo` 受"块 1024 B"粒度约束，实际每批多为 1024 B 或 0 | **需限定条件**：仅当 poll 有效间隔 ≥20.48 ms 才可能读满 4096 B | 本次新增限定，属对 4A.1 结论的**适用范围收窄**，非推翻 |

**冲突化解结论**：OP-4A.1/4A.2 的"INV_STATE 伴随有效数据"与"3C 指出的 INV_STATE 分支不重置锚点"**并非同一层面的矛盾**：

1. `INV_STATE` 语义是"ring 溢出过"的历史粘滞标志，不是"本次没有数据"；该分支被走到时**必有**数据并被正常消费（§2.3）。
2. 因此"该分支不重置锚点"在 S1 情形下是**正确**的：数据在流动，锚点应随数据推进。
3. 3C-A1 担心的"停滞低估"实际发生在 **S3（应用阻塞导致丢块）**，此时的判据应是"批次时间间隔是否异常/样本是否缺额"，而 `rc==0x103` 只是这一情形的**伴随现象**，既非充分也非必要（若阻塞后先 `stop/start` 清标志，恢复首批将返回 `ESP_OK`，污染依旧存在）。

故 4A 系列证据适用于说明"0x103 不代表无数据"，**不适用于**为"是否重置锚点"提供判据——这正是 M1 需要在 D 部分重新裁定的原因。

---

## 5. D. M1 唯一裁定与最小伪代码

### 5.1 3C-M1 原提案

> 在 `ESP_ERR_INVALID_STATE` 分支（cpp:274-279）补 2 行，使 `_rateWinBaseSamples = _statSamples; _rateWinStartUs = micros();`，理由：该分支不重置锚点会让停滞污染率估计。

### 5.2 唯一裁定

> **裁定：M1「不应按 3C 原提案实施」，改为「按实际有效数据与时间间隔判断」（第三选项）。**

即在 `updateInputRate()` 入口按"本批有效样本数是否为零"与"距上一批的实际时间间隔是否超阈值"两个**与返回码无关**的量来重建窗口，`ESP_ERR_INVALID_STATE` 分支保持现状（只计数，不动锚点）。

### 5.3 裁定依据（三重反证）

**反证一：前提不存在。** 3C-M1 的前提是"该分支代表停滞/无数据"。本次指令级证明（§2.2、§2.3）该分支**结构上不可能** `got==0`，其执行时数据必然被解析并计入 `_statSamples`（cpp:333）。在 S1 情形下锚点不动恰恰是正确行为；若在此分支重置，等于把"持续有数据的粘滞流"当成"持续停滞"。

**反证二：粘滞性会导致自适应永久冻结。** `ctx[56]` 一旦置位，只有 `adc_digi_start`（s16i 0x0100）或复位能清除（§2.2/§4）。若按 3C 提案在每次 `0x103` 后重置双锚点，则粘滞期内：

- 每批入口即把 `_rateWinBaseSamples` 对齐到当前 `_statSamples`；
- `newSamples` 只剩本批样本（≤1024，`MIC_DMA_READ_BYTES/4`）；
- `winTarget` 为 8192（首窗 1024 也仅在恰好读满 4096 B 时边界相等，而判据是 `newSamples < winTarget` 才 return，1024 恰好可通过，但下一批立即被重置）；
- ⇒ `_rateUpdates` 停止增长，`_fsInEst` 冻结在最后一次估计值，`applyInputRate()` 不再调用，抗混叠系数与步进**永久停留在旧值**。若粘滞恰在首窗前发生（`_rateUpdates==0`），则 `_fsInEst` 永远保持初值 16000、`_stepQ16` 永远 65536 ⇒ **重采样退化为 1:1，输出率=输入率（≈50 kHz）**，即速度失真 3.125×，回到 OP-4D 要修的原点。

**反证三：判据选错维度。** 同一类污染（窗口跨越丢块段）在"清标志后返回 `ESP_OK`"时同样发生，`rc` 无法识别；反之在"持续粘滞但节奏正常"时 `rc` 恒定 0x103 却毫无污染。以 `rc` 作判据会同时产生漏判与误判。时间间隔 + 有效样本数才是与污染同源的可观测量。

**附：3C-M1 若实施还会与 P0-obs-1 叠加恶化。** 现状已存在"空读即清零窗口进度"（S2），若再让粘滞期每批清零，则观测窗口在两类事件下反复归零，`_rateUpdates` 更难达标。

### 5.4 最小伪代码（仅设计，本阶段不实施）

```cpp
// ---------- mic_adc.h：新增 1 个成员 ----------
uint32_t _lastBatchEndUs;      // 上一批读取结束时刻；构造函数初始化列表加 _lastBatchEndUs(0)

// ---------- mic_adc.cpp readRawBatch()：2 处改动 ----------
// 1) 局部计数（236 行附近）
uint32_t valid = 0;                 // 本批通过校验、实际送入 processSample 的样本数

// 2) 循环内（333-335 行处）
_statSamples++;
++valid;
processSample(static_cast<int>(rawData));

// 3) 批末尾（343 行）
updateInputRate(valid);             // 由无参改为带参

// ---------- mic_adc.cpp updateInputRate()：入口插 2 段判断，其余保持 3B 原逻辑 ----------
void MicAdc::updateInputRate(uint32_t valid)
{
    const uint32_t nowUs = micros();

    // (1) 本批无有效样本 → 判定为"无观测价值"，窗口重建（等价于原 got==0 分支的意图，但判据换成 valid）
    if (valid == 0u || _rateWinStartUs == 0u) {
        _rateWinStartUs     = nowUs;
        _rateWinBaseSamples = _statSamples;
        _lastBatchEndUs     = nowUs;
        return;
    }

    // (2) 批次间隔超阈值 → 判定窗口已跨越停滞段（含丢块），丢弃本窗、不更新 _fsInEst / _rateUpdates
    //     阈值取 DMA 满溢时长（16384B/4/50000 = 81.92 ms）之后留余量，建议 100000 us
    const uint32_t gapUs = nowUs - _lastBatchEndUs;
    _lastBatchEndUs = nowUs;
    if (gapUs > MIC_RATE_STALL_US) {          // #define MIC_RATE_STALL_US 100000u
        _rateWinStartUs     = nowUs;
        _rateWinBaseSamples = _statSamples;
        return;
    }

    // ---- 以下完全沿用 3B 现状（500-550 行），不改 ----
    const uint32_t newSamples = _statSamples - _rateWinBaseSamples;
    const uint32_t winTarget  = (_rateUpdates == 0)
        ? static_cast<uint32_t>(MIC_RATE_WIN_SAMPLES_FIRST)
        : static_cast<uint32_t>(MIC_RATE_WIN_SAMPLES);
    if (newSamples < winTarget) return;
    /* ... dtUs < 1000 保护、fsEst 计算与钳位、首窗采纳/一阶平滑、_rateUpdates++、applyInputRate() ... */
}

// ---------- ESP_ERR_INVALID_STATE 分支（274-279）：保持现状，仅计数 ----------
// 不新增任何锚点写入（这是本裁定的核心：否决 3C-M1）
```

设计要点：

| 要点 | 说明 |
|---|---|
| 与 `rc` 完全解耦 | 判定量只有 `valid`（有效样本数）与 `gapUs`（实际间隔），符合"按实际有效数据与时间间隔判断" |
| 覆盖 S3 | 阻塞 ≥100 ms 时 `gapUs` 必超阈值，污染窗口被丢弃，不进入平滑 |
| 覆盖 S4 | DMA 停产时 `valid==0` 走第 (1) 段，与原 `got==0` 行为等价 |
| 覆盖 S1 | 粘滞期每批 `valid>0`、`gapUs≈2 ms`，窗口正常推进，不冻结（修掉 3C-M1 的回归） |
| 不覆盖 S5 | 积压高估需额外的自洽性判据，**不在 M1 范围内**，作为 M3 观测项（§6 `fsraw`/`wdis` 位图）先行取证再决定是否加（见 §7 观察项 3） |
| 改动量 | 头文件 1 行成员 + 构造 1 项 + cpp 3 处 + 函数签名 1 处，无新增动态分配、无新 API 依赖 |

---

## 6. E. M3 日志字段设计（仅设计，不实施）

现状 `logDmaStats()`（cpp:605-630）每 `MIC_DMA_STAT_LOG_MS` 输出一行，字段为 `ok/timeout/inv_state/ovf/non4/bad_ch/bad_sample/other/samples/dc/pcm/fs_in/step`，全部是**累计计数器**，无法回答"自适应是否生效""窗口是否被丢弃"。M3 需补充的是**窗口级观测量**。

### 6.1 字段定义

| 字段 | 建议名 | 类型 | 统计口径 | 用途 | 频率 |
|---|---|---|---|---|---|
| 累计更新次数 | `upd` | `uint32` | `_rateUpdates` 原值 | **`upd==0` 即自适应从未生效**（判定 P0-obs-1/obs-2 分支的唯一直接证据） | 累计，随日志输出当前值 |
| 当前输入率估计 | `fsin` | `uint32` | `_fsInEst`（平滑后） | 与 `fsraw` 对比可判平滑滞后程度 | 采样值 |
| 本窗原始估计 | `fsraw` | `uint32` | 最近一次 `fsEst`（**钳位前**原值） | 区分"真实 50 kHz"与"钳位到 8k/96k 的异常窗口"，是积压/停滞的判别首选 | 保持最近值 |
| 本次返回码 | `rc` | `int32`（打印为 0/263/不同值） | 最近一批 `rc` | 区分 `0x103` 粘滞与 `0x107` 空读的分布 | 最近值 |
| 本次读取字节 | `rd` | `uint32` | 最近一批 `got` | 与 `rc` 交叉：`rc=0x103 且 rd>0` 证粘滞伴数据；`rd=0` 证空读 | 最近值 |
| 本次有效样本 | `val` | `uint32` | 最近一批通过校验并 `processSample` 的数量 | 与 `rd/4` 差值即校验淘汰量 | 最近值 |
| 窗口实际时间 | `wdt` | `uint32`（ms） | 最近一次采纳窗口的 `dtUs/1000` | 与 `wns` 联立复算 `fsraw`，验证"读取时间≠生产时间" | 最近值 |
| 窗口累计样本 | `wns` | `uint32` | 最近一次采纳窗口的 `newSamples` | 同上 | 最近值 |
| 窗口丢弃计数 | `wdis` | `uint32`（位图+计数） | 自上次日志以来因下列原因重建窗口的次数位图：bit0 无有效样本、bit1 间隔超阈、bit2 `dtUs<1000`、bit3 积压超上限 | 直接定位"窗口为何总是不达标" | 区间增量后清零 |
| 最大批次间隔 | `gapmax` | `uint32`（ms） | 自上次日志以来的 `max(gapUs)` | 暴露主循环偶发阻塞（S3 触发源） | 区间最大值后清零 |

### 6.2 输出格式（在现有行后追加，不改动已有字段顺序）

```
[mic] dma ok=%u timeout=%u inv_state=%u ovf=%u non4=%u bad_ch=%u bad_sample=%u other=%u samples=%u dc=%ld pcm=%u fs_in=%u step=%u upd=%u fsraw=%u rc=%d rd=%u val=%u wdt=%u wns=%u wdis=0x%02x gapmax=%u
```

示例（正常稳态，自适应已生效）：

```
[mic] dma ok=1841 timeout=1120 inv_state=0 ovf=0 non4=0 bad_ch=0 bad_sample=0 other=0 samples=471296 dc=2043 pcm=150733 fs_in=50012 step=204800 upd=57 fsraw=49988 rc=0 rd=1024 val=256 wdt=164 wns=8192 wdis=0x01 gapmax=9
```

示例（自适应未生效，`upd=0` 且 `fs_in` 保持初值——即 P0-obs-1 命中）：

```
[mic] dma ok=1902 timeout=3705 inv_state=0 ovf=0 ... samples=487424 dc=2041 pcm=487424 fs_in=16000 step=65536 upd=0 fsraw=0 rc=0 rd=256 val=256 wdt=0 wns=0 wdis=0x01 gapmax=3
```

（`pcm≈samples` 且 `step=65536` 即证明 1:1 等采样，输出率等于输入率。）

### 6.3 低频输出策略

| 策略 | 设计 |
|---|---|
| 基础周期 | 沿用 `MIC_DMA_STAT_LOG_MS`（30 s），不新增打印负担（单行 ~230 B，30 s 一次） |
| 启动快照 | 前 3 次输出提前到 5 s 间隔（`_statLogCount < 3` 时用 5000 ms），以便尽早看到 `upd` 是否从 0 变为 ≥1（首窗只需 164 ms，5 s 足够判定） |
| 区间量清零 | `wdis`、`gapmax` 每次输出后清零（区间语义）；`upd/fsraw/wdt/wns` 为最近值语义，不清零 |
| 变化抑制 | `fsraw/wdt/wns` 仅在新建窗口时更新，日志直接读快照，避免每次 poll 计算开销 |
| 条件加强 | 若 `wdis` 非零或 `gapmax ≥ 50`，下一行日志前置标记 `[mic] dma! `，便于串口 `grep 'dma!'` 快速捞异常段（仅在异常时改变前缀，不增加行数） |
| 隐藏依赖 | 所有字段均可由现有成员 + 2 个新增窗口快照成员实现，不引入浮点、不引入 printf 之外的库 |

---

## 7. 新发现观察项（超出 M1 范围，供后续阶段排序）

| 编号 | 观察项 | 证据 | 影响 | 建议处理 |
|---|---|---|---|---|
| **P0-obs-1** | 空读（`got==0`）即清零窗口进度，`_rateUpdates` 可能恒为 0 | cpp:261-262、271-272 与 `MIC_RATE_WIN_SAMPLES=8192`；稳态空读率 ~61%（§3.4） | 自适应重采样可能**从未生效**，输出率=输入率 | 先用 M3 的 `upd` 取证；确认后改为"空读不重置锚点，仅当 `newSamples` 长期停滞时才重建"，或改用"按已消费样本数推进窗口" |
| **P0-obs-2** | 消费节奏与生产节奏的比值决定系统走向 `upd=0` 或积压粘滞 | `MIC_POLL_US=2000` vs 块周期 5.12 ms；`adc_digi_initialize` 创建 BYTEBUF | 二者都是故障态 | 建议 poll 侧改为"两次读取之间至少攒够 1 块"，或改为由 ISR 通知驱动读取，而非固定 2 ms 轮询 |
| **P1-obs-3** | 积压时"读取时间当生产时间"导致 `fsEst` 高估（钳位到 96 kHz） | §3.4 S5 表：256 样本/2 ms ⇒ 128 kHz | 高估 92%，平滑后 `_fsInEst` 上偏 | 在 `updateInputRate` 增加自洽性判据：`fsraw > MIC_FS_IN_EST_MAX_HZ` 时视为积压窗口、丢弃而非钳位（`wdis` bit3 已预留） |
| **P2-obs-4** | `rc==ESP_OK && got==0` 分支为死代码 | `adc_digi_read_bytes` 唯一 `got=0` 出口返回 0x107 | 维护误导（注释暗示可达） | 建议后续版本删除或加注释标注不可达；本次不改 |
| **P2-obs-5** | `(got % 4) != 0` 路径实际先触发 `__assert_func` | 驱动 0x44-0x53 | `_statNonMult4` 分支近似不可达 | 保留防御性代码即可，无需改动 |

---

## 8. 总体结论

1. **哈希核对通过**：两文件 SHA256 与 OP-4D.3B 交付值逐字一致，审查对象即为交付基线。
2. **A 部分**：应用层是否处理数据只取决于 `got`；`0x103` 分支**必然**伴随有效数据（指令级证明），`0x107` 必然 `got==0`；`ESP_OK && got==0` 不可达。
3. **C 部分**：OP-4A.1/4A.2 的驱动层结论经本次独立反汇编复现全部成立（`ctx[56]` 粘滞、`start` 清 `0x0100`、`stop` 不清 56、`memcpy` 先于返回码）；其中 4A.1 §2.4(e)"0x103 可含 `got==0`"已被 4A.2 §9 勘误，本次判定**不成立**。4A.1 §4"消费能力 10× 余量"须收窄适用条件（poll 有效间隔 ≥20.48 ms）。
4. **两组证据的冲突已化解**：`INV_STATE` 表示"曾溢出"，不表示"无数据"；3C-A1 的停滞风险真实存在，但其判据应是"批次时间间隔 + 有效样本数"，而非返回码。
5. **D 部分裁定（唯一）**：**不实施 3C-M1 原提案**（在 `ESP_ERR_INVALID_STATE` 分支重置锚点会导致粘滞期窗口永久重建、`_rateUpdates` 冻结、重采样退化为 1:1），改为**按实际有效数据与时间间隔判断**，最小伪代码见 §5.4。
6. **E 部分**：M3 需补 8 个窗口级字段（`upd/fsraw/rc/rd/val/wdt/wns/wdis`，可选 `gapmax`），沿用 30 s 单行输出 + 启动期 5 s 快照 + 异常前置标记 `dma!`。
7. **审查结论**：**有限通过**。M1 不予按原提案实施；进入真机验证前，必须以 M3 的 `upd` 字段确认自适应是否真正生效（P0-obs-1/obs-2），该项优先级高于 M1。

---

## 附录 A 本次审查的证据来源清单

| 证据 | 获取方式 | 落盘位置（中间产物） |
|---|---|---|
| 两文件 SHA256 | `sha256sum`（只读） | 见本报告 §1.1 |
| `mic_adc.cpp` 766 行全文 | `cat -n` 复制至 temp 后 `read_text` 分段读取 | `temp/d3/mic_adc.cpp` |
| `mic_adc.h` 355 行全文 | 同上 | `temp/d3/mic_adc.h` |
| `adc_digi_read_bytes` / `adc_dma_in_suc_eof_callback` / `adc_digi_start` / `adc_digi_stop` / `adc_digi_initialize` 反汇编 | `xtensa-esp32s3-elf-objdump -d libdriver.a`（esp32s3 库，成员 `m29_/m30_`） | `temp/d3/ex/m29_`、`m30_` |
| `main.cpp` poll 调用点与 loop 结构 | `grep -n` + `awk` 带行号抽取（488/1158 调用，1166 `delay(50)`） | `temp/d3/loop.sh`、`loop2.sh` 输出 |
| 历史报告 OP4A_1/OP4A_2 | 复制至 temp 后 `read_text` | `temp/d3/OP4A_1_DMA_FINAL_REVIEW.md`、`OP4A_2_DMA_ERROR_DATA_REVIEW.md` |
| OP-4D.3C 报告原文 | 在工程根、temp、output 全域检索未找到落盘副本 | **缺失，相关引用按"历史证据未复核"处理** |

## 附录 B 只读合规声明

本次审查全程未执行：源码/头文件写入、`pio run` 编译、烧录、设备复位、串口打开、NVS 读写、VAD/RingBuffer/TCP/PC 端改动、`git add/commit/checkout/stash` 等任何 Git 写操作、既有报告覆盖、工作区清理。所有临时脚本与中间产物均写入会话中间产物目录 `temp/d3/`。
