# OP-4D.4B 实施报告：自适应重采样的输入率观测缺陷修复

- 工程：`/home/hqb/projects/esp32-voice-ai`，HEAD `25afd3b`（未产生任何 Git 写操作）
- 修改对象：`firmware/esp32/src/audio/mic_adc.cpp`、`firmware/esp32/src/audio/mic_adc.h`（仅此两个文件）
- 依据：`OP-4D.4A_review.md`（R1–R7、M1–M6、§9–§10）
- 执行日期：2026-11-24
- 执行内容：设计检查 → 定点修改 → 静态自检 → 本地编译 `esp32-s3-n16r8-wifi`
- 未执行（按边界）：烧录、复位、串口读写、NVS 操作、硬件测试、Git 写操作、工作区清理、覆盖既有报告

---

## 0. 结论摘要

| 项 | 结果 |
|---|---|
| 基线校验 | 两文件 SHA256 与 3B 交付值逐字一致，**校验通过后才动手** |
| 缺陷 A（空读清零窗口） | **已修复**：空读不再重置 `_rateWinStartUs` / `_rateWinBaseSamples` |
| 缺陷 B（初始化策略） | **已修复**：`_stepQ16` 初值不再为 1.0，改为 `MIC_DMA_SAMPLE_HZ/16000` 名义比，并在首个观测器调用时统一应用 |
| 缺陷 C（动态估算保护） | **已实施**：时间优先触发 + 样本下限 + 三重丢弃（C1 为**数据停滞**判据，非窗口跨度） |
| 缺陷 D（防静默失效） | **已实施**：新增 `[mic] obs ...` 日志行，含 `rc/got/win_s/win_us/upd/drop/short/full/stale/fs_nom/fs_est/fs_app/src` |
| 缺陷 E（数值安全） | **已实施**：`uint64` 中间量、回绕安全差值、下限/上限/零除守卫、step 钳位 |
| 编译 | `esp32-s3-n16r8-wifi` **SUCCESS**（stage-1 与自检修正后各编一次），0 error；最新 RAM 26.3%（86076/327680），Flash 14.1%（**921037**/6553600） |
| 自检修正 | **已修正 2 处**：C1 由"窗口跨度 >80 ms"改为"数据停滞 >80 ms"（否则稳态窗永不可达）；`_statOverflow` 改为边沿计数（否则粘滞标志使 C2 永久丢窗）。详见第 13 章 |
| 关键语义修正 | `fs_est` 明确为 **DMA 读取速率 R_read**，仅在无积压/无溢出时等于 ADC 生产速率 R_prod；`MIC_DMA_SAMPLE_HZ=50000` 一律标注为**名义值** |

---

## 1. 基线与完整性核对

### 1.1 修改前（与 3B 交付值比对，一致后才继续）

```
1cf4656a5db1e96d36f57698c39b18c6bcb8fe709b655f931ded36b9b4fc637e  firmware/esp32/src/audio/mic_adc.cpp
d7b8c27c0dcdb7a86d582960c83a386dd1e0e80039cd1f6537d0c4f1d90a4f3a  firmware/esp32/src/audio/mic_adc.h
```

### 1.2 修改后（4B 首版 stage-1）

```
51cd76ec25ce7de407b9e1ba0d3090da56c33de6e91a61d8b649a30abf18b214  firmware/esp32/src/audio/mic_adc.cpp
6297e2dea0fef941367db10a7a072555b730ca8203db6873b97e4048d8da655f  firmware/esp32/src/audio/mic_adc.h
```

| 文件 | 修改前 | 修改后 | 行数 |
|---|---|---|---|
| mic_adc.cpp | `1cf4656a…fc637e` | `51cd76ec…f18b214` | 767 → 942 |
| mic_adc.h | `d7b8c27c…aa4f3a` | `6297e2de…a655f` | 357 → 387 |

### 1.3 4B 自检修正后（**当前交付值**）

```
d0f2e49a3c5dc05e5bfb53c680f059e5a79f5dd8522091d732696b403e0cce6b  firmware/esp32/src/audio/mic_adc.cpp
0a4f552fe938b01dd575143467b892764db30732d636a6d10e4732a4761c3149  firmware/esp32/src/audio/mic_adc.h
```

| 文件 | stage-1 | 自检修正后（当前） | 行数 |
|---|---|---|---|
| mic_adc.cpp | `51cd76ec…f18b214` | `d0f2e49a…03e0cce6b` | 942 → 994 |
| mic_adc.h | `6297e2de…a655f` | `0a4f552f…a4761c3149` | 387 → 391 |

> stage-1 版本另备份于 WSL `/tmp/op4d4b_bak2/`，便于 `diff -u` 复核第 13 章的全部改动。

原始文件已备份至 WSL `/tmp/op4d4b_bak/`（仓库外，未写入工程目录）。

---

## 2. 修改清单（文件 / 代码段 / 行号前后对照）

### 2.1 mic_adc.cpp

