# OP-4A.2 ADC DMA 错误返回与有效数据处理核查报告

> 阶段定位：OP-4A 家族的**只读核查**阶段（OP-4A.2）。本阶段**未修改任何源码/配置/固件**，未编译、未烧录、未复位、未操作设备，未改动 Git 状态（未 commit / 未切换分支），未触碰独立 ADC DMA 探针工程，未升级 SDK，未新增计数器，未修改 `_statOverflow`，未修改音频算法。仅执行了 `grep / sed / sha256sum / git rev-parse / objdump` 等只读命令。
>
> 生成时间：2026-11-23
> 报告路径：`/home/hqb/projects/esp32-voice-ai/OP4A_2_DMA_ERROR_DATA_REVIEW.md`

---

## 0. 基线与证据来源

### 0.1 基线核验（本次现场复验）

| 项目 | 期望值 | 实测值 | 结果 |
|---|---|---|---|
| Git HEAD | `25afd3bbb942ddd789426796e1544b5219ac7897` | `25afd3bbb942ddd789426796e1544b5219ac7897` | 一致 |
| `firmware/esp32/src/audio/mic_adc.cpp` | `e3ccbde8...` | `e3ccbde89af6be919d38709b86adb8dacd1ba43625217b50da9754a2c80ff272` | 一致 |
| `firmware/esp32/src/audio/mic_adc.h` | `8e9105d5...` | `8e9105d5a66eea3e721b54da835fdea87995581549e239323b10721192dd6054` | 一致 |
| 前置报告 | `OP4A_1_DMA_FINAL_REVIEW.md` | 存在，305 行 | 已读取 |

### 0.2 证据等级标记

- **[已确认]**：有源码行号或反汇编指令直接支撑，可复核。
- **[推断]**：由已确认事实 + 驱动/芯片文档逻辑推导，无直接指令级证据。

### 0.3 取证命令（只读，可复现）

```bash
# 源码事实
grep -n '' firmware/esp32/src/audio/mic_adc.cpp | sed -n '223,317p'
grep -n '' firmware/esp32/src/audio/mic_adc.cpp | sed -n '494,524p'
grep -n 'MIC_DMA\|MIC_POLL_US\|MIC_ADC_MAX_VALUE\|MIC_OUT_RING_SAMPLES' firmware/esp32/src/audio/mic_adc.h

# 驱动事实（ESP32-S3 legacy ADC DMA，来自 PlatformIO 框架 SDK）
~/.platformio/packages/toolchain-xtensa-esp32s3/xtensa-esp32s3-elf/bin/objdump -d \
  ~/.platformio/packages/framework-arduinoespressif32/tools/sdk/esp32s3/lib/libdriver.a \
  | sed -n '/adc_digi_read_bytes.:/,+68p'

# 基线
git rev-parse HEAD
sha256sum firmware/esp32/src/audio/mic_adc.cpp firmware/esp32/src/audio/mic_adc.h
```

---

## 1. 结论（TL;DR）

| 核查问题 | 结论 | 等级 |
|---|---|---|
| 应用层是否以 `rc == ESP_OK` 为处理数据的前置条件？ | **否。** 返回码分类链只自增计数器，无 `return` / `continue` / `goto`，控制流无条件落到 `mic_adc.cpp:265` 之后的解析段 | [已确认] |
| `ESP_ERR_INVALID_STATE`（0x103）时 `out_length` 是否可能 > 0？ | **必然 > 0。** 反汇编中数据存在性由 `item != NULL` 分流：`NULL → *out_length=0 + return 0x107`；走 0x103 的路径已执行 `memcpy` 并回填 `*out_length = size_recv` | [已确认] |
| 当前代码是否会处理这批数据？ | **会。** 0x103 分支（`:255-258`）仅 `_statInvalidState++ / _statOverflow++`，随后照常按 `got` 解析 TYPE2 记录（`:282-317`） | [已确认] |
| 是否存在「错误状态持续期间所有数据被丢弃」的风险？ | **不存在丢弃风险。** 但存在**持续状态误判风险**：粘滞标志不清除，返回码将永久为 0x103，`_statReadOk` 永久为 0，日志呈现 `read_ok=0 + invalid_state 递增` | [已确认] |
| 是否构成 OP-4B 烧录前**必须**修复（阻塞）的问题？ | **不构成阻塞。** 数据通路无缺陷。建议以 P2 级（非阻塞）修正统计口径，恢复路径降级为 P3 后续阶段 | — |
| 是否存在其他「有效数据 + 错误返回」并存情形？ | **仅 0x103 一种稳定情形**。0x107（TIMEOUT）在拷贝前返回且 `*out_length=0`；`size_recv & 3` 路径（返回 1~3）仍会继续处理数据 | [已确认] |

