# OP-4D.4A 审查报告：自适应重采样器「输入率观测机制」定点只读审查

- 审查对象：`firmware/esp32/src/audio/mic_adc.cpp`、`firmware/esp32/src/audio/mic_adc.h`
- 工程：`/home/hqb/projects/esp32-voice-ai`，HEAD `25afd3b`
- 审查性质：**只读**。未修改任何源码、未编译、未烧录、未复位、未操作串口、未改 NVS、未做 Git 写操作、未覆盖任何既有报告
- 审查日期：2026-11-24
- 前序：`OP4D_3B_PCM_RESAMPLER_FIX_REPORT.md`（交付）、`OP4D_3D_review.md`（3C 复核 + M1 裁定）

---

## 0. 结论摘要

| 编号 | 判定 | 结论 | 证据等级 |
|---|---|---|---|
| **R1** | **成立（源码事实）** | 空读（`got==0`）会重置观测窗口的**样本基线与时间锚点**，且空读路径提前 `return` 不评估窗口。因此窗口内的有效样本数被强制限定为"自上次空读以来读到的样本数"，**无法跨多个空读累计** | E1 |
| **R2** | **成立（推导，高置信）** | 在当前参数下（`MIC_DMA_SAMPLE_HZ=50000`、`MIC_DMA_INTR_BYTES=1024`、`MIC_POLL_US=2000`），只要 poll 周期 < 5.12 ms，**每个中断周期内必然出现空读**，使 `newSamples` 上限仅 256（极端 512）条记录，**永远达不到首窗门槛 1024**，`_rateUpdates` 恒为 0 | E4 |
| **R3** | **危害严重（推导）** | `_rateUpdates==0` 恒成立时 `applyInputRate()` 从未被调用，`_stepQ16` 保持构造初值 `65536`（=1.0），即**不做重采样**：50 kHz 原始样本被直接当作 16 kHz 输出，速度失真因子 **3.125×**，3B 的核心目标（输出真 16 kHz PCM）在稳态下不成立 | E1 + E4 |
| **R4** | **成立（反汇编事实）** | `adc_digi_read_bytes()` 在 `ESP_ERR_INVALID_STATE` 返回路径上**已经把数据 memcpy 出、已归还 ring item、且把真实长度写入 `out_length`**。溢出标志位于驱动 ctx+60，由 ISR 在 `xRingbufferSend` 失败时置 1，**仅在 `adc_digi_start()` 中清零**（`s16i 0x0100` 同时清 ctx[60]、置 ctx[61]=1），`adc_digi_stop()` 不清 | E2 |
| **R5** | **成立（反汇编事实）** | DMA ring buffer 由 `xRingbufferCreate(max_store_buf_size, 2)` 创建，类型 2 = `RINGBUF_TYPE_BYTEBUF`，容量即 `MIC_DMA_STORE_BYTES`（16384 B = 81.92 ms@50 kHz） | E2 |
| **R6** | **成立（SDK 契约）** | IDF **没有**任何"查询 ADC DMA 可读字节数"的公开接口；`adc_digi_*` 全部导出函数中不存在此类 API。ringbuf 层唯一的替代 `vRingbufferGetInfo(..., &uxItemsWaiting)` 需要驱动私有的 ring 句柄（ctx+52），应用层不可获得，故**实际不可用** | E2 + E3 |
| **R7** | **成立（源码事实）** | `fs_in` 的观测依据是"**DMA 读取返还的可解析记录数 ÷ 墙钟**"，即**读取端消费速率**；它既不是 ADC 生产速率，也不是 `processSample` 处理速率（后者由 `_statPcmOut` 独立计数）。在积压/溢出条件下二者不再等价 | E1 |

**总体裁决：不建议把当前实现当作可信的采样率观测机制。** 4D.4B 应作为 P0 推进（见 §12）。

---

## 1. 文件基线与完整性核对

首次动作即计算完整 SHA256，与 3B 交付值逐字比对，**一致后才继续**：

```
1cf4656a5db1e96d36f57698c39b18c6bcb8fe709b655f931ded36b9b4fc637e  firmware/esp32/src/audio/mic_adc.cpp
d7b8c27c0dcdb7a86d582960c83a386dd1e0e80039cd1f6537d0c4f1d90a4f3a  firmware/esp32/src/audio/mic_adc.h
```

| 文件 | 3B 交付 SHA256 | 本次实测 | 结论 |
|---|---|---|---|
| mic_adc.cpp | `1cf4656a…fc637e` | `1cf4656a…fc637e` | 一致 |
| mic_adc.h | `d7b8c27c…aa4f3a` | `d7b8c27c…aa4f3a` | 一致 |

Git 状态：`HEAD = 25afd3b`，`mic_adc.cpp` / `mic_adc.h` 处于 `M`（未提交），与 3B 报告"工作区未提交"一致。本报告未产生任何 Git 写操作。