| 代码段 | 修改前行号 | 修改后行号 | 修改性质 |
|---|---|---|---|
| 构造函数初始化列表 | 24（`_stepQ16`）、28（`_fsInEst`） | 24-27、30 | 初值改为名义比 |
| `updateInputRate()` 头部注释 | 484-490 | 507-513 | 语义修正（读取率 ≠ 生产速率） |
| `MicAdc::readRawBatch()` | 234-344 | **236-366** | 空读分支重写、调用点前移、积压/停滞/返回码采样 |
| `MicAdc::updateInputRate()` | 491-552 | **514-680** | 整体重写（初始化 + 时间优先窗口 + 三重丢弃 + 死区应用） |
| `MicAdc::applyInputRate()` | 562-596 | 690-724 | **未改动**（仅行号位移） |
| `MicAdc::logDmaStats()` | 605-631 | 733-807 | 追加 `[mic] obs ...` 独立日志行（原字段与格式不变），新增行起始 778，`printf` 于 787 |

关键落点：

| 位置 | 说明 |
|---|---|
| cpp 294-297 | `if (got == 0) { updateInputRate(); return; }` —— 空读仍驱动观测器 |
| cpp 248、271-286 | `prevRc` 捕获 + `_statOverflow` **边沿计数**（4B 自检修正） |
| cpp 309-327 | `_lastDataUs = micros()` + `_winMaxGapUs` 窗口内最大间断记录（4B 自检修正） |
| cpp 330-340 | `_readFullStreak` 连续读满计数/清零 |
| cpp 555-570 | 名义比初始化（`_rateInitDone` 首次分支，含 `_lastDataUs`/`_winMaxGapUs` 复位） |
| cpp 575-583 | 窗口度量 + 窗目标（样本门槛 / 时间门槛） |
| cpp 591-617 | C1 **数据停滞**丢弃（`stallUs` 或 `_winMaxGapUs` > `MIC_RATE_MAX_GAP_US`） |
| cpp 619-628 | C2 窗口内溢出**事件**增长丢弃（边沿计数比对） |
| cpp 630-642 | C3 连续读满（积压）丢弃 |
| cpp 645-697 | 时间优先触发 + 样本下限 + 时间过短守卫 + `fs` 计算与钳位 |
| cpp 698-706 | 1/4 平滑、`_rateSource` 标记、`_winMaxGapUs` 归零、1.5% 死区应用 |

### 2.2 mic_adc.h

| 位置 | 内容 |
|---|---|
| 118-146 | 新增常量块：`MIC_RATE_WIN_FIRST_US=100000u`、`MIC_RATE_WIN_US=500000u`、`MIC_RATE_MIN_DT_US=1000u`、`MIC_RATE_WIN_MIN_SAMPLES=256u`、`MIC_RATE_MAX_GAP_US=80000u`、`MIC_RATE_SRC_NOMINAL=0u`、`MIC_RATE_SRC_ESTIMATED=1u` |
| 375-389 | 新增成员：`_rateWinDrops`、`_rateWinShort`、`_rateWinBaseOverflow`、`_readFullStreak`、`_lastDataUs`（micros，替代 stage-1 的 `_lastDataMs`）、`_winMaxGapUs`、`_lastRc`、`_lastGot`、`_rateSource`、`_rateInitDone` |

> 新增成员全部由 `updateInputRate()` 的初始化分支与 `readRawBatch()` 赋值，未依赖构造函数初始化列表顺序（`_rateInitDone` 为类内零初值），避免 `-Wreorder` 风险。

---

## 3. 修改前的设计检查结论（A 前置取证）

| 检查项 | 事实 | 结论 |
|---|---|---|
| 50 kHz 名义率配置位置 | `mic_adc.h:103` `MIC_DMA_SAMPLE_HZ 50000u`；`mic_adc.cpp:176` `cfg.sample_freq_hz = MIC_DMA_SAMPLE_HZ`；`cpp:139` `initCfg.conv_num_each_intr = MIC_DMA_INTR_BYTES` | 50000 是**请求值**，应用层无回读 |
| ADC 时钟与分频换算 | legacy ADC DMA 由驱动内部按采样率换算时钟分频，应用层既不传时钟源也不读回实际分频；`adc_digi_*` 无"查询实际采样率/转换计数"接口（4A §6、R6） | **实际生产率无法从应用层推导** → 本次一律以"名义值"表述，不称实测 |
| `_fsInEst` / `_stepQ16` 初始化路径 | 修改前：`cpp:24` `_stepQ16 = MIC_RESAMPLE_Q16(65536) = 1.0`；`cpp:28` `_fsInEst = MIC_TARGET_SAMPLE_HZ(16000)`；`begin()` 未重新设置二者 | 观测器失效即永久停留 1.0 → 3.125× 快放（4A R3） |
| `got==0` / `ESP_ERR_TIMEOUT` 影响 | 修改前两者都重置窗口且提前 return（`cpp:257-272`、`284-286`） | 窗口进度被反复清零，首窗门槛不可达 |
| `INVALID_STATE` 是否携带有效数据 | 驱动先 memcpy、先归还 item、先写真实长度，最后才依据溢出标志决定返回码（4A §3 反汇编） | 保持 3C 逻辑：`INVALID_STATE` 分支**不丢弃** `got>0` 的数据 |
| 溢出标志生命周期 | 位于驱动 ctx+60，ISR 写入失败置 1，**仅 `adc_digi_start()` 清零**，`stop()` 不清（4A §5） | 只能检测"自 start 以来是否溢出过"，**不能逐次计数**；因此采用窗口起点快照比对，且计数改为**边沿计数**（4B 自检修正） |

---

## 4. 缺陷修复逐项说明

### 4.1 【A】空读清零窗口（核心缺陷，已修复）