**一句话结论**：`ESP_ERR_INVALID_STATE` 在本工程中**不会**导致驱动已交付的 DMA 数据被应用层丢弃——返回码被当作"状态标签"而非"数据有效性闸门"；真正的数据丢失只发生在驱动 ISR 写 ring buffer 失败的那一个块，以及应用输出环形缓冲满时的覆盖，两者均与本次返回码无关。

---

## 2. 驱动层事实（本次现场复验反汇编）

对象：`~/.platformio/packages/framework-arduinoespressif32/tools/sdk/esp32s3/lib/libdriver.a` → `adc_digi_read_bytes`

```
 0x00  entry a1, 48
 0x05  size_recv(local a1+12) = 0
 0x0c  ctx    = *(global ctx ptr)          // ctx = adc_digi_ctx
 0x10  a10    = *(ctx + 48)                // ring buffer handle
 0x12  a11    = &size_recv
 0x17  callx8                              // xRingbufferReceiveUpTo(rb, &item, timeout, len)
 0x1a  item   = a10
 0x1c  bnez a10, 0x25                      // if (item == NULL) 走下面三行
 0x1e  *(out_length) = 0
 0x20  return 0x107                        // ESP_ERR_TIMEOUT
 0x25  memcpy(dst = buf, src = item, n = size_recv)      // ← 数据交付
 0x2e  callx8
 0x31  vRingbufferReturnItem(rb, item)                   // ← item 归还
 0x35  callx8
 0x3d  a2 = size_recv
 0x3f  a3 = size_recv & 3
 0x42  if ((size_recv & 3) == 0) goto 0x56
 0x44  0x53  ESP_LOGE(...)                 // 仅打印，不改变流程
 0x56  *(out_length) = size_recv           // ← 长度回填（拷贝完成后）
 0x58  a2 = *(ctx + 56)                    // 粘滞溢出标志（byte）
 0x5a  a4 = 0x103
 0x60  moveqz a4, a3, a2                   // if (ctx[56] == 0) a4 = size_recv & 3; else a4 = 0x103
 0x63  a2 = a4
 0x65  return
```

### 2.1 三条硬事实

1. **数据交付先于返回码判定**：`memcpy`（0x25）→ `vRingbufferReturnItem`（0x31）→ `*out_length` 回填（0x56）全部发生在返回码计算（0x58-0x60）**之前**。[已确认]
2. **返回码 0x103 只由 `ctx[56]`（粘滞溢出标志）决定**，与本次数据是否有效无关；`ctx[56] != 0` 时即使 `size_recv % 4 == 0` 也返回 0x103。[已确认]
3. **`out_length` 写入的是 `size_recv`（本次实际拷贝字节数），不是请求长度**。因此 `got ∈ (0, 4096]`，且 `got` 为 ring buffer item（`conv_num_each_intr = 1024 B`）的整数倍之和。[已确认]

### 2.2 关键推论：`0x103` ⟹ `got > 0`

无数据时 `xRingbufferReceiveUpTo` 返回 `NULL`，在 0x1c 处即被分流为 `*out_length = 0; return 0x107`。**能走到 0x58 的路径，`size_recv` 必然 > 0。**

- 推论 A：`rc == ESP_ERR_INVALID_STATE` 与 `got == 0` **不可能同时出现**。[已确认]
- 推论 B：`mic_adc.cpp:244-247` 中 `rc == ESP_OK && got == 0 → _statTimeout++` 的分支**不可达**（死防御）。[已确认]
- 推论 C：`mic_adc.cpp:269-271` 的 `if (got > MIC_DMA_READ_BYTES) got = MIC_DMA_READ_BYTES;` 为**死代码**（`got ≤ size_recv ≤ 请求长度 4096`）。[已确认]

---

## 3. 应用层逐行事实

### 3.1 `readRawBatch()` 控制流骨架（`mic_adc.cpp:223-320`）