用到的参数常量（`mic_adc.h`）：

| 常量 | 值 | 行号 | 含义 |
|---|---|---|---|
| `MIC_TARGET_SAMPLE_HZ` | 16000 | 33 | 输出目标率 |
| `MIC_ADC_MAX_VALUE` | 4095 | 43 | 12 bit 上限 |
| `MIC_GAIN_SHIFT` | 1 | 60 | 软件增益 |
| `MIC_RESAMPLE_Q16` | 65536u | 76 | **step 初值 = 1.0（不重采样）** |
| `MIC_FS_IN_EST_MIN_HZ / MAX` | 8000 / 96000 | 79-80 | 估计钳位 |
| `MIC_RATE_WIN_SAMPLES_FIRST` | 1024 | 81 | 首窗样本门槛 |
| `MIC_RATE_WIN_SAMPLES` | 8192 | 82 | 稳态窗样本门槛 |
| `MIC_POLL_US` | 2000 | 96 | poll 节流 |
| `MIC_DMA_SAMPLE_HZ` | 50000 | 103 | ADC 配置请求率 |
| `MIC_DMA_STORE_BYTES` | 16384 | 110 | ring 容量 |
| `MIC_DMA_INTR_BYTES` | 1024 | 114 | 中断批量（驱动按**字节**解释） |
| `MIC_DMA_READ_BYTES` | 4096 | 118 | 单次读取上限 |
| `MIC_DMA_READ_TIMEOUT_MS` | 0 | 122 | 非阻塞读 |
| `MIC_DMA_STAT_LOG_MS` | 30000 | 125 | 统计日志周期 |
| `MIC_OUT_RING_SAMPLES` | 4096 | 53 | PCM 输出环（覆盖式） |

---

## 2. 【A】调用链与控制流（逐行）

```
loop()                                main.cpp:1158
 └─ g_mic.poll()                      mic_adc.cpp:645
     ├─ 节流: now-_lastPollUs < 2000us → return            :656-661
     ├─ _lastPollUs = now                                  :663
     ├─ readRawBatch()          每次 poll 最多读一个块       :667
     └─ logDmaStats()           30 s 低频                  :669
```

`readRawBatch()`（mic_adc.cpp:234-341）的关键路径：

| 行号 | 代码 | 审查要点 |
|---|---|---|
| 236 | `uint32_t got = 0;` | **每块都局部清零**，不是跨调用累加器 |
| 238-243 | `adc_digi_read_bytes((uint8_t*)_dmaBuf, 4096, &got, 0)` | 非阻塞，单次上限 4096 B |
| 253-256 | `rc==ESP_OK` 且 `got>0` → `_statReadOk++` | 正常路径 |
| **257-263** | `rc==ESP_OK` 但 `got==0` → `_statTimeout++`；**`_rateWinBaseSamples=_statSamples; _rateWinStartUs=micros();`** | **窗口被重置（缺陷点 1）** |
| **265-272** | `rc==ESP_ERR_TIMEOUT` → `_statTimeout++`；**同样重置基线+锚点** | **窗口被重置（缺陷点 2）** |
| 274-277 | `rc==ESP_ERR_INVALID_STATE` → `_statInvalidState++; _statOverflow++;` | 同一事件双计数；**不重置窗口** |
| **284-286** | `if (got==0) return;` | **空读提前返回，`updateInputRate()` 完全不执行** |
| 288-290 | `got>4096` → 截断 | 防御 |
| 292-297 | `got%4` → `_statNonMult4++`，向下取整到 4 字节 | 只保留完整 TYPE2 记录 |
| 300 | `records = got/4` | TYPE2 每记录 4 B |
| 313-330 | unit/channel 校验、`rawData>4095` 校验，不通过则 `continue` | 不合法记录**不计入** `_statSamples` |
| **331** | `_statSamples++` | **唯一的生产侧计数（单调递增）** |
| 332 | `processSample(rawData)` | 进入重采样链 |
| **339** | `updateInputRate()` | **仅在 `got>0` 时才会被执行到** |

`updateInputRate()`（mic_adc.cpp:491-560）：

| 行号 | 逻辑 |
|---|---|
| 492-497 | `_rateWinStartUs==0`（仅首调用）→ 建立窗基线与锚点后返回 |
| 499-501 | `winTarget = (_rateUpdates==0) ? 1024 : 8192` |
| **503-505** | `newSamples < winTarget` → 直接返回（**这是唯一决定窗口能否完成的门槛**） |
| 507-515 | `dtUs < 1000` → 丢弃并重启窗口 |
| 518-521 | `fsEst = newSamples*1e6/dtUs` |
| 523-524 | 钳位 8000…96000 |
| 527-535 | 首测直采；此后 `_fsInEst=(3*old+new)/4` |
| **537** | `_rateUpdates++`（**只有真正完成窗口才递增**） |
| 539-540 | 重置基线+锚点 |
| 545-548 | `_rateUpdates==1` 或变化 ≥1.5% → `applyInputRate()` |