**修改前（缺陷）**：`ESP_OK && got==0`（257-263）与 `ESP_ERR_TIMEOUT`（265-272）两个分支都执行
`_rateWinBaseSamples = _statSamples; _rateWinStartUs = micros();`，紧随其后 `if (got==0) return;` 使 `updateInputRate()` 根本不执行。

**后果链（4A R1→R3）**：poll 周期 2 ms « 中断周期 5.12 ms → 每个中断周期内必然出现空读 → 两次空读间至多一个批次（256 条记录）→ `newSamples` 上限 256/512 < 首窗门槛 1024 → `_rateUpdates` 恒 0 → `applyInputRate()` 从不调用 → `_stepQ16` 停在 65536（=1.0）→ 50 kHz 样本被当 16 kHz 输出，**3.125× 快放**。

**修改后**：

- 空读分支只做 `_statTimeout++`，**不再触碰窗口基线与时间锚点**；
- `got == 0` 时先调用 `updateInputRate()` 再 `return`，使纯时间判据可推进；
- 窗口作废权全部收归 `updateInputRate()` 的时间/溢出/积压判据（见 4.3），语义由"丢弃已累计样本"改为"只作废不可信窗口"。

**效果**：`newSamples = _statSamples - _rateWinBaseSamples` 可跨任意多次空读单调累计，首窗 100 ms 内即可达成触发条件。

### 4.2 【B】初始化策略（已修复）

**修改前**：`_stepQ16` 初值 65536（=1.0），等价于"假设输入就是 16 kHz"，对 50 kHz 输入是 3.125× 快放；且该状态是**静默**的（日志显示 `fs_in=16000 step=65536`，无任何错误）。

**修改后（双重兜底）**：

1. 构造初值改为名义比：`_stepQ16 = (MIC_DMA_SAMPLE_HZ << 16) / MIC_TARGET_SAMPLE_HZ = 204800`，`_fsInEst = MIC_DMA_SAMPLE_HZ`；
2. `updateInputRate()` 首个调用进入 `_rateInitDone == 0` 分支：置 `_fsInEst = MIC_DMA_SAMPLE_HZ`、`_rateSource = MIC_RATE_SRC_NOMINAL`、调用 `applyInputRate()`（同时按名义率重算抗混叠 α，避免 α 停留在 8192/近 1.0 造成混叠），随后建立首个窗口基线。

**理由**：1:1 在任何真实采样率下都是错的；名义比的误差量级只剩时钟/分频偏差（未知但远小于 3.125×）。该策略**不声称 50 kHz 为实测值**：`_rateSource` 明确标记为 `nom`，`fs_nom` 与 `fs_est` 在日志中分列。

### 4.3 【C】动态估算保护（已实施）

**(1) 时间优先触发（解决"样本门槛永不达成"）**

```
ready = (newSamples >= winTarget) || (dtUs >= winTargetUs)
winTarget   : 首窗 1024 样本 / 稳态 8192 样本（沿用原常量）
winTargetUs : 首窗 100 ms  / 稳态 500 ms（新增）
```

50 kHz 下 100 ms ≈ 5000 样本，即使只读到 60% 仍有 3000 样本，统计误差 < 0.2%，优于"永不更新"。

**(2) 三重丢弃（承认不可测，而非给一个好看的数字）**

| 判据 | 条件 | 语义 |
|---|---|---|
| C1 **数据停滞** | `nowUs - _lastDataUs > 80000` 或 `_winMaxGapUs > 80000`（= 16384 B ÷ 200000 B/s ≈ 81.92 ms @50 kHz） | 停滞/间断期间 ring 必然写满，ISR 写失败的批次已永久丢失 → 窗口作废。**判据对象是间断，不是窗口跨度**（稳态窗口 164 ms 合法存在，见 13.1） |
| C2 溢出事件增长 | `_statOverflow != _rateWinBaseOverflow`（`_statOverflow` 为**边沿计数**） | 窗口内发生一次新的溢出事件 → 读取速率必然 < 生产速率，不提交；粘滞标志不重复否决后续窗口（见 13.2） |
| C3 读取积压 | `_readFullStreak >= 2`（连续两次读满 `MIC_DMA_READ_BYTES`=4096 B） | 读取被单次上限限幅，`R_read` 由读取节奏决定，不能冒充 `R_prod` |

**(3) 附加守卫**

- `newSamples < MIC_RATE_WIN_MIN_SAMPLES(256)` → 记 `_rateWinShort++` 并重建窗口（时间到了但样本太少 = 不可信）；
- `dtUs < MIC_RATE_MIN_DT_US(1000)` → 重建窗口（`micros()` 量化与批次相位误差过大）；
- `fs` 钳位到 `MIC_FS_IN_EST_MIN_HZ..MAX_HZ`（8000…96000，沿用原常量）。

**(4) 平滑与应用**

首测直采，其后 `fs = (3*old + new)/4`；`_rateUpdates++` 后计算目标 step 并与当前 `_stepQ16` 比较，**首测必应用**，此后相对变化 ≥1.5% 才 `applyInputRate()`（沿用 3B 死区，未擅自放宽/收紧）。

### 4.4 【D】防静默失效的统计字段（已实施）

`logDmaStats()` 内新增**独立一行**（原 `ok/timeout/inv_state/ovf/non4/.../fs_in/step` 字段与格式完全未动，避免下游日志解析被破坏）：