```
223  void MicAdc::readRawBatch()
225      uint32_t got = 0;
227-232  rc = adc_digi_read_bytes(_dmaBuf, 4096, &got, 0);   // timeout = 0（非阻塞）
         ┌────────────────────────────────────────────┐
242      │ if (rc == ESP_OK)                          │  → 244-247  _statReadOk++ / _statTimeout++
250      │ else if (rc == ESP_ERR_TIMEOUT)            │  → 253       _statTimeout++
255      │ else if (rc == ESP_ERR_INVALID_STATE)      │  → 257-258   _statInvalidState++ / _statOverflow++
260      │ else                                       │  → 262       _statOtherErr++
         └────────────────────────────────────────────┘
         ↓ 无 return / continue / goto，控制流必然下落到此
265-267  if (got == 0) return;                 // 仅此一处提前返回，条件只看 got，不看 rc
269-271  clamp got ≤ 4096                     // 死代码
277-280  if (got % 4) { _statNonMult4++; got -= got % 4; }
282-283  records = got / 4
284-317  for (i < records)：解析 TYPE2 → 校验 → _statSamples++ → processSample()
```

### 3.2 关键行号与含义

| 行号 | 代码事实 | 与本任务关系 |
|---|---|---|
| `:227-232` | `adc_digi_read_bytes(_dmaBuf, MIC_DMA_READ_BYTES, &got, MIC_DMA_READ_TIMEOUT_MS)`，`MIC_DMA_READ_TIMEOUT_MS = 0`（`mic_adc.h:106`） | 唯一调用点；`timeout=0` 保证 poll 不阻塞主循环 |
| `:234-240` | 注释已写明「0x103 时 out_length 仍可能携带有效数据；既不能一律丢弃，也不能一律当作成功」 | 设计意图与实测行为一致 |
| `:242-248` | `ESP_OK` 分支：`got>0 → _statReadOk++`，否则 `_statTimeout++` | 后者不可达（见 2.2 推论 B） |
| `:250-254` | `ESP_ERR_TIMEOUT` 分支：`_statTimeout++` | 该码下 `got` 已为 0，下方 `:265` 直接返回，无数据可丢 |
| `:255-258` | `ESP_ERR_INVALID_STATE` 分支：**仅两行计数器自增** | **核查核心：分支体内无任何数据丢弃/跳过动作** |
| `:260-263` | 其他错误码：`_statOtherErr++` | 同样不做数据闸门 |
| `:265-267` | `if (got == 0) return;` | 唯一的提前返回，判据是 `got` 而非 `rc` |
| `:277-280` | 非 4 字节对齐时 `got -= got % 4` | 应用层唯一的字节级截断（≤3 字节），结构性必需 |
| `:284-317` | TYPE2 解析循环（`data[11:0]` / `channel[16:13]` / `unit[17]`） | 0x103 下的数据走的就是这条路 |
| `:302-306` | `unit != 0 \|\| channel != _chan → _statInvalidChannel++` + `continue` | **数据内容校验导致的丢弃**，与返回码无关 |
| `:308-312` | `rawData > MIC_ADC_MAX_VALUE(4095) → _statInvalidSample++` + `continue` | 同上，与返回码无关 |
| `:314-316` | `_statSamples++` → `processSample(...)` | 有效样本进入算法链 |
| `:511-520` | `poll()` 内：`MIC_POLL_US(2000)` 限速 → `readRawBatch(); logDmaStats();` | 每 2 ms 最多读一块 |
| `:430-452` | `processSample` 内：`_outRing` 满时**覆盖最旧样本**（`_outTail++`） | 输出域（16 kHz）独立的数据替换机制，与 DMA 返回码无关 |
| `:539-608` | `read()` 只按 `_outCount` 取数，不参考任何 DMA 统计量 | 消费端无返回码感知 |

### 3.3 消费端确认

- `main.cpp:488` 与 `main.cpp:1158` 均为 `g_mic.poll();`，`main.cpp:492` 为 `g_mic.read(buf, 256)`。
- 全工程对 `_statInvalidState / _statOverflow / _statSamples` 的引用仅存在于 `mic_adc.cpp:463-490`（`logDmaStats()` 打印），**无任何业务逻辑以这些统计量作为数据可用性判据**。[已确认]

---

## 4. 三类数据的账目区分

以「一次返回 0x103 且 `got = 4096` 的读取」为例：