**缺陷的机械成因完全落在 261-262 / 271-272 / 284-286 三处**：空读把"窗口已累计的进度"抹掉，并且让 `updateInputRate()` 失去被调用的机会。注释（258、270）自述目的是"停滞期间不累计"，意图是**排除停滞时间**，但实现选择了"丢弃全部已累计样本"，而不是"暂停计时"。

### 2.1 有效样本能否跨多个空读累计？

不能。`_statSamples` 本身是跨空读单调累计的（331），但窗口的比较基准 `_rateWinBaseSamples` 被空读推到当前值（261/271），于是 `newSamples = _statSamples - _rateWinBaseSamples` 只能反映"最后一次空读之后"读到的样本数。**累计量本身连续，但窗口进度被反复清零。**

---

## 3. 【A】`got` / `bytes_read` 语义取证（反汇编级）

对 `libdriver.a` 中 `adc_digi_read_bytes` 反汇编（`objdump -d`，xtensa-esp32s3 工具链）：

```
0:  entry a1,48
5:  s32i.n a6,a1,12          ; size_t size = 0
d:  l32r a6,<p_ctx>         ; a6 = &p_ctx
12: l32i.n a10,a8,52        ; a10 = p_ctx->ringbuf_hdl  (ctx+52)
1a: callx8 <xRingbufferReceiveUpTo>
1f: bnez.n a10, 2c          ; data != NULL → 正常路径
21: s32i.n a10,a4,0         ; ★ *out_length = 0
23: movi a2,0x107           ; ★ 返回 ESP_ERR_TIMEOUT
29: retw.n
2c: ... callx8 <memcpy>     ; 把 ring 数据拷到调用方 buf
38: ... callx8 <vRingbufferReturnItem>
44: l32i.n a2,a1,12         ; a2 = size
46: extui a3,a2,0,2         ; size & 3
49: beqz.n a3, 5d           ; 非 4 对齐 → 仅打日志(0x1f5)
5d: s32i.n a2,a4,0          ; ★ *out_length = size（真实长度）
5f: movi a4,0x103           ; ESP_ERR_INVALID_STATE
64: l8ui a2,a2,60           ; ★ 读 ctx+60（溢出标志）
67: moveqz a4,a3,a2         ; if (ctx[60]==0) ret=0(ESP_OK) else 0x103
```

由此可**确定**（E2）：

1. **无数据时**：返回值 `ESP_ERR_TIMEOUT (0x107)`，且驱动**显式**把 `*out_length = 0`（比 ringbuf 文档"`*pxItemSize` untouched"更明确，因为驱动自己在 0x21 处清零）。→ `got` 在空读时可靠为 0。
2. **有数据时**：先 memcpy、先归还 item、先写真实长度，**之后**才依据 ctx[60] 决定返回 `ESP_OK` 还是 `ESP_ERR_INVALID_STATE`。→ **`INVALID_STATE` 一定携带有效数据（`got>0`）**，本轮独立复核结论与 3D 裁定一致，3C 的 M1 原提案（"INVALID_STATE 无数据、需重置锚点"）不成立。
3. **`out_length` 的三态**：`TIMEOUT → 0`、`OK → >0`、`INVALID_STATE → >0`。**任何返回码都不会把 `got` 留在"未定义"状态**，因此 `mic_adc.cpp` 先按 rc 分类、再统一 `if (got==0) return` 的判断顺序是正确的。
4. **`MIC_DMA_READ_TIMEOUT_MS=0`**：`xTicksToWait` 被直接透传（反汇编 `mov.n a12,a5`，驱动中 `timeout_ms / portTICK_RATE_MS` 在 tick=1 kHz 时被优化为恒等）。→ 该调用**永不阻塞**，等价于"非阻塞探测"，poll 不会被 DMA 拖住。
5. **跨环尾**：`ringbuf.h` 明确 `Two calls to RingbufferReceiveUpTo() are required if the bytes wrap around the end of the ring buffer`，而驱动只调用**一次**。→ 环内数据跨尾部时，单次返回的 `got` **小于实际可用量**。这是 `got` 偏低的一种机制，但**不丢数据**（剩余留在 ring 中下次再读）。

`got` 的单位：**字节**（`out_length` 由 `size_t size` 写入），TYPE2 下 4 B = 1 条记录。源码 300 行 `records = got/4` 与此一致。

### 3.1 1024 B 块 / 4 B 每样本 / poll 2 ms → 读取模式

驱动把 `conv_num_each_intr` 当**字节数**处理（`mic_adc.cpp:129` 注释；反汇编 `adc_digi_initialize` 中 `l32i a3,a5,4; srli a3,a3,2` 先做 `/4` 转 conv 数，印证此语义）。