```
[mic] obs rc=0x%x got=%u win_s=%u win_us=%u upd=%u drop=%u short=%u full=%u stale=%u fs_nom=%u fs_est=%u fs_app=%u src=%s
```

| 字段 | 来源 | 用途 |
|---|---|---|
| `rc` | `_lastRc`（最近一次 `adc_digi_read_bytes` 返回码） | 区分 OK/TIMEOUT/INVALID_STATE 真实占比 |
| `got` | `_lastGot`（字节） | 单次读取量分布（0/256/512/1024/4096） |
| `win_s` | `_statSamples - _rateWinBaseSamples` | **窗口是否在推进**（旧实现恒 ≤512） |
| `win_us` | `micros() - _rateWinStartUs` | 窗口墙钟 |
| `upd` | `_rateUpdates` | **关键判据：长期为 0 即自适应从未生效** |
| `drop` | `_rateWinDrops`（新增） | 窗口被 C1/C2/C3 丢弃次数 |
| `short` | `_rateWinShort`（新增） | 时间到但样本不足下限次数 |
| `full` | `_readFullStreak` | 积压代理指标（SDK 无可读字节接口，4A §6） |
| `stale` | `(micros() - _lastDataUs) / 1000` | 最近一次读到数据的距今毫秒数（识别停滞/饿死；改用 µs 源后与窗口锚点同源） |
| `fs_nom` | 常量 `MIC_DMA_SAMPLE_HZ` | 名义值（请求值，非实测） |
| `fs_est` | `_fsInEst` | 观测器估算的 **R_read** |
| `fs_app` | `_stepQ16 * 16000 / 65536` | 重采样器**实际采用**的输入率（真正作用于输出） |
| `src` | `_rateSource` | `nom`（名义比） / `est`（观测值） |

Ring buffer 可读字节数：按 4A §6 结论，应用层**无法安全获取**（句柄在驱动私有 ctx+52），本次**未伪造**该量，以 `full` 与 `ovf` 代理。

### 4.5 【E】数值安全（已实施）

| 风险 | 处理 |
|---|---|
| `newSamples * 1e6` 溢出 | `static_cast<uint64_t>(newSamples) * 1000000ULL / dtUs` |
| `_statSamples` uint32 回绕（23.8 h @50 kHz） | 全程使用无符号差值 `_statSamples - _rateWinBaseSamples`，回绕点仍得正确增量；`dtUs`/`winUs` 同理 |
| 除零 | `dtUs` 先经 `>= MIC_RATE_MIN_DT_US(1000)` 守卫，`applyInputRate` 内除数为常量 16000 |
| `step` 溢出/越界 | `applyInputRate()` 内 64 位计算 + `MIC_STEP_Q16_MIN/MAX` 钳位；本次比较用 `stepNew` 亦按同界钳位 |
| `fs` 荒谬值 | 8000…96000 钳位 |
| `_readFullStreak` 无限增长 | 上限 `0xFFFFFFFF` 保护 |
| `_lastDataUs` 未初始化即参与差值 | 类内零初值 + `_rateInitDone` 分支置为 `nowUs`；`micros()` 单调（71.6 分钟回绕下无符号差值仍正确） |

---

## 5. 三速率关系（本次明确分层，禁止混称）

| 速率 | 定义 | 本工程对应量 | 可观测性 | 本次表述口径 |
|---|---|---|---|---|
| **R_prod**（ADC 生产） | ADC 硬件按 `sample_freq_hz` 实际产生的转换数/秒 | 无计数器 | **当前无法确定**（需示波器/逻辑分析仪，或驱动内部计数） | 一律称"名义 50000"，**禁止**称实测 |
| **R_read**（DMA 读取消费） | `adc_digi_read_bytes` 返还并通过校验的记录数 ÷ 墙钟 | `_fsInEst`（`fs_est`） | 可观测 | 仅"读取速率"；**只有在无积压、无溢出、无丢样时** `R_read ≡ R_prod` |
| **R_app**（重采样器采用） | 由 `_stepQ16` 反推的输入率，决定输出样本率 | `fs_app = step * 16000 / 65536` | 可观测 | 真正作用于 PCM 输出的量；与 `fs_est` 之间夹着 1.5% 死区 |

关系式与当前取值：

```
stepQ16 = R_app / MIC_TARGET_SAMPLE_HZ * 65536
名义比：step = 50000/16000*65536 = 204800   → R_app = 50000（src=nom）
实测比（稳态）：step = R_read/16000*65536   → R_app = R_read（src=est）
输出样本率 = R_app / step * 65536 = 16000   （设计目标，与 R_app 取值无关）
```

`processSample` 侧另有两个独立量：输入侧 `_statSamples`（= R_read 计数）、输出侧 `_statPcmOut`（PCM 环写入计数），二者只用于统计，**不参与** `fs` 计算。PCM 环满时覆盖最旧样本（无阻塞、无反压），因此应用侧消费速度不会拖慢 DMA 读取——"消费速率被误认作生产速率"的风险只来自 DMA 环积压，C3 已针对此点。

---

## 6. 空读行为（修改前后对照）