| 类别 | 数量 / 位置 | 说明 |
|---|---|---|
| **① 驱动已交付** | `size_recv` 字节（≤4096），已被 `memcpy` 到 `_dmaBuf` 且 ring buffer item 已归还（反汇编 0x25-0x3a） | 数据已离开驱动，应用侧无法"退回" |
| **② 应用接受** | `records = got/4` 条记录全部进入解析循环 | 0x103 **不减少** ② 的数量 |
| **③ 应用丢弃（按返回码）** | **0 条** | 无任何以 `rc` 为条件的丢弃 |
| **③′ 应用丢弃（按内容校验）** | `unit != 0 / channel != _chan`（`:302-306`）、`rawData > 4095`（`:308-312`） | 由数据合法性决定，与返回码完全无关 |
| **③″ 应用丢弃（输出环覆盖）** | `_outRing` 满时覆盖最旧（`:430-452`），容量 4096 样本 ≈ 256 ms @16 kHz | 消费速率不足时的替换，与 DMA 返回码无关 |

**结论**：0x103 下 ③ = 0。三类"丢弃"中没有任何一类由 `ESP_ERR_INVALID_STATE` 触发。

---

## 5. 「持续丢弃风险」评估

### 5.1 数据层面：不存在

- 粘滞标志 `ctx[56]` 置位后**不清除**（`adc_digi_stop` 不清、只有在 `adc_digi_start` 写 `0x0100` 或重新 initialize 时清），因此返回码会**持续**为 0x103。[已确认，依据 OP-4A.1 §2.3 及本次复验的 0x58-0x60]
- 但每次读取的数据仍照常交付并被处理，故**不存在"持续期间数据全丢"**。[已确认]
- 定量：0x103 期间每 2 ms（`MIC_POLL_US`）读一次，每次 `got` ∈ {1024, 2048, 3072, 4096} 字节（1024 B = 256 样本 ≈ 5.12 ms @50 kHz）。若真丢，每秒会丢 2 万~8 万样本，日志中 `_statSamples` 会立刻塌陷——这是 OP-4B 现场最容易验证的判据。

### 5.2 状态/观测层面：存在实质误导风险（非数据风险）

| 风险 | 机制 | 影响 |
|---|---|---|
| R1 日志判读误判 | 0x103 期间 `_statReadOk` 恒为 0，`_statInvalidState` / `_statOverflow` 持续累加 | 运维/后续 Agent 易误判为"无采集"或"驱动卡死"，进而触发不必要的复位、重刷固件或误判硬件损坏 |
| R2 语义错位 | `_statOverflow` 实际含义是「粘滞标志置位期间的**带数据读取次数**」（由 2.2 推论 A 得出，不可能为 0 数据空读） | 被误读为"丢块数 / 丢样数"，量级可被放大约数千倍（每个 ring buffer item 仅 1 KB） |
| R3 恢复路径缺失 | 全文无 `adc_digi_stop` 调用；`adc_digi_deinitialize` 仅在 `dmaStart()` 失败分支（`:177`、`:195`）使用且随后置 `_dmaUnknown = true` 拒绝重试（`:197`） | 粘滞状态只能靠整机复位清除；而**数据通路无需恢复**，故当前不构成功能缺陷 |

### 5.3 真实数据丢失点（与返回码无关，供 OP-4B 观测对照）

1. **ISR 写入失败的那一个块**：`xRingbufferSendFromISR` 失败时 `ctx[56]=1` 且该块被丢弃、不重试（OP-4A.1 §2.2），单次丢失 1024 B = 256 样本 ≈ 5.12 ms @50 kHz。这才是 0x103 的**成因**，且发生在读取之前。
2. **应用输出环覆盖**（`:430-452`）：4096 样本 @16 kHz ≈ 256 ms 窗口满则覆盖最旧。
3. **`got % 4` 截断**（`:277-280`）：≤3 字节，结构性必需。

### 5.4 触发条件推断

`max_store_buf_size = 16384 B`（`mic_adc.h:94`）≈ 81.92 ms 的 ADC 生产量；而消费侧每 2 ms 可读 4096 B（≈ 512 k 样本/s，远高于 50 kHz 生产速率）。**稳态不可能溢出**，因此 0x103 一旦出现，必是主循环曾阻塞 > 81.92 ms（WiFi 重连、LCD 刷新、阻塞式调用等）。[推断，依据为上述容量/速率对比]

---

## 6. 其他错误码是否可能「有效数据与错误返回并存」