| 项目 | 推导 | 值 |
|---|---|---|
| ADC 生产速率 | 50000 conv/s × 4 B | 200 000 B/s |
| 中断批量 | `MIC_DMA_INTR_BYTES` | 1024 B = 256 记录 |
| 中断周期 | 1024 / 200000 | **5.12 ms** |
| ring 容量时间 | 16384 / 200000 | **81.92 ms** |
| 单次读取上限时间当量 | 4096 B | 1024 记录 ≈ 20.48 ms |
| poll 最短周期 | `MIC_POLL_US` | **2.000 ms** |

读取模式（E4，推导）：

- 若 poll 周期 **T < 5.12 ms**：一个中断周期内有 `ceil(5.12/T) ≥ 2` 次 poll。第一次把 1024 B 读走后 ring 变空，**后续 poll 必然空读**。→ 每个中断周期至少一次空读，`got>0` 与 `got==0` 高频交替。
- 若 **5.12 ms ≤ T < 20.48 ms**：每次 poll 都能读到 ≥1 批（1024 B），ring 不空，**不出现空读**，窗口可按批累积。
- 若 **T ≥ 20.48 ms**：单次读取被 `MIC_DMA_READ_BYTES` 限幅，积压永久存在，直至 ring 满（81.92 ms）后 ISR 写失败 → 溢出丢样。

---

## 4. 【A】空读对窗口影响的定量分析（核心）

定义 `newSamples = _statSamples - _rateWinBaseSamples`，首窗门槛 1024。

- **T < 5.12 ms 时**：任一次 `got==0` 立即把 `newSamples` 归零。两次空读之间最多只包含**一个**中断批次，故
  `newSamples_max ≈ 256`（若恰好跨越两批未读则 512），**< 1024**。
  → `updateInputRate()` 永远卡在 503-505 的 `return`，`_rateUpdates` 恒 0，`applyInputRate()` 永不执行。
- **T ∈ [5.12, 20.48) ms 时**：窗口可完成，但一则样本积累仍受 poll 相位影响（`newSamples` 多为 256 的整数倍，抖动可达 ±100%），二则此时 `_fsInEst` 反映的是"读取快照"而非连续生产。

`MIC_TARGET_SAMPLE_HZ` 对应的正确 step：

```
stepQ16 = fsIn / 16000 × 65536 = 50000/16000 × 65536 = 204800
```

构造初值 `MIC_RESAMPLE_Q16 = 65536` 等价于 `fsIn = 16000` 的自洽解。**因此"自适应未生效"的直接后果不是"精度差"，而是"完全不做降采样"**：输出样本率 = 输入样本率 = 50 kHz，被下游（VAD / 上传 / WAV 头 16000）按 16 kHz 解释 → 播放速度 **3.125×**、音调升高约 3.1 倍。这与历史 WAV 取证中观察到的速度失真方向一致（`OP4D_0` / `OP4D_1_1`），但本轮**不对历史 WAV 做因果归属**。

> **必须区分的事实层次**
> - **SDK 理论行为**：空读返回 TIMEOUT 且 `got=0`（E2 反汇编已证）。
> - **源码控制流**：空读必然重置窗口基线（E1 源码已证）。
> - **真机行为**：`_rateUpdates` 是否真的恒 0、空读率是否真的 ≥50%，**本轮未验证**（只读边界，禁止串口）。3D 报告中记录的"稳态空读率约 61%"属于历史观测数据，本报告把它列为**待验证前提**而非结论。

---

## 5. 【B】DMA RingBuffer 路径

`adc_digi_initialize()` 反汇编（E2）：

```
movi a11,104 ; movi.n a10,1 ; callx8        ; ctx = calloc(1,104)
movi a11,2   ; l32i a10,a5,0(initCfg+0)     ; a11 = 2 = RINGBUF_TYPE_BYTEBUF
callx8 <xRingbufferCreate>                  ; ring = xRingbufferCreate(max_store_buf_size, BYTEBUF)
s32i.n a10,a2,52                            ; ctx->ringbuf_hdl = ring  (offset 52)
```

→ **类型：BYTEBUF**（枚举值 2），**容量：`max_store_buf_size` = `MIC_DMA_STORE_BYTES` = 16384 B**，无 per-item 头部开销（BYTEBUF 仅少量头部）。上下文与 `mic_adc.cpp:138-139` 一致。

写入侧（`adc_dma_intr_handler` 反汇编，E2）：

```
30: s32i a10,a2,56          ; ctx[56] = 本次转换结果（EOF 粘滞，3D 已裁定）
38: loop:
3e: l32i a11,a2,56
46: callx8 <adc_hal_...>    ; 取一条转换结果
49: bnez a10, 68            ; 取得失败 → 出循环
4d-4f: a12 = ctx[?] ; a11 = ctx[8]（本次数据长度）
51: l32i a10,a2,52          ; ring
56: callx8 <xRingbufferSend>; send(ring, buf, len, 0)
59: bnez a10, 38            ; send 成功(pdTRUE) → 继续取下一批
5c: s8i a4,a2,60            ; ★ send 失败 → ctx[60] = 1（溢出标志，粘滞）
```