| 项目 | 修改前 | 修改后 |
|---|---|---|
| `ESP_OK && got==0` | `_statTimeout++`；**重置窗口基线+锚点**；提前 return | `_statTimeout++`；**不动窗口**；调用 `updateInputRate()` 后 return |
| `ESP_ERR_TIMEOUT` | `_statTimeout++`；**重置窗口基线+锚点**；提前 return | `_statTimeout++`；**不动窗口**；调用 `updateInputRate()` 后 return |
| `ESP_ERR_INVALID_STATE` | `_statInvalidState++`、`_statOverflow++`；不重置；`got>0` 继续解析 | `_statInvalidState++` 不变；`_statOverflow++` 改为**边沿计数**（仅"非 INV→INV"跃变计一次）；不重置；`got>0` 继续解析（保持 3C 结论） |
| 空读是否推进时间窗口 | 否（观测器不执行） | 是 |
| 窗口是否可能因空读被清空 | 是（每次空读都清空） | 否（仅 C1/C2/C3/样本不足/时间过短可作废） |
| 停滞时间的处理 | 通过"丢弃已累计样本"间接排除 | 通过 C1（**数据停滞 > 80 ms** 或**窗口内最大间断 > 80 ms**）与 `stale` 字段显式识别，**不丢弃已累计进度** |

---

## 7. 溢出与积压保护矩阵

| 场景 | 触发条件 | 本次行为 | 日志表现 |
|---|---|---|---|
| 应用阻塞（`playHelloHi` 1.87 s、TCP 收包） | 期间 ISR 写满 ring | 恢复后**首个**窗口被 C1 丢弃（`_winMaxGapUs` 记下 1.87 s 间断）；C2 因边沿计数不再重复丢窗；随后 C3 在 ring 排空前再丢 1-3 次 | `drop` 增长 1-4 后停止增长，`ovf`/`inv_state` 各增 1，`stale` 峰值大 |
| 溢出粘滞 | `ctx[60]=1` 至下次 `adc_digi_start()` | 只影响紧邻窗口一次（`_statOverflow` 为**边沿计数**，粘滞期间不再增长），后续窗口可正常提交 | `inv_state` 逐次增长而 `ovf` 只在跃变时 +1（二者不再恒等，属预期） |
| 短期积压（单次读满） | `got == 4096` | 记 `full++`；同一 poll 结束即评估 | `full` 抖动 |
| 持续积压（连续读满 ≥2） | ring 长期有积压 | C3 判定，窗口不提交（有样本时才计 `drop`） | `full` 稳定 ≥2，`upd` 不增长 |
| 稳态无积压 | `got < 4096` 且无溢出 | 窗口按 100 ms/500 ms 正常提交 | `win_s` 达 1024/8192，`upd` 递增，`fs_est` 稳定 |
| 完全无数据 | `stale` 持续增长 | 窗口被 C1 的**停滞分支**（`stallUs > 80 ms`）持续丢弃，每次评估计一次 `drop` | `stale` 单调增长，`drop` 高速增长，`upd` 不增长 |

---

## 8. 静态检查与编译结果

### 8.1 静态自检

| 检查 | 结果 |
|---|---|
| 函数定义唯一性（`readRawBatch`/`updateInputRate`/`applyInputRate`/`logDmaStats`） | 各 1 处，无重复定义 |
| 花括号配平 | 一致（无缺失） |
| `updateInputRate()` 调用点 | 2 处（空读前 return、批次末处理），覆盖所有分支 |
| 窗口基线赋值点 | 7 处（初始化 1 + C1/C2/C3 + 样本不足 + 时间过短 + 提交后），每处同步 `_winMaxGapUs = 0`；全部在 `updateInputRate()` 内部，`readRawBatch` 已无任何基线写入 |
| 新增符号冲突 | 9 个新成员名在本工程 `.cpp/.h` 中均无重名 |
| 修改文件数 | 仅 2 个目标文件；`git status` 中其余 `M`/`??` 条目为历史遗留，本次未触碰 |
| Git | `HEAD` 仍为 `25afd3b`，无 commit/stage/checkout/stash 等写操作 |

### 8.2 编译

```
命令：pio run -e esp32-s3-n16r8-wifi
结果：SUCCESS（exit 0），0 error
RAM:   26.3%  (86076 / 327680 bytes)
Flash: 14.1%  (921037 / 6553600 bytes)      ← 自检修正后（stage-1 为 920981）
产物：firmware.bin
```

为确保新代码真实参与编译（而非命中旧对象缓存），额外删除 `.pio/build/esp32-s3-n16r8-wifi/src/audio/mic_adc.cpp.o` 后重编，日志确认出现 `Compiling .pio/build/esp32-s3-n16r8-wifi/src/audio/mic_adc.cpp.o` 并再次 SUCCESS。**未烧录**该 bin。

---

## 9. 边界遵守声明

- 仅修改 `mic_adc.cpp`、`mic_adc.h`；未改 VAD 阈值、RingBuffer 容量、TCP 协议、PC 端、WAV 头、Whisper、MAX9814 配置、DC 去除与低通参数，用户设定的 `_silenceMs=1200` 未触碰。
- 未修改 3C 的 M1（`INVALID_STATE` 不重置锚点），未修改驱动/SDK，未 fork legacy ADC 驱动。
- 未烧录、未复位、未操作串口、未改 NVS、未做硬件测试。
- 未执行任何 Git 写操作，未清理工作区，未覆盖任何既有 `.md` 报告（4A 报告 `OP-4D.4A_review.md` 保持原样）。
- 备份与中间脚本均落在仓库外（`/tmp/op4d4b_bak/` 与本地会话 temp 目录）。
- 编译成功后**停止**，等待人工审核。