| 返回码 | 反汇编路径 | `got` | 是否存在数据+错误并存 | 应用层实际处理 |
|---|---|---|---|---|
| `ESP_OK (0)` | 0x56 → 0x60（`ctx[56]==0` 且 `size_recv%4==0`） | ≥1024 | 不适用 | 处理，`_statReadOk++` |
| `ESP_ERR_INVALID_STATE (0x103)` | 0x58-0x60（`ctx[56]!=0`） | **> 0** | **是（唯一稳定情形）** | **处理**，仅计数 |
| `ESP_ERR_TIMEOUT (0x107)` | 0x1c-0x23（`item == NULL`，**拷贝前返回**） | 0 | **否** | `got==0` 直接返回，无数据可丢 |
| `size_recv & 3`（1~3，非标准码） | 0x3f-0x60（`ctx[56]==0` 且 `size_recv%4!=0`） | > 0 | **是（理论情形）** | 落入 `else → _statOtherErr++`（`:260-263`），随后仍按 `got` 解析（`:277-280` 截断后处理） |
| `ESP_ERR_INVALID_ARG` 等 | 本函数反汇编中**无此返回路径**（参数/长度校验走 `size_recv & 3`） | — | 否 | — |

要点：

- **只有 0x103 是"稳定可复现"的并存情形**（粘滞标志不清则每次读取都如此）。`size_recv & 3` 情形要求驱动返回非 4 字节对齐长度，而 DMA 以 12-bit 单样本 4 字节记录产出，实际不会出现。[推断]
- 若未来出现 `size_recv & 3`，当前代码同样**不会丢弃**这批数据（只是截掉尾部余数），处理口径与 0x103 一致，因此该分支不存在同类隐患。

---

## 7. 是否构成 OP-4B 烧录前必须修复的问题

**结论：不构成阻塞项（不属于"必须修复"）。**

判定依据（逐条对照"必须修复"的三项实质条件）：

| 条件 | 判定 | 依据 |
|---|---|---|
| 是否导致数据丢失或算法输入错误？ | 否 | 0x103 下 ③ = 0，`_statSamples` 正常增长（§4、§5.1） |
| 是否导致功能不可用或状态卡死？ | 否 | 数据通路持续工作；仅返回码/统计持续为错误态（§5.2 R1/R3） |
| 是否影响 OP-4B 的验收判据有效性？ | **是（弱影响）** | 若 OP-4B 以 `read_ok` 增长或 `overflow == 0` 作为通过判据，会被 0x103 粘滞直接误导 → **必须在 OP-4B 开始前书面固化日志判读口径**，否则验收结论不可信 |

补充风险提示：`_statOverflow` 在 0x103 期间每 2 ms 自增 1，10 分钟即约 3×10⁵，**量级完全失真**。任何以该值判断"丢块严重程度"的结论都不成立。

---

## 8. 最小修改建议与伪代码（**不实施**，仅备后续审核）

按侵入度排序，**建议只做 A（1 行、无控制流变化）**；B 需独立阶段评估。

### 方案 A（最小，P2，建议）：修正统计口径，不改数据通路

目标：让 `read_ok` 反映"实际取到数据的次数"，使日志能区分"无采集"与"有采集但粘滞"。**不改控制流、不改 `_statOverflow` 语义、不新增计数器。**

```cpp
// mic_adc.cpp 第 255-258 行（伪代码，不实施）
} else if (rc == ESP_ERR_INVALID_STATE) {

    _statInvalidState++;
    _statOverflow++;            // 语义保持："粘滞期间的带数据读取次数"

    // 新增 1 行（复用已有计数器，无新增字段）：
    // 反汇编已证明 0x103 必然伴随 got > 0，故此处累加是准确的
    _statReadOk++;              // 表征"本次确实取到了数据"
}
```

预期效果：0x103 期间日志变为 `read_ok 持续增长 + invalid_state 持续增长`，`read_ok` 不再为 0，R1/R2 误判消除。数据行为零变化。

> 若担心 `_statReadOk` 语义混合，可选等价替代：在 `logDmaStats()` 中把 `read_ok` 标签改为"非 0x103 且带数据的读取次数"，并在 `invalid_state` 标签后追加"（每次均携带有效数据）"——**纯文案变更**，代码行为完全不变。此路径不动任何逻辑分支，风险最低。

### 方案 B（恢复粘滞标志，P3，不建议本期实施）