| 环节 | 事实 | 证据 |
|---|---|---|
| 写入大小 | 每次 ISR 写入一个中断批（`MIC_DMA_INTR_BYTES`=1024 B） | E2 + 配置 |
| 写入失败 | ring 满 → `ctx[60]=1` | E2 |
| 溢出标志清零 | **仅** `adc_digi_start()`：`movi a8,0x100; s16i a8,a2,60`（低字节 ctx[60]=0，高字节 ctx[61]=1） | E2 |
| `adc_digi_stop()` | 仅 `s8i a2,a10,61`（清 ctx[61]），**不清 ctx[60]** | E2 |
| 读取侧 | `xRingbufferReceiveUpTo(ring,&size,0,length_max)` 单次 + 立即 `ReturnItem` | E2 |
| 溢出对读的影响 | 返回 `INVALID_STATE`，**数据照常交付**（`got>0`） | E2 |
| 溢出对数据的影响 | ISR 写失败的那一批**直接丢失**，无补齐、无重传 | E2 + 逻辑必然 |
| 积压上限 | 16384 B ≈ 81.92 ms（超出即丢弃） | 推导 |

**`INVALID_STATE` 粘滞性**：一旦某次写失败，`ctx[60]` 会一直为 1，直到下一次 `adc_digi_start()`。期间每次成功读取都返回 `INVALID_STATE`，`mic_adc.cpp:276-277` 把 `_statInvalidState` 与 `_statOverflow` 各加 1。→ **日志中这两个计数并不代表两次不同的故障，而在稳态下恒等**，且 `inv_state` 表示的是"自上次 start 以来至少溢出过一次"，不能当作逐次溢出次数使用（3D 已指出，本轮复核成立）。

---

## 6. 【B】SDK 接口查证：是否存在"安全获取可读字节数"的接口

**结论：不存在可用于本场景的公开接口。**

| 候选 | 位置 | 结论 |
|---|---|---|
| `adc_digi_*` 系列 | `driver/include/driver/adc.h` 行 463/478/487/496/505/517/530/543/556/570/583/596 | 全部函数为 init/read/start/stop/deinit/configure/filter/monitor，**无任何"查询可读字节/待读长度"的 API** |
| `xRingbufferGetCurFreeSize(RingbufHandle_t)` | `esp_ringbuf/include/freertos/ringbuf.h:437` | 返回**空闲**字节（可用量 = 容量 − free 需自行推算）；头文件明确 `@warning This API is not thread safe… application's responsibility to ensure atomic access`；且需 ring 句柄 |
| `vRingbufferGetInfo(h, uxFree, uxRead, uxWrite, uxAcquire, uxItemsWaiting)` | `ringbuf.h:500` | 注释：`uxItemsWaiting` = "number of items (**bytes for byte buffer**) waiting to be retrieved" → **BYTEBUF 下即为待读字节数**，正是所需语义；头文件**未声明线程安全保证**，与 ISR 并发读取指针可能撕裂 |
| `xRingbufferGetMaxItemSize` | `ringbuf.h:416` | 返回单条上限，用于 no-split 限制，非可读量 |
| `xRingbufferReceiveUpTo` | `ringbuf.h:339` | 需 `ReturnItem`，且"跨环尾需两次调用"；**只能得到本次可读片段的长度，且会消费数据**，不能作为无副作用的探测 |

**致命限制**：上述 ringbuf 接口都需要 `RingbufHandle_t`，而该句柄位于驱动私有上下文 `p_ctx->ringbuf_hdl`（反汇编 ctx+52），**legacy ADC 驱动未导出、`adc_digi_read_bytes` 也不回传**。应用层无法获得，除非 fork 驱动源码（属修改 SDK，超出 4D.4B 的只读/最小改动边界）。

→ **替代方案只能是间接代理指标**：`got`、`rc`、连续读满次数、`dt`、`_statOverflow` 增长（见 §9）。

---

## 7. 【C】三种速率的严格区分

| 速率 | 定义 | 当前证据 / 计数 | 可观测性 |
|---|---|---|---|
| **R_prod（ADC 生产）** | ADC 硬件按 `sample_freq_hz` 实际产生的 conv 数/秒（名义 50000，**实际值未知**，取决于时钟源与驱动分频） | 无任何计数器；`MIC_DMA_SAMPLE_HZ` 只是**请求值** | **当前无法确定**（需示波器/逻辑分析仪或驱动内部计数） |
| **R_read（DMA 读取消费）** | `adc_digi_read_bytes` 返还并通过 unit/channel/range 校验的 4 B 记录数 ÷ 墙钟 | `_statSamples`，窗口内 `newSamples/dt` | 可观测，**即当前 `fs_in` 的唯一依据** |
| **R_proc（`processSample` 处理）** | 通过校验后进入重采样的样本数；输出侧另有 `pushPcm` 计数 | `_statSamples`（=输入侧）/ `_statPcmOut`（=输出侧） | 可观测 |