---

## 10. 遗留问题

1. **R_prod 仍不可测**：应用层没有任何 ADC 实际转换计数接口，`fs_est` 只能是"读取端观测"；在溢出场景下必然**低估**，且低估幅度无法从应用侧量化。
2. **ring 可读字节缺失**：`vRingbufferGetInfo` 需要驱动私有句柄且未声明线程安全，`full` 只是"是否触到 4096 B 上限"的二值代理，无法区分"积压 4097 B"与"积压 16000 B"。
3. **名义值 50000 未经真机验证**：实际达成率取决于驱动分频取整，可能在数百 Hz 甚至更大量级上偏离请求值；首个窗口提交前，`src=nom` 期间的输出率继承该偏差（现已从"3.125× 快放"降级为"时钟误差级"）。
4. **1.5% 死区偏宽**（±750 Hz @50 kHz，对应输出 ±0.75%）：3C-A3 的保留意见仍成立。本次刻意保留原策略以免与 3B 行为叠加变化，若真机要求 ±0.1% 级稳定，需在后续单独裁决收紧。
5. **溢出计数不可逐次**：驱动只提供粘滞标志，`_statOverflow` 现已改为**边沿计数**，表示"溢出事件（episode）次数"，仍不等于丢样批次数；`inv_state` 逐次计、`ovf` 按事件计，二者在溢出期内不再恒等（预期行为）。
6. **窗口丢弃策略下的 `upd` 语义**：`upd` 只统计"成功提交"的次数，长时间积压时恒不增长；判断时需结合 `full`/`drop` 一起看，不能单凭 `upd==0` 断言故障。
7. **`_lastDataUs` 起点语义**：初值在 `_rateInitDone` 首次分支置为 `nowUs`（视为数据新鲜），`stale` 由 `(micros() - _lastDataUs)/1000` 得出；若从未读到数据则 `stale` 从该起点单调增长，不影响判据但读数需知晓。
8. **真机行为仍未验证**：空读率、`_rateUpdates` 实际值、是否仍存在静默溢出，全部为 E4（推导）级别，本次边界禁止串口/烧录。

---

## 11. 真机验证建议（下一轮串口只读抓取）

抓取 ≥60 s 稳态日志，按下表判定：

| 观测项 | 期望（修复生效） | 若不符合的含义 |
|---|---|---|
| `upd` | 60 s 内持续增长（≥100，500 ms 窗） | 仍为 0 → 触发条件或窗口丢弃仍过严，需查 `drop`/`short` |
| `win_s` | 首窗后稳定达 8192 | 恒 ≤512 → 窗口仍被高频清空，检查是否误入 C3/C1 |
| `win_us` | 与 500 ms 同量级 | 远小于 500 ms 且 `upd` 增长 → 走的是样本门槛分支（正常，说明吞吐高） |
| `timeout / ok` | 比值 ≈ 空读率（3D 记录过约 61%），**不影响 `upd`** | 空读率极高但 `upd` 仍增长 → 修复符合预期 |
| `src` | 启动后 ≤1 s 由 `nom` 转 `est` | 长期 `nom` → 无窗口可提交 |
| `fs_nom` / `fs_est` / `fs_app` | 三者逐步收敛；`fs_app` 与 `fs_est` 差值 < 1.5% | `fs_est` 稳定在 8000/96000 钳位值 → 窗口受积压/集中读污染 |
| `drop` / `short` | 稳态基本不增长 | 稳态持续增长 → 存在持续积压或持续溢出 |
| `full` | 稳态为 0 或偶发 1 | 稳态 ≥2 → 单批 4096 B ≤ 20.48 ms 的读取能力不足，读取节流需再议 |
| `stale` | 稳态 < 100 ms 抖动 | 长时间大值 → loop 被阻塞，需查 `playHelloHi`/TCP |
| 输出音频 | WAV 时长与真实时长一致、音调正常（3.125× 消失） | 仍快放 → 检查 `step` 实际值是否 ≈204800 且 `src=est` |
| `ram`/`flash` | 26.3% / 14.1%（本报告基线） | 异常增长 → 检查是否误引入缓冲 |

建议的对照实验（只读，不改代码）：稳态运行 60 s 抓一轮；再触发一次录音上传（制造应用阻塞）抓一轮，对比 `drop`/`ovf`/`stale` 变化，验证 C1/C2 是否按预期作废窗口而不污染 `fs_est`。

---

## 12. 证据等级

| 等级 | 定义 | 本报告条目 |
|---|---|---|
| E1 源码事实 | 逐行可核对 | 全部修改点、空读行为对照、调用点、行号 |
| E2 反汇编事实 | 引用 4A 对 `libdriver.a` 的反汇编 | `INVALID_STATE` 携带数据、溢出标志粘滞、BYTEBUF 16384 B |
| E3 SDK 契约 | 头文件声明 | 无可读字节接口 |
| E4 参数推导 | 由常量算术得出，未上机 | 5.12 ms 中断周期、81.92 ms ring 容量、204800 名义 step、3.125× |
| E5 未验证 | 需串口/示波器 | `_rateUpdates` 实际值、空读率、ADC 实际供样率、修复后音频是否恢复正常 |