```cpp
// 伪代码，不实施。仅在确需"返回码归零"时采用。
// 前提：已知代价 —— adc_digi_stop() 会清空 ring buffer 中未读取的数据（≤ 16384 B ≈ 4096 样本 ≈ 81.9 ms）
//       且需引入"何时恢复"的策略状态（违反本期"不新增计数器"边界）

if (rc == ESP_ERR_INVALID_STATE && /* 复用已有 _statInvalidState 达到阈值 */) {
    adc_digi_stop();          // ctx[57]=0，不清 ctx[56]
    adc_digi_start();         // ctx[56..57] = 0x0100 → 清除粘滞标志
    _lastPollUs = micros();   // 避免立即再次读取
}
// 注意：必须在数据解析完成之后调用，否则会丢掉本批已交付数据
// 注意：已启动状态下重复 adc_digi_start() 无效（在 ctx[57] 检查处直接返回 0x103）
```

**不推荐理由**：当前数据通路无缺陷；stop→start 会主动丢弃 ≤16 KB 未读数据（约 82 ms），在语音链路中相当于引入一次可感知的断音，其代价**大于**收益（收益仅为返回码变 0）。

### 明确**不做**的改动

- 不加 `if (rc != ESP_OK) return;`（会**制造**本报告核查的丢弃缺陷）。
- 不改 `_statOverflow` 自增位置（本期边界禁止）。
- 不新增计数器（本期边界禁止）。
- 不改 `MIC_DMA_READ_TIMEOUT_MS = 0`（改成阻塞式会拖慢主循环，是溢出诱因）。
- 不改音频算法参数（`phaseStep = 20971` 等）。

---

## 9. 对前序报告的两处勘误

| 位置 | 原表述 | 本次核实 | 影响 |
|---|---|---|---|
| `OP4A_1_DMA_FINAL_REVIEW.md` §2.1 反汇编摘要 | `memcpy(dst, item, len)`；`*out_length = len` | `memcpy(dst, item, size_recv)`（0x25-0x2e）；`*out_length = size_recv`（0x56）。`len` 仅为请求长度 | 结论方向不变；但由此确认 `got ≤ 4096`，`:269-271` clamp 为死代码 |
| `OP4A_1_DMA_FINAL_REVIEW.md` §2.4(e) | `_statOverflow` 同时统计 `got>0` 与 `got==0`（无数据空读） | 0x103 时 `got` **必然 > 0**（无数据情形在 0x1c 处已被分流为 0x107），故 `_statOverflow` 恒为"带数据读取次数" | 该计数器**比原描述更值得信任**（不会把空读算成"溢出"），但仍不等于丢块数 |
| `OP4A_ADC_DMA_INTEGRATION_REPORT.md` 第 144 / 231 行 | 将 0x103 描述为数据无效/需丢弃类错误 | 与驱动实际行为不符（同 OP-4A.1 §4 结论） | 该文档描述在 OP-4B 前应回头更正，避免下游误读 |

---

## 10. 未覆盖范围与剩余风险

1. **未在硬件上运行验证**：本阶段禁止烧录/复位，`_statSamples` 在 0x103 期间是否真的持续增长，仅由代码路径推断（控制流层面为必然），未取得现场日志。[推断 → 待 OP-4B 首轮日志验证]
2. **未核查 `xRingbufferReceiveUpTo` 内部**（同属驱动但不在本次范围）：`size_recv` 是否会拼接多个 item、拼接上限是否严格等于请求长度 4096，未做反汇编确认。[未核实]
3. **`channel/unit` 校验的实际丢弃率未知**：`:302-306` 是当前唯一的"内容级丢弃"，若 TYPE2 位域与配置不一致，可能造成高比例丢弃，且该现象与 0x103 叠加时**极难区分**。建议 OP-4B 首轮同时观测 `_statInvalidChannel / _statInvalidSample`。[建议观测]
4. **`adc_digi_stop` 未在工程中出现**：恢复路径完全缺失属既有设计选择，不是本次核查的缺陷，但需在 OP-4B 验收判据中明确"不依赖返回码归零"。

---

## 11. 交付物声明

| 项 | 内容 |
|---|---|
| 本报告 | `/home/hqb/projects/esp32-voice-ai/OP4A_2_DMA_ERROR_DATA_REVIEW.md`（新增） |
| 源码修改 | **无** |
| 配置 / 固件 / Git / 设备状态 | **未变更** |
| 结论 | 0x103 不会导致有效数据被应用层丢弃；无持续丢弃风险；不构成 OP-4B 阻塞项；建议 P2 级统计口径修正（未实施），恢复路径 P3 延后 |

**本阶段到此停止，等待审核。**