**当前 `fs_in` 依据的是 R_read。** 源码注释（观测段）自述"得到 DMA 实际供样率（等价于应用层消费率）"——这句等价断言**只在"无积压、无溢出、无丢样"时成立**：

```
若 ring 稳态无积压：  R_read ≡ R_prod        （读多少 = 产多少）
若有积压/溢出：       R_read < R_prod        （读得慢，且溢出批次永久丢失）
```

`R_proc` 与 `R_read` 在当前实现中**恒等**（每个通过校验的记录必调 `processSample`，无分支跳过），因此 `processSample` 的耗时**不会**影响 `fs_in`——`pushPcm` 满时覆盖最旧样本（`mic_adc.cpp:474-486`），**无阻塞、无反压**，所以应用侧（VAD / 上传）的消费速度**不会**拖慢 DMA 读取。这一点很重要：**"消费速率被误认作生产速率"的风险不来自 PCM 环，而来自 DMA 环的积压**。

---

## 8. 【C】各场景估算偏差

| 场景 | 触发条件 | `fs_in` 行为 | 偏差方向与量级 | 等级 |
|---|---|---|---|---|
| S1 正常（T≈2 ms，无积压） | 常规 loop | 窗口**永不完成**，`_rateUpdates=0`，`fs_in` 停在初值 **16000** | **-68%**（真实 50000 得 16000），step 停留 65536 → 3.125× 快放 | E1+E4 |
| S2 应用阻塞（`playHelloHi` 1.87 s、TCP `receiveBytes`） | `main.cpp:1140-1150`、下行读 | 阻塞期间 ISR 写失败 → 溢出 → `_statOverflow` 增；恢复后连续读满 4096 B | 短期：`newSamples/dt` 偏向读取节奏（可能虚高至 96000 被钳位）；长期：溢出丢样使 R_read < R_prod → **低估** | E1+E2+E4 |
| S3 积压集中读 | 恢复瞬间 ring 有 N 批 | 一次 `got=4096`（1024 记录），`dt` 可能 <1000 µs → **触发 507-515 丢弃重启**，白跑一趟 | 有效采样被浪费；若 dt 刚好 >1 ms 且 1024 记录集中到达 → 估算值 **≈1.02e6 被钳到 96000**（虚高 92%） | E1 |
| S4 连续空读 | T < 5.12 ms 稳态 | 每 2 ms 重置基线 → 窗口进度归零 | `fs_in` 恒定在初值；`_rateUpdates` 恒 0 | E1 |
| S5 `INV_STATE` 粘滞 | 任一次 ISR 写失败后 | 数据照常交付，**不影响计数**；但 `_statInvalidState` ≡ `_statOverflow`，且粘滞至下次 start | 无直接估算偏差；**日志语义被污染**（看起来"每次读都出错"） | E2 |
| S6 批次大小变化 | poll 相位漂移 / loop 抖动 | `got` 在 0、256、512、1024 记录之间跳变；`newSamples` 的采样是"窗口末端快照" | 若窗口能完成（T≥5.12 ms），1/4 平滑 + 1.5% 死区可抑制抖动；但**1.5% 死区 = ±750 Hz @50 kHz**，对"输出 16 kHz ±0.1%"的目标而言**过宽**（3C 的 A3 保留意见成立，本轮不改变其判断） | E1 |

**共同点**：上述偏差中，S1 是最严重且**最可能实际发生**的一种——它不产生任何错误日志（`ok`/`timeout` 正常增长、`fs_in` 打印 16000、`step` 打印 65536），**静默失效**。

---

## 9. 【D】最小可信估算方案（只设计，不实施）

设计目标：在**不改驱动、不改 SDK、不加阻塞调用**的前提下，让 `fs_in` 在稳态下可信，并在不可信时**明确自认不可信**。

### M1 空读不清零（核心，必改）

- 删除 `261-262` 与 `271-272` 对 `_rateWinBaseSamples` / `_rateWinStartUs` 的重置；
- 改为只累加"空读计数"与"最后非空时刻" `_lastDataUs = micros()`（`got>0` 时更新）；
- 语义修正：**停滞应当暂停计时，而不是丢弃已累计样本**。若希望排除长时间停滞，用"末次数据时刻"判断窗口是否过期（见 M5），而不是抹掉进度。

### M2 有效样本累计 + 实际时间间隔