**声明**：本报告不声称 50000 为实测采样率，不声称真机已验证修复效果；一切"实际发生"类判断停在 E4/E5，等待人工审核与下一轮串口取证。

---

## 13. 4B 自检发现的逻辑冲突与修正

> 本章为交付后自检补充。所列为 **4B stage-1 自身引入**的问题，与本轮修复的 A/B 原缺陷无关。已全部修正并重编通过，仍**未烧录、未上机**。

### 13.1 第一处：C1 判据与稳态窗口目标互斥（P0，已修正）

**修改前（stage-1，cpp 563）**
```cpp
// C1 窗口跨度超过 DMA ring 满容量时间（16384 B ≈ 81.92 ms @50 kHz）
if (dtUs > static_cast<uint32_t>(MIC_RATE_MAX_GAP_US)) { _rateWinDrops++; ... return; }
```

**冲突推导（纯算术，E4）**
| 量 | 值 | 与 C1 阈值（80 000 µs）关系 |
|---|---|---|
| 首窗样本目标 `MIC_RATE_WIN_SAMPLES_FIRST` = 1024 | 50 kHz 下 20.48 ms | 20.48 ms < 80 ms → **可通过**（走样本门槛，非时间门槛） |
| 稳态样本目标 `MIC_RATE_WIN_SAMPLES` = 8192 | 50 kHz 下 **163.84 ms** | 163.84 ms > 80 ms → **必然先被 C1 丢弃** |
| 稳态时间门槛 `MIC_RATE_WIN_US` = 500 000 µs | 500 ms | 500 ms > 80 ms → **同样先被丢弃** |

**后果链**：窗口在 dt 跨过 80 ms 时就被作废 → `newSamples` 永远到不了 8192、`dtUs` 永远到不了 500 ms → 每窗必丢 → `_rateUpdates` 停在 1 → `_fsInEst` 冻结在首窗直采值 → `src` 恒为 `est`（**假装已收敛**）→ 自适应跟踪实质失效；且因 `src=est`，日志上看不出"已停止更新"，属静默失效。
即：stage-1 用"环跨度"上限去否决一个**设计上必然超过该上限**的窗口，判据与目标自相矛盾。

**修改后（cpp 591-617）**
```cpp
const uint32_t stallUs = nowUs - _lastDataUs;
if (stallUs > static_cast<uint32_t>(MIC_RATE_MAX_GAP_US)
    || _winMaxGapUs > static_cast<uint32_t>(MIC_RATE_MAX_GAP_US)) { ... }
```
| 条件 | 语义 |
|---|---|
| a) `nowUs - _lastDataUs > 80 ms` | 当前仍无数据（ADC 停摆 / loop 卡住），窗口内样本已不可信 |
| b) `_winMaxGapUs > 80 ms` | 窗口**曾经**出现 >80 ms 间断（阻塞恢复后的第一窗口） |

**为什么 b) 不能省**：`updateInputRate()` 在"本次已读到数据"之后才被调用（cpp 393），此时 `_lastDataUs` 已刷新为当前时刻，只看 a) 会让"阻塞刚恢复"的那一次永远看不到 1.87 s 的间断，窗口照常提交，`fs = 8192 样本 / 1.87 s ≈ 4380 Hz`（被钳到 8000）→ 从"丢窗"退化为"错值"，比原缺陷更坏。因此间断必须在 cpp 309-327 **刷新 `_lastDataUs` 之前**记账到 `_winMaxGapUs`。

**单位统一**：删除 stage-1 的 `_lastDataMs`（millis），新增 `_lastDataUs`（micros），与窗口锚点 `_rateWinStartUs` 同源；日志 `stale` 改为 `(micros() - _lastDataUs)/1000`。全文件不再出现 ms/us 混算（`_lastDataMs` 已无残留引用，已 grep 验证）。

**`_winMaxGapUs` 归零点**：7 处（初始化、C1、C2、C3、样本不足、时间过短、提交后）。提交后必须归零，否则上一窗 60 ms 级间断会残留到下一窗，被 C1 误判为停滞。

### 13.2 第二处：`_statOverflow` 逐次累加使 C2 永久丢窗（P0，已修正）

**修改前（stage-1，cpp 271-273）**
```cpp
} else if (rc == ESP_ERR_INVALID_STATE) { _statInvalidState++; _statOverflow++; }
```
驱动 `ctx+60` 的溢出标志**只在 `adc_digi_start()` 清零**（4A §5 反汇编事实 E2）。`begin()` 只调一次 `adc_digi_start()`，因此一次溢出后，**此后每次成功读取都返回 `INVALID_STATE`** → `_statOverflow` 每 poll +1 → C2 的"计数与窗口快照不等"判据**持续成立** → 每个窗口都被丢弃 → `_rateUpdates` 再次冻结。

触发门槛低到必然发生：`playHelloHi` 1.87 s 播放在启动阶段就会塞满 81.92 ms 容量的 ring，一次溢出即触发粘滞，此后全程 `upd` 不复增长。**这是与 13.1 同构的第二处静默失效。**

**修改后（cpp 248、271-286）**：改为边沿计数，仅"非 `INVALID_STATE` → `INVALID_STATE`"跃变计一次，`_statInvalidState` 仍逐次计（日志语义不变）。
```cpp
const uint32_t prevRc = _lastRc;
...
if (prevRc != static_cast<uint32_t>(ESP_ERR_INVALID_STATE)) { _statOverflow++; }
```
C2 语义随之收敛为"**窗口内是否发生过一次新的溢出事件**"——这正是 4A M5 的原意（"溢出 → `R_read < R_prod`，该窗不可提交"），且不会因粘滞重复否决后续窗口。