- `newSamples` 继续用 `_statSamples` 差值（已经是单调累计，可直接跨空读）；
- `dt` 用 `nowUs - _rateWinStartUs`，其中 `_rateWinStartUs` **只在窗口真正建立/提交时**更新；
- `fs = newSamples × 1e6 / dt`（现有 64 位算式可保留）。

### M3 时间优先的窗口触发（解决"样本门槛永不达成"）

- 现有仅按样本数触发（1024 / 8192）在低吞吐或空读频繁时不可达；
- 建议改为**双条件或**：`ready = (newSamples >= winTarget) || (dtUs >= winTargetUs)`，
  取 `winTargetUs = 100 ms`（首窗）/ `500 ms`（稳态），并保留 `newSamples >= 256` 的下限校验（低于此不做估计）；
- 为什么可行：50 kHz 下 100 ms ≈ 5000 样本，即使只读到 60% 也有 3000 样本，`fs` 的统计误差 < 0.2%，远好于"永不更新"。

### M4 用积压变化识别"消费积压"，避免把读取节奏当生产

- 记录 `_readFullStreak`：`got == MIC_DMA_READ_BYTES` 时 +1，否则清 0；
- 连续 ≥2 次读满 → 判定 ring 有积压，**该窗口标记为 `degraded`，不提交 `fs_in`**（因为此刻 R_read 受读取上限限幅，不能代表 R_prod）；
- 积压解除（`got < READ_BYTES` 且 `got > 0`）后，**丢弃当前窗口并重建**（M5），避免把排空过程的混合速率算进去。

### M5 长间隔 / 溢出后强制重建窗口

- 若 `dtUs > 82 ms`（= ring 容量时间 16384/200000）→ 期间必然发生过 ring 满，溢出批次已不可恢复 → **丢弃窗口**并 `_winDrop++`；
- 若窗口内 `_statOverflow` 有增长（INVALID_STATE 出现）→ 同样丢弃窗口；
- 这样"承认不可测"，而不是给一个看起来合理的数字。

### M6 首测收敛（避免初值 65536 长期生效）

- 在 M1-M5 成立后，首窗（100 ms 或 1024 样本）达成即 `applyInputRate()`；在此之前，**若 `_rateUpdates==0` 超时（如 1 s）仍无可用窗口，应记一条显式警告**，而不是静默保持 65536；
- 可选更保守的兜底：若 `_rateUpdates==0`，`_stepQ16` 使用 `MIC_DMA_SAMPLE_HZ/MIC_TARGET_SAMPLE_HZ` 的**名义比值**（204800），至少保证"名义正确"，并在日志中标注 `est=nominal`。此兜底会把"3.125× 快放"降到"±时钟误差级"，但**属于策略选择，须由 4D.4B 明确裁决**（涉及"名义率是否可信"的判断）。

### 明确承认的测量限制

1. **R_prod 不可直接测**：无公开接口读取 ADC 实际 conv 计数，`fs_in` 只能是"读取端观测"，在溢出场景下必然低估，且低估幅度**不可从应用侧量化**。
2. **ring 可读字节不可安全获取**：见 §6，`vRingbufferGetInfo` 需要私有句柄，且未声明线程安全。
3. **`micros()` 分辨率与 wrap**：`uint32_t` 无符号差值在 2^32 µs 内自洽，wrap 点附近 `nowUs - startUs` 仍正确（已复核，非缺陷）；量化误差被 `dtUs < 1000` 守卫覆盖。
4. **`_statSamples` 为 `uint32_t`**：50 kHz 下约 **23.8 小时**溢出回绕；回绕瞬间 `newSamples` 会得到巨大的无符号差值 → 被钳到 96000。属长稳风险，建议 4D.4B 用 `uint64_t` 或检测 `now < base`。

---

## 10. 【E】最小低频日志字段

现有 `logDmaStats()`（`mic_adc.cpp:606-637`，周期 `MIC_DMA_STAT_LOG_MS=30000`）已输出：
`ok / timeout / inv_state / ovf / non4 / bad_ch / bad_sample / other / samples / dc / pcm / fs_in / step`。

**最小新增字段（建议单行追加，不引入新日志行）**：

| 字段 | 表达式 | 用途 |
|---|---|---|
| `rc` | 最近一次 `adc_digi_read_bytes` 返回码 | 区分 OK/TIMEOUT/INVALID_STATE 的真实占比 |
| `got` | 最近一次 `got`（字节） | 直接看单次读取量分布（256/512/1024/4096） |
| `win_s` | `_statSamples - _rateWinBaseSamples` | **窗口累计样本（判断窗口是否在推进）** |
| `win_us` | `micros() - _rateWinStartUs` | 窗口墙钟（判断是否被空读反复清零） |
| `upd` | `_rateUpdates` | **最关键：是否为 0 即可判定自适应是否从未生效** |
| `full` | `_readFullStreak` | 连续读满次数（积压代理指标，替代不可用的可读字节数） |
| `drop` | `_winDrop`（新增） | 窗口因溢出/长间隔被丢弃的次数 |
| `stale` | `millis() - _lastDataUs` | 最近一次读到数据的距今时长（识别停滞/饿死） |

**RingBuffer 可读字节**：本阶段**无法安全获取**（§6）。日志中应以 `full` 与 `ovf` 作为代理，并在报告中保留"该字段缺失"的事实，**不得伪造或从其他量反推**。

判定眼（供 4D.4B 直接使用）：

- `upd == 0` 且 `win_us` 始终 < 1024/50000 s（≈20 ms）→ **空读清零缺陷实际发生**，自适应彻底失效；
- `upd > 0` 但 `fs_in` 与 `step` 长期不变 → 1.5% 死区吞掉了真实变化（3C-A3）；
- `ovf` 递增而 `got` 常见 4096 → 积压 + 溢出共存，此时 `fs_in` 不可信；
- `win_s` 恒 ≤ 512 → 与 R2 一致，即窗口在单批/双批内被清零。

---

## 11. 接口限制汇总（不可用清单）

| 需求 | 是否可行 | 依据 |
|---|---|---|
| 查询 DMA ring 可读字节 | **否**（应用层） | `adc_digi_*` 无此 API；ringbuf 接口需私有句柄 |
| 查询 ADC 实际生产 conv 数 | **否** | 无导出计数器 |
| 读走数据但不消费（peek） | **否** | BYTEBUF 不允许多次取用前不归还；且无 peek API |
| 非阻塞探测（有/无数据） | **是** | `timeout=0` 的 `adc_digi_read_bytes`，代价是**消费** |
| 感知溢出（自上次 start 以来） | **是**（间接） | `rc==INVALID_STATE`，但粘滞、不可计数 |
| 感知"当前是否积压" | **仅间接** | `got==READ_BYTES` 连续出现 |

---

## 12. 是否建议进入 4D.4B

**建议进入，优先级 P0。**

理由：

1. R3 的后果是**功能性失效**而非精度问题——若 `_rateUpdates` 恒 0，3B 的"真 16 kHz 输出"在稳态下不成立，且**不产生任何错误日志**（静默）。
2. 修复面很小（§9 的 M1/M2/M3 均集中在 `readRawBatch` 的 3 行 + `updateInputRate` 的 1 个门槛判断），风险可控。
3. 验证成本低：§10 的 `upd` / `win_s` / `win_us` 三个字段加进既有日志行即可在下一轮串口抓取中一次性判定。

**进入 4D.4B 前必须先取的运行时证据**（本阶段无法提供，因只读边界禁止串口）：

- `upd`（`_rateUpdates`）是否为 0；
- `win_s` 的最大观测值是否始终 <1024；
- `timeout` 与 `ok` 的比值（即空读率，验证 3D 记录的 ≈61%）；
- `ovf` 是否在稳态下递增（判定是否存在静默溢出）。

**不建议在本阶段对 3C 的 M1 做任何改动**（3D 已裁定，本轮反汇编复核再次确认）。

---

## 13. 证据等级定义与本报告分布

| 等级 | 定义 | 本报告条目 |
|---|---|---|
| **E1 源码事实** | 逐行可读、行号可核对的客观代码行为 | R1、R7、S1 的控制流部分、M1-M6 的落点 |
| **E2 反汇编事实** | 对 `libdriver.a` 反汇编直接观察到的指令序列 | R4、R5、§3 的 got 三态、§5 的 BYTEBUF 与 ctx+60 语义 |
| **E3 SDK 契约** | 头文件声明/注释明确规定的行为与限制 | R6、§6 的接口清单、`@warning` 线程安全 |
| **E4 参数推导** | 由已知常量与算术得出，未经真机验证 | R2、R3 的 3.125×、§3.1 的相位论证、§8 的量级估计 |
| **E5 未验证** | 需串口/示波器等运行时证据 | 空读率实际值、`_rateUpdates` 实际值、ADC 实际供样率、溢出发生频率 |

**声明**：本报告所有"实际发生"类判断均停在 E4，未越级声称真机已验证；所有涉及"实际 ADC 率"的表述一律标注为**当前无法确定**，未由文件长度、WAV 头或历史日志反推。

---

## 附：本轮取证方式与中间产物

- 中间产物目录：`…/temp/e4a/`（`ev6.sh` … `ev15.sh`、`out5.txt` … `out7.txt`）
- 反汇编对象：`framework-arduinoespressif32/tools/sdk/esp32/lib/libdriver.a`（Arduino core `4.20017.260907`，IDF 4.4.7 分支）
- 工具链：`toolchain-xtensa-esp32s3/bin/xtensa-esp32s3-elf-objdump -d`
- 全程只读：未修改任何源码/配置，未编译，未烧录，未复位，未操作串口，未改 NVS，未执行任何 Git 写操作，未覆盖既有报告