### 13.3 改动汇总（stage-1 → 修正后）

| 位置 | 修改内容 |
|---|---|
| cpp 248 | 新增 `prevRc` 捕获（供边沿判定） |
| cpp 271-286 | `_statOverflow` 边沿计数 |
| cpp 309-327 | `_lastDataUs`（micros）替代 `_lastDataMs`；新增 `_winMaxGapUs` 最大间断记账 |
| cpp 556-559 | 初始化分支：`_lastDataUs = nowUs` |
| cpp 591-617 | **C1 改为数据停滞判据**（双条件取或） |
| cpp 613/625/639/661/671/706 | 各窗口重建点补 `_winMaxGapUs = 0` |
| cpp 831 | `stale` 改用 `(micros() - _lastDataUs)/1000` |
| h 136-143 | `MIC_RATE_MAX_GAP_US` 注释改为"数据停滞上限"，明确**不是**窗口跨度 |
| h 382-383 | 新增/替换成员 `_lastDataUs`、`_winMaxGapUs`（`_lastDataMs` 删除） |

行数：cpp 942 → 994，h 387 → 391。`git status` 未变，`HEAD` 仍 `25afd3b`，无 Git 写操作；未触碰 VAD/RingBuffer/TCP/PC 端/WAV 头/Whisper/MAX9814/DC 去除/低通参数，`_silenceMs=1200` 未动。

### 13.4 编译结果

```
命令：pio run -e esp32-s3-n16r8-wifi
结果：SUCCESS（Took 4.93 s），0 error 0 warning(mic_adc)
日志：Compiling .pio/build/esp32-s3-n16r8-wifi/src/audio/mic_adc.cpp.o  （真实重编）
RAM:   26.3%  (86076 / 327680 bytes)
Flash: 14.1%  (921037 / 6553600 bytes)   ← stage-1 为 920981（+56 B：新增分支与注释文本）
```

### 13.5 静态推演（E4：算术推导，未上机）

**前提**：50 kHz 名义率 → 1 样本 = 20 µs；`MIC_DMA_READ_BYTES = 4096 B = 2048 样本`；ring 16384 B = 4096 样本 = 81.92 ms；空读率按 3D 记录约 61%，但**空读不改变 `_statSamples` 的长期增速**（数据仍会被后续读取取走）。

| 问题 | 推演 | 结论 |
|---|---|---|
| 首窗能否在 80 ms 内完成 | 首窗门槛 = 1024 样本（20.48 ms）或 100 ms。50 kHz 下样本门槛先到；期间 poll 间隔为单批处理耗时（≤2048 样本，ms 级）→ 最大间断远小于 80 ms | **能**，约 20.5 ms 完成，`_rateUpdates` → 1，`src` → `est` |
| 稳态窗能否完成 | 稳态门槛 = 8192 样本（163.84 ms）或 500 ms。**窗口跨度本身超过 80 ms 合法**；关键是*间断*而非*跨度*。稳态 poll 间隔 ms 级 → `_winMaxGapUs` ≈ ms 级 < 80 ms | **能**，约 164 ms 提交一次；若 `fs_est` 被钳到 8000 Hz，则 8192 样本需 1024 ms > 500 ms，由时间门槛在 500 ms 提交（`newSamples ≈ 4000 ≥ 256`，`fs` 复算 ≈ 8000） |
| C1 是否会误伤稳态窗 | 不会：a) `stallUs` 在"读到数据后立即评估"的路径上恒为 ms 级；b) `_winMaxGapUs` 只在真实间断时变大，且每窗提交/重建即归零 | **不误伤**，这是本次修正的直接效果 |
| C1 何时应触发 | ① loop 阻塞 >80 ms（`playHelloHi` 1.87 s、TCP 收包、WiFi 重连）→ 恢复后第一窗口由 b) 命中；② ADC 完全停摆 → a) 每次评估都命中 | **正确**（丢窗而非凑数） |
| C2 何时应触发 | 仅当窗口内发生**新的一次**溢出事件，且 C1 未先行捕获（例如读取节流导致 ring 渐进填满、poll 间隔仍 <80 ms）。粘滞期间不再重复触发 | **正确**（修正后） |
| C3 何时应触发 | 连续两次 `got == 4096`（ring ≥ 8192 B 积压）。阻塞后排空前通常命中 1-3 次，`got` 变短即自动解除 | **正确**，代价是阻塞后约 2-4 次丢窗，之后恢复正常提交 |
| 阻塞后是否可能"错值提交" | b) 条件保证 1.87 s 间断在第一窗口即被发现→丢弃；不存在 `8192/1.87 s` 被当成 `fs` 的路径 | **不存在** |
| 残留观感风险 | 无数据期间每次 poll 计一次 `drop`，日志 `drop` 会高速增长（~500/s） | 属预期可读信号：稳态 `drop` 高速增长即意味着 ADC 无数据或 loop 未运行 |

**仍不可证的部分（E5）**：真机空读率、`fs_est` 实际收敛速度、阻塞后重同步时长、`drop` 稳态绝对值，均需下一轮串口只读抓取验证（见第 11 章表）。
