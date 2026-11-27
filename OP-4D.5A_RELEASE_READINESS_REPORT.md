# OP-4D.5A 发布准备只读审计报告

- 工程根：`/home/hqb/projects/esp32-voice-ai`
- 审计日期：2026-11-24
- 审计性质：**只读**（read-only）发布准备审计
- 审计对象：OP-4D.5 真实硬件验证前最后一次发布准备
- 本轮未执行的动作：未编译、未运行仿真、未烧录、未擦除、未复位、未打开串口、未连接设备、未读写 NVS、未执行任何 Git 写操作、未修改任何源码/配置/历史报告/脚本/仿真资产
- 本轮唯一写入：本文件 `OP-4D.5A_RELEASE_READINESS_REPORT.md`

## 0. 判定摘要（先读结论）

| 项 | 结论 |
|---|---|
| 最终判定 | **LIMITED（有条件放行）** |
| 是否建议进入 OP-4D.5B | **建议进入，但必须先落实 §3.6 的 4 条前置条件** |
| P0（阻止验证的致命缺陷） | 0 项 |
| P1（阻止或显著威胁验证的缺陷/流程风险） | 3 项（均为流程/口径类，可在 5B 执行前用清单消解） |
| P2（影响验证可信度或诊断能力） | 4 项 |
| P3（代码整洁/遗留项） | 2 项 |

判定依据：源码静态链路上未发现会直接导致"验证无法进行或必然得出错误结论"的代码级 P0；但存在 3 项 P1，其中 2 项是**烧录/镜像流程风险**（QIO 复位循环、当前构建产物未经真机验证），1 项是**验证口径风险**（PC 端 WAV 头固定 16000，若用 WAV 头判断真实采样率必然得出"通过"的假结论）。这三项不阻止验证本身，但若不按 §4 清单执行，会直接导致"变砖循环"或"错误 PASS 结论"，因此不满足"无阻止验证的 P0/P1"的 PASS 定义，判 **LIMITED**。

---

# 第一部分 基线核实与文件清单

## 1.1 基线哈希核对（全部匹配）

| 对象 | 期望值 | 实测值 | 结论 |
|---|---|---|---|
| `mic_adc.cpp` SHA256 | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` | `1890d457…d557ba6a` | **一致** |
| `mic_adc.h` SHA256 | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` | `dc2b3671…b6370e59d` | **一致** |
| Git HEAD | `25afd3bbb942ddd789426796e1544b5219ac7897` | `25afd3bb…9ac7897` | **一致** |

结论：4B 系列修复后的最终态源码与 HEAD 基线均未被后续操作破坏，本次审计建立在与 4B 归档时**逐字节一致**的基线上。

## 1.2 音频相关文件现状（SHA256 / mtime / Git 工作区状态）

| 文件 | 大小(B) | SHA256 | mtime | git 状态 |
|---|---|---|---|---|
| `firmware/esp32/src/audio/mic_adc.cpp` | — | `1890d457…ba6a` | 2026-11-24 17:08 | `M`（已修改，1094 行差异） |
| `firmware/esp32/src/audio/mic_adc.h` | — | `dc2b3671…e59d` | 2026-11-24 17:08 | `M`（已修改，242 行差异） |
| `firmware/esp32/src/audio/mic_uploader.cpp` | 23765 | `d1c0fbda8ae91fed82c3727bdf347d39937eb2f2c9cd0459a1032dc8b4d9dde5` | 2026-09-29 08:01 | 干净（与 HEAD 一致） |
| `firmware/esp32/src/audio/mic_uploader.h` | — | `c3a62fbdbe0db73a1afce4f9cabec6b05853bcf7b332ab956e45348b66331cd7` | — | 干净 |
| `firmware/esp32/src/vad/energy_vad.cpp` | — | —（内容 +2/−2 行） | — | `M`（已修改，仅 2 行量级） |
| `firmware/esp32/src/vad/energy_vad.h` | — | — | — | 干净 |
| `firmware/esp32/src/main.cpp` | — | — | — | `M`（已修改） |
| `firmware/esp32/platformio.ini` | — | — | — | **干净（与 HEAD 一致）** |
| `pc/wifi_server.py` | — | — | — | `M`（已修改） |
| `pc/voice_pipeline.py` | 6858 | `d6d9168a21c901a85667de747b617bb21af97f7a9017b4c0a845ef4d0a847623` | 2026-09-26 07:51 | 干净 |
| `pc/send_wav.py` | 10749 | `392574ca0ba7aac25b00a91fab8b7c6f6986ec6502fd680e382020a9e6174377` | 2026-09-10 07:34 | 干净 |
| `firmware/esp32/src/config/device_config.cpp` | — | `270a697473324b5226c13bd44f648a833a32605d08133c4bbd12d3e272d6d14b` | — | 干净 |
| `pc/analyze_wav.py` | — | `bd44558cce887e054616bbe120b717aa672279583df5c2e2209219c4db556091` | — | 干净 |

说明：

1. **RingBuffer 无独立文件**。PCM 输出环形缓冲位于 `mic_adc.h` 成员 + `mic_adc.cpp:544-573` 的 `pushPcm()`、`mic_adc.cpp:1150-1222` 的 `available()/read()`、`mic_adc.cpp:1231-1239` 的 `clear()`。因此"D 类 RingBuffer 检查"全部落在 `mic_adc.cpp/.h` 两个文件内，二者哈希已验证与基线一致。
2. 早期候选清单中的 `firmware/esp32/src/audio/voice_activity.h` **不存在**，经全量 `grep -rn voice_activity firmware/esp32/src firmware/esp32/*.ini` 无任何命中，`main.cpp` 的 8 个本地 include 中亦无该项（`main.cpp:1-30`）。判定为**历史候选文件名误记，非缺失依赖，不构成问题**。
3. 工作区存在大量**未跟踪的历史报告**（`OP4B_*.md`、`OP-4D.*.md` 等）与上述 `M` 文件，属 4B/5A 系列审计的正常留存，本次未做任何 Git 写操作（未 `add`/`commit`/`stash`/`checkout`）。

## 1.3 与 HEAD 的只读差异（仅报告，不修复）

| 文件 | 差异规模 | 性质判断 |
|---|---|---|
| `mic_adc.cpp` | +1094 行 | 相对 HEAD 基线**几乎整文件重构**：HEAD 版本不含自适应采样率估算、抗混叠、RingBuffer 覆盖、DMA 统计等能力；当前版本为 4B.1–4B.8 系列修复后的最终态 |
| `mic_adc.h` | +242 行 | 同上，新增观测器/统计/重采样成员与常量（`MIC_RATE_*` 系列） |
| `energy_vad.cpp` | +2/−2 行 | 极小改动（阈值或参数微调），状态机结构未变 |
| `main.cpp` | 中等 | 接线 `g_mic.begin(MIC_GPIO)`、`g_uploader.begin(&g_mic,&g_vad)` 等 |
| `pc/wifi_server.py` | 中等 | RECM/RPTF 协议处理与 WAV 落盘逻辑 |

**关键结论**：HEAD（`25afd3bb…`）**不等于**当前可运行源码。这意味着"HEAD 基线一致"只证明源码未被后续误改，**不能**作为"HEAD 版本可回退"的依据——回退到 HEAD 会失去全部 4B 修复。烧录验证必须使用当前工作区源码构建的镜像，不得 checkout 到 HEAD 构建。

## 1.4 构建产物现状（只读检查，未重新编译）

| 产物 | 大小(B) | SHA256 | mtime | 头部 4 字节 | flash mode |
|---|---|---|---|---|---|
| `firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/firmware.bin` | 922208 | `cf7eacb3d1e45dd9aa958a9afc45993db8c910026660873bc4cee0bb8d8e178a` | 2026-11-24 17:08 | `e9 05 02 4f` | byte2=`0x02`=**DIO** |
| `…/bootloader.bin` | 15104 | — | 2026-11-24 10:01 | `e9 03 02 4f` | byte2=`0x02`=**DIO** |
| `…/partitions.bin` | 3072 | — | 2026-11-24 10:01 | `aa 50 01 02` | 标准分区表 magic |
| 历史真机已验证镜像（OP4B_1 §2.1） | 919600 | `1276b45ad5c1d5b4bfe19ff5532d6fec23f8fbfa2e836cc34ffe9d48aa1ed657` | — | `e9 05 02 4f` | **DIO** |

两点必须写进 5B 前置条件：

1. **当前 `firmware.bin`（922208 B / `cf7eacb3…`）与历史真机已验证镜像（919600 B / `1276b45a…`）不是同一个二进制**，二者相差 2608 B。当前产物是 4B.4 修复后的新构建，**尚未经过任何真机验证**。5B 必须重新构建并记录新哈希，禁止把旧哈希当作本次验证的验收依据。
2. 当前构建产物头部 byte2 = `0x02`（DIO），与"必须 DIO"的历史结论一致；但 `platformio.ini:19` 的 `flash_mode = qio` 未改。若 5B 用 `pio run -t upload` 直接烧录，esptool 会按 qio 改写 bootloader 头 → 立即触发 OP-4B.2/4B.3 已证实的 QIO 复位循环（见 §4、P1-1）。

## 1.5 真实调用链（文件:行号，逐段核对，禁止函数名推断）

### 1.5.1 冷启动与初始化

| 序 | 位置 | 代码事实 |
|---|---|---|
| 1 | `main.cpp:29` | `#define MIC_GPIO 1`（麦克风接 GPIO1） |
| 2 | `main.cpp:143` | `static EnergyVad g_vad;`（全局 VAD 实例） |
| 3 | `main.cpp:893-894` | `g_mic.begin(MIC_GPIO)`（把 GPIO1 传入） |
| 4 | `mic_adc.cpp:39` | 构造函数默认 `_chan(ADC1_CHANNEL_0)` |
| 5 | `mic_adc.cpp:125` | `_chan = static_cast<adc1_channel_t>(gpio - 1)` → GPIO1 ⇒ `ADC1_CHANNEL_0` |
| 6 | `mic_adc.cpp:190` | `adc_digi_initialize(&initCfg)`（失败打印 L194） |
| 7 | `mic_adc.cpp:206-222` | `adc_digi_pattern_config_t pattern`：`pattern.channel = _chan`、`atten = ADC_ATTEN_DB_12`（L210）、**`format` = TYPE2**（由 `MIC_ADC_DIGI_FORMAT` 决定） |
| 8 | `mic_adc.cpp:223` | `cfg.sample_freq_hz = MIC_DMA_SAMPLE_HZ`（=50000 Hz 名义请求值） |
| 9 | `mic_adc.cpp:227` | `adc_digi_controller_configure(&cfg)`（失败打印 L231） |
| 10 | `mic_adc.cpp:245` | `adc_digi_start()`（失败打印 L249） |
| 11 | `main.cpp:902` | `g_vad.begin(...)`（阈值 500/300、minVoice 200ms、silence 1200ms） |
| 12 | `main.cpp:913` | `g_uploader.begin(&g_mic, &g_vad, …)`（上传器持有 mic/vad 指针） |

### 1.5.2 主循环 → DMA 读取 → 解析 → 估算 → 重采样 → RingBuffer

| 序 | 位置 | 代码事实 |
|---|---|---|
| 13 | `main.cpp:1158` | `g_mic.poll()`（主循环本体推进 DMA 读取） |
| 14 | `main.cpp:1186` | `g_uploader.run()`（上传器内部**再次**调用 `_mic->poll()`，见 `mic_uploader.cpp:481`） |
| 15 | `mic_adc.cpp:285-289` | `adc_digi_read_bytes(..., MIC_DMA_READ_TIMEOUT_MS)`，`MIC_DMA_READ_TIMEOUT_MS = 0`（`mic_adc.h`）⇒ **非阻塞** |
| 16 | `mic_adc.cpp:300-330` | 错误分支：L312 `ESP_ERR_TIMEOUT`、L316 `ESP_ERR_INVALID_STATE`、L328 `prevRc` 去重判断、overflow 计数 |
| 17 | `mic_adc.cpp:308` | `_statReadOk++`（成功读次数，即 R_read 观测基础） |
| 18 | `mic_adc.cpp:412-426` | TYPE2 逐字节解析：校验 `unit`/`channel`/`rawData ≤ 4095`，非法则计入 `bad_ch`/`bad_sample` |
| 19 | `mic_adc.cpp:428` | `_statSamples++`（**DMA 记录条数**，不是应用消费数） |
| 20 | `mic_adc.cpp:590-592` | 窗口基线（`_rateWinBaseSamples`）在有样本时推进 |
| 21 | `mic_adc.cpp:621`+ | `updateInputRate()`：墙钟 `dtUs` 与样本差 → `fs = samples×1e6/dtUs`；首窗判定 L658-660 |
| 22 | `mic_adc.cpp:936` | 窗口被验收后 `applyInputRate()`（另在 L646 复位初值时调用） |
| 23 | `mic_adc.cpp:948-968` | `step = _fsInEst×65536/16000`，L959-962 双端限幅，L967-968 写 `_stepClamp`/`_stepQ16` |
| 24 | `mic_adc.cpp:970-990` | `_fsInEst > 16000` 时计算一阶低通 `_aaAlpha`（L985），否则 `_aaAlpha = 8192`（L990，直通） |
| 25 | `mic_adc.cpp:476-480` | 抗混叠实际执行点：`if (_aaAlpha < 8192)` 才滤波 |
| 26 | `mic_adc.cpp:508-534` | 线性插值重采样：`_prevIn`（跨块保留，L510/L533）、`_relQ16`（相位，L527 累加 / L531 减 65536）、`while` 循环 L518、插值 L522、输出 `pushPcm(interpolated)` L525 |
| 27 | `mic_adc.cpp:544-573` | `pushPcm()`：增益左移 + 饱和（约 L546-551）、写 `_outRing[_outHead]` L552、`_outHead` 环绕 L553-554、满则 `_outCount` 封顶 L558、**覆盖最旧**`_outTail++` L566-568、`_statPcmOut++` L573 |

### 1.5.3 VAD → TCP 发送（真实路径在 uploader 内部，**不在 main**）

| 序 | 位置 | 代码事实 |
|---|---|---|
| 28 | `mic_uploader.cpp:481` | `_mic->poll()`（上传器自驱 DMA） |
| 29 | `mic_uploader.cpp:483` | `if (!_mic->available()) return;` → `mic_adc.cpp:1150` |
| 30 | `mic_uploader.cpp:495` | `_mic->read(...)` → `mic_adc.cpp:1164-1222`（环形缓冲出队，`_outTail`/`_outCount` L1220-1222） |
| 31 | `mic_uploader.cpp:554` | `_vad->update(...)`（**VAD 唯一被调用的位置**；`main.cpp` 内无 `g_vad.update` 调用） |
| 32 | `mic_uploader.cpp:561` | `_vad->state()` 决定后续分支（IDLE / SPEAK / END） |
| 33 | `mic_uploader.cpp:34-37` | `VAD_PRE_ROLL_MS=250` → `VAD_PRE_ROLL_SAMPLES=4000`，静态数组 `preRollRing[4000]` |
| 34 | `mic_uploader.cpp:45-68` | pre-roll 环形写入（45-46）与按序取回（58-68） |
| 35 | `mic_uploader.cpp:612-684` | SPEAK 起始：先发 pre-roll（L612 段），再追加当前块；`_sessionBytes` 累加 L650 |
| 36 | `mic_uploader.cpp:747` | 日志 `[mic] SEND chunk=%u samples=%u bytes=%u` |
| 37 | `mic_uploader.cpp:771` | 主发送循环中 `_sessionBytes += …` |
| 38 | `mic_uploader.cpp:829-895` | END：发送尾块（`[mic] SEND tail=…` L844），`_sessionBytes += …` L864 |
| 39 | `mic_uploader.cpp:903` | `_sessionBytes` 写入 RPTF 的 `total_size`（4B） |
| 40 | `mic_uploader.cpp:930` | `_waitingForPlayback = true`（会话结束，等 PC 回 PLAY） |
| 41 | `mic_uploader.cpp:406` | `_waitingForPlayback` 期间**直接丢弃**麦克风数据（不写 pre-roll、不发包） |
| 42 | `mic_uploader.cpp:595/678/797/887` | TCP 失败/重连时 `_sessionBytes = 0`（放弃会话，不写 RPTF） |
| 43 | `main.cpp:1149` / `main.cpp:1289` | `g_uploader.notifyPlaybackDone()`（收到 PLAY 后解锁） |
| 44 | `wifi_server.py:590-666` | PC 侧帧解析：RECM 分发（L461/L638）、RPTF 解析 `total`（L650/L666） |
| 45 | `wifi_server.py:879-899` | `pcm_to_wav(...)` 包装 → `voice_pipeline.py:33`，**`sample_rate=16000` 写死** |
| 46 | `wifi_server.py:1080/1237` | 进入 `WAITING_FOR_PLAYBACK`，需 PC 回空 PLAY 解锁（L767/L811） |

**链路完整性结论**：ADC1_CH0 + GPIO1 → legacy `adc_digi`（TYPE2/50 kHz 请求）→ 非阻塞读取 → TYPE2 解析 → 墙钟/样本窗口估算 `fs` → `step` 限幅 → （>16 kHz 时）一阶低通 → 跨块相位连续的线性插值 → 16 kHz int16 PCM → 4096 样本环形缓冲（满则覆盖）→ VAD（250 ms pre-roll）→ TCP RECM 分包 → RPTF 总字节 → PC WAV 封装。**调用链无断点**，所有环节均有代码落点，且与 4B 记录一致。

---

# 第二部分 静态检查（逐项给行号证据）

## 2.1 A 类：ADC / DMA 配置与解析一致性、阻塞、错误分支、统计口径

| 检查项 | 证据 | 结论 |
|---|---|---|
| A1 GPIO1 → ADC1_CH0 | `main.cpp:29` `MIC_GPIO 1`；`mic_adc.cpp:125` `gpio-1`；`mic_adc.cpp:39` 默认 `ADC1_CHANNEL_0` | **通过**（三处一致，无越界通道） |
| A2 DMA 采样配置 | `mic_adc.cpp:223` `sample_freq_hz = MIC_DMA_SAMPLE_HZ`(50000)；`mic_adc.h` 同名常量=50000 | 配置为请求值，**非实测**（见 A6/B 类） |
| A3 配置与 TYPE2 解析一致性 | 配置侧 `mic_adc.cpp:206-222`（`pattern.channel=_chan`、`format=TYPE2`）；解析侧 `mic_adc.cpp:412-426` 按 TYPE2 逐字节验 `unit`/`channel`/`rawData≤4095` | **通过**（解析严格校验通道与量程，非法样本被计数而非静默混入） |
| A4 DMA 读取是否阻塞主循环 | `mic_adc.cpp:285-289` + `MIC_DMA_READ_TIMEOUT_MS = 0`（`mic_adc.h`） | **通过**：超时 0 ms，DMA 无数据立即返回，不阻塞 `loop()` |
| A5 overflow / invalid_state / timeout 分支是否误丢有效数据 | overflow 计数分支 ~`mic_adc.cpp:300-311`；`TIMEOUT` L312-315；`INVALID_STATE` L316-320；`prevRc` 去重 L328 | **通过**：`INVALID_STATE` **不**直接当作失败丢弃（L302 注释明确"既不能一律丢弃，也不能一律当作成功"），且用 `prevRc` 防止每窗口重复计数；`TIMEOUT` 不重置窗口基线（空读不重置，见 B4） |
| A6 统计字段能否区分 R_read 与 DMA 生产速率 | `mic_adc.cpp:1001-1021` `[mic] dma ok=%u timeout=%u inv_state=%u ovf=%u non4=%u bad_ch=%u bad_sample=%u other=%u samples=%u dc=%ld pcm=%u fs_in=%u step=%u`；`samples=_statSamples`（DMA 记录数，L428 累加）；`pcm=_statPcmOut`（重采样后产出，L573 累加） | **部分通过（P2-1）**：`_statSamples` 是"被成功解析的 DMA 记录数"，`_statPcmOut` 是"16 kHz 产出数"，二者之比可近似反映重采样比；但**没有任何字段直接给出"应用层消费速率"**（`read()` 不计数）。`mic_adc.cpp:1031-1032` 注释已明示：`fs_est` 是"观测器给出的 **DMA 读取速率 R_read**（非 ADC 生产速率）"。因此"生产速率"在设备侧**不可直接观测**，只能通过 PC 端收到的字节数/墙钟反推 |
| A7 日志字段实际名称（供 5B 采集用） | `mic_adc.cpp:1074-1095`：`[mic] obs rc got win_s win_us upd drop short full stale qar qms clean trend rng qent qend clp fs_raw fs_est fs_app src` | **记录在案**：注意 `fsNominal/fsEstimated/fsApplied` 是报告口径命名，**实际日志字段为 `fs_raw/fs_est/fs_app`**；`clp` 取值 `none/step_lo/step_hi/fs_lo/fs_hi`（L1064-1073） |

### P2-1 说明（统计口径缺口）

`R_read`（DMA 读取速率）与"应用消费速率"在设备侧均无独立计量：`read()` 出队（`mic_adc.cpp:1164-1222`）不累加任何计数器。5B 若需判断"是否因 RingBuffer 覆盖而丢数据"，仅靠现有日志无法定量，只能通过 `_outCount` 是否长期打满（`available()` L1150、`read()` L1164/L1170 分支）间接推断，或依赖 PC 端总字节数与墙钟对比（§3.2 方法）。这不阻止验证，但**限制诊断精度**。

## 2.2 B 类：输入采样率估算（4B.4 修复复核）

| 检查项 | 证据 | 结论 |
|---|---|---|
| B1 墙钟与样本计数如何算 fs | `mic_adc.cpp:621` `updateInputRate()`；`fs = samples×1e6/dtUs`；窗口基线与样本差在 `mic_adc.cpp:590-592` 推进；`_winMaxGapUs` ~L369-370 记录窗口内最大块间隔 | **符合设计**：以"墙钟 dt × 解析到的样本数"为核心，非按 DMA 调用次数估算 |
| B2 首窗与启动隔离 | 首窗判定 `mic_adc.cpp:658-660`；`MIC_RATE_FIRST_MIN_SAMPLES=256`、`MIC_RATE_FIRST_MIN_US=100000`；启动隔离 `MIC_RATE_QUAR_START_US=100000` | **通过**：启动后首个窗口有最小样本与最小时长双约束，避免用极短窗口得出畸形 fs |
| B3 异常隔离 | `MIC_RATE_QUAR_US=300000`（异常隔离 300 ms）；`qar`/`qms` 字段（L1074-1095） | **通过**：异常后进入隔离，隔离期内窗口不参与更新 |
| B4 空读是否导致 `_rateUpdates` 恒 0 | 空读路径 `mic_adc.cpp:312-315` 只计数不重置窗口；`mic_adc.cpp:352-355`（4B.4 修复）明示"空读不重置窗口进度" | **通过（4B.4 修复在位）**：`ESP_ERR_TIMEOUT` 不再清空窗口累计，避免了"高频空读把 `_rateUpdates` 永久冻结在 0"的 4B 缺陷 |
| B5 样本基线是否可能被空读/超时/不可信窗口错误重置 | 窗口作废仅在显式条件成立时发生：`_winMaxGapUs > 80 ms`（`MIC_RATE_MAX_GAP_US=80000`，判断在 ~L676）、样本低于下限（`MIC_RATE_WIN_MIN_SAMPLES=256`，~L761）、`dt` 过短（`MIC_RATE_MIN_DT_US=1000`） | **通过**：三类作废条件均为"显式且可分项计数"（`drop`/`short` 字段），不存在隐式重置 |
| B6 趋势跟随状态机是否仍符合 4B.4 | `_trendCount` 写入点 L875；`resetRateTrend()` 定义 L601-604，调用点 L617（begin）、L766、L775、L835、L891；阈值 `MIC_RATE_TREND_DEVPCT=200`(2%)、`MIC_RATE_TREND_WINS=3`；死区 `MIC_RATE_STEP_DEADBAND_PCT=150` | **通过**：`_trendCount` 仅在收敛计数路径累加，5 处 `resetRateTrend()` 覆盖启动、窗口作废、趋势反向、收敛复位；死区防止 step 抖动 |
| B7 `_stepQ16` 是否可能停在初值 | 初值 `mic_adc.cpp:44-47`（`_stepQ16 = MIC_DMA_SAMPLE_HZ<<16/16000` 等价折算）；`applyInputRate()` 调用点 L646（复位）与 **L936（每窗口验收后）**；赋值 L968 | **通过**：只要窗口验收成立即刷新；L646 保证复位后 step 回到名义值，不会残留上次的畸形值 |
| B8 是否可能把 DMA 积压的消费速率误当生产速率 | `mic_adc.cpp:1031-1032` 注释明确 `fs_est` = `R_read`（读取速率），**非** ADC 生产速率；backlog 检测 `MIC_RATE_BACKLOG_FULL_STREAK=2`（连续 2 次读满即判积压） | **通过（有明确自我保护）**：连续读满判为积压并作废窗口，避免"追赶式读取"被当作 50 kHz 生产；但**结构性局限**仍在：当积压不表现为"读满"时，`R_read` 与生产速率仍有偏差（P2-2） |
| B9 估算有效范围与限幅 | `MIC_FS_IN_EST_MIN_HZ/MAX_HZ` 与 `MIC_STEP_Q16_MIN/MAX` 的双向一致性由**编译期 static_assert** 强制（`mic_adc.cpp:28-29` 与 `:34-35`）；`step` 限幅 L959-962；`fs` 限幅在窗口验收处（`drop`/`clp=fs_lo/fs_hi` 可诊断） | **通过**：限幅与常量由编译期断言绑定，不存在"常量改了而限幅没跟上"的漂移；`clp` 字段可暴露是否长期顶在限幅边界 |

### P2-2 说明（B 类结构性局限，非缺陷）

`fs_est` 的本质是"DMA 读取速率"，而非"ADC 转换速率"。当 DMA 缓冲始终被及时取空时二者等价；当系统发生短暂阻塞（TCP 发送、日志打印、WiFi 重连）后出现追赶，`fs_est` 会短暂偏高。代码已用 `full_streak`+`_winMaxGapUs`+异常隔离三层防护，但不能在数学上彻底消除。**因此：真实采样率不能只信 `fs_est`，必须用 §3.2 的"字节数 × 墙钟"外部交叉验证。**

## 2.3 C 类：16 kHz 重采样

| 检查项 | 证据 | 结论 |
|---|---|---|
| C1 是否按估算 fs 计算 step | `mic_adc.cpp:948-968`：`step = uint64_t(_fsInEst) × 65536 / MIC_TARGET_SAMPLE_HZ`，L959-962 限幅，L967-968 保存 | **通过**：step 完全由 `_fsInEst` 派生，目标固定 16000 |
| C2 低于 16 kHz 是否上采样 | step < 65536 时 `while` 循环（L518）会为同一输出消耗更少步进，等效重复/插值输出更多样本 | **通过**：上采样路径存在（`_stepQ16` 无下限死区，仅受 `MIC_STEP_Q16_MIN` 保护） |
| C3 线性插值相位是否跨 DMA 块连续 | `_prevIn` 在 L510 读取、L533 写回；`_relQ16` L527 `+= _stepQ16`、L531 `-= 65536`；初始 `mic_adc.h` 成员 `_relQ16`、`_prevIn` 均有初值 | **通过**：块边界保留上一块末样本与残余相位，无"每块重新对齐"导致的周期性咔哒/断续 |
| C4 高于 16 kHz 是否有抗混叠 | `mic_adc.cpp:970-990`：`_fsInEst > 16000` 时计算 `_aaAlpha`，`mic_adc.cpp:476-480` 在重采样前执行一阶 IIR；`_aaAlpha=8192` 表示直通（L480/L990） | **通过**：降采样（50 kHz→16 kHz，需抑 8 kHz 以上）有一阶低通；注意为**一阶**，滚降仅 6 dB/oct，对 8–25 kHz 抑制有限（P3-2，非缺陷） |
| C5 输出 PCM 是否真 16 kHz 而非仅 Header 标记 | 设备侧：`MIC_TARGET_SAMPLE_HZ=16000`（`mic_adc.h`）为 `step` 分母唯一来源（L959），`_statPcmOut` 统计的是**重采样后**样本（L573 位于 `pushPcm`，即插值输出后）；PC 侧：`voice_pipeline.py:33` `sample_rate=16000` 为**纯 Header 写入**，不参与任何数据变换 | **通过（设备侧）/ 高危口径（PC 侧）**：设备确实按 16 kHz 速率产出；但 PC 的 16000 是"声明"而非"测量"，WAV 头**不能**作为采样率证据（P1-3） |

## 2.4 D 类：RingBuffer / VAD / TCP / WAV 字节账

| 检查项 | 证据 | 结论 |
|---|---|---|
| D1 RingBuffer 是否覆盖旧数据 | `mic_adc.cpp:544-573`：`_outRing[_outHead]` 写入（L552）、`_outHead` 环绕（L553-554）、`_outCount` 封顶 `MIC_OUT_RING_SAMPLES`(4096)（L558）、满则 `_outTail++`（L566-568） | **通过（覆盖策略明确）**：满时丢**最旧**、保留最新，符合"实时语音优先"取舍；4096 样本 = 256 ms 缓冲。**代价**：覆盖发生时无计数器（计入 P2-1） |
| D2 VAD pre-roll 是否完整 | `mic_uploader.cpp:34-37`（250 ms → 4000 样本静态数组）；写入 L45-46；取回 L58-68；SPEAK 起始发送 L612-684 | **通过**：pre-roll 满 4000 才判可用（L58），发送时按 `start` 顺序绕环取，覆盖"开口前 250 ms" |
| D3 SPEAK→END 尾块是否完整发送 | `mic_uploader.cpp:829-895`，尾块日志 L844，`_sessionBytes += ` L864 | **通过**：END 时把剩余 pending 数据作为 tail 发出，再发 RPTF |
| D4 `_waitingForPlayback` 是否致麦克风数据持续丢弃 | `mic_uploader.cpp:406`（丢弃分支）、L930（置位）、`main.cpp:1149/1289` + `mic_uploader.cpp` `notifyPlaybackDone` 解锁；PC 侧必须回空 PLAY（`wifi_server.py:767/811`） | **通过（有意设计，但存在死锁面）**：等待播报期间设计上丢弃麦克风（防回声），若 PC 不回 PLAY，则**永久丢弃**且无超时兜底（P2-3） |
| D5 TCP 断连/尾包失败是否致 WAV 缺失 | `mic_uploader.cpp:595/678/797/887` 在失败路径 `_sessionBytes = 0` 且不写 RPTF；PC 侧 `wifi_server.py:650-666` 只有收到 RPTF 才得到 `total` | **通过（行为一致）**：断连会话不写 RPTF ⇒ PC 侧该会话不产出 WAV，属**显式放弃**而非"产出残缺 WAV"；5B 判定时必须区分"无 WAV"与"WAV 缺字节" |
| D6 三方字节数是否具可核对关系 | ESP32：`_sessionBytes` 累加于 L650/771/864，用于 RPTF `total`（L903）；单包 ≤ 4096 B（`wifi_server.py:58-59`、`mic_uploader.cpp:27-30` 注释 3200 B/chunk）；PC：`total`（`wifi_server.py:666`）→ `pcm_to_wav` 写 frames（`voice_pipeline.py:33`） | **通过**：`WAV data 字节 = RPTF total = Σ(RECM chunk bytes)`，三者可逐字节核对；`nframes = total/2`（mono/int16），时长 = `total/2/16000` |

### P2-3 说明（`_waitingForPlayback` 无超时）

设计意图正确（避免播报期间把 TTS 声音录回去），但设备侧未见"等待超时自动解锁"。5B 验证若 PC 端脚本异常（未回 PLAY），现场表现为"录音只录到一句就停"，容易被误判为麦克风/ADC 故障。**验证方案必须显式检查 PC 侧 PLAY 回应日志**（§3.4 用例 T6）。

## 2.5 问题分级汇总（P0–P3）

### P0（阻止验证的致命缺陷）——0 项

未发现会导致"验证不可执行"或"必然得出错误结论"的代码级缺陷：链路无断点，4B.4 修复在位，DMA 非阻塞，错误分支不误丢有效数据，重采样按估算 fs 且相位连续。

### P1（阻止/显著威胁验证，须在 5B 前消解）——3 项

| 编号 | 问题 | 行号/证据 | 后果 | 消解方式 |
|---|---|---|---|---|
| **P1-1** | `platformio.ini` 仍为 `flash_mode = qio`（`platformio.ini:19`），而真机必须 DIO | `platformio.ini:19` vs `OP4B_1_DMA_HARDWARE_TEST_REPORT.md` §2.2（`--flash-mode qio` 会把 bootloader byte2 `0x02`→`0x00`，导致 ROM 阶段 QIO 加载失败、看门狗复位循环） | 若用 `pio run -t upload` 直接烧录 → **设备复位循环**，验证无法开始 | 严禁 `pio upload`；必须用 §4 的显式 `esptool … --flash-mode dio` 四地址命令，并回读 `0x0` 校验 `e9 03 02 4f` |
| **P1-2** | 当前构建产物 `firmware.bin` 922208 B / `cf7eacb3…` **未经真机验证**，与历史已验证镜像 919600 B / `1276b45a…` 不同 | §1.4 | 若沿用旧哈希做验收，等于用"未验证的二进制"冒充"已验证" | 5B 重新构建 → 记录新 SHA256 与大小 → 再烧录；验收以本次新哈希为准 |
| **P1-3** | PC 端 WAV 采样率是**写死的 16000**，不是测量值 | `voice_pipeline.py:33` `pcm_to_wav(pcm_bytes, sample_rate=16000, …)`；`wave.setframerate(16000)`（同函数内 L30 相对位置）；`wifi_server.py:879-899` 直接调用 | 用"WAV 头 = 16000"或"Whisper 能识别"来证明"真实采样率 16000"是**循环论证**，必然误判 PASS | 采用 §3.2 外部交叉验证：`真实输出速率 = RPTF total ÷ 2 ÷ 墙钟录音时长`，要求落在 16000±3% |

### P2（影响可信度/诊断能力）——4 项

| 编号 | 问题 | 行号/证据 |
|---|---|---|
| P2-1 | 无应用消费速率计数器；RingBuffer 覆盖次数不可观测 | `mic_adc.cpp:1164-1222` 无累加；`mic_adc.cpp:566` 覆盖分支无计数 |
| P2-2 | `fs_est` 语义为 DMA 读取速率而非 ADC 生产速率，追赶/积压时存在偏差（已有三层防护） | `mic_adc.cpp:1031-1032` 注释；`MIC_RATE_BACKLOG_FULL_STREAK=2` |
| P2-3 | `_waitingForPlayback` 无超时兜底，PC 不回 PLAY 则永久丢弃麦克风数据 | `mic_uploader.cpp:406/930`；`wifi_server.py:767/811` |
| P2-4 | VAD 计时基于 `millis()`，与样本计数解耦；若 `update()` 调用周期被 TCP 阻塞拉长，`silenceMs=1200` 的实际样本数会漂移 | `energy_vad.cpp:105-108`（RMS/窗口）、`energy_vad.cpp:180-272`（状态机，SPEAK→END 依赖连续 `silenceMs`）；调用周期由 `mic_uploader.cpp:554` 决定 |

### P3（整洁/遗留）——2 项

| 编号 | 问题 | 行号/证据 |
|---|---|---|
| P3-1 | `_statPcmOut = _statPcmOut;` 自赋值（no-op 残留），疑似调试遗留 | `mic_adc.cpp:1023` |
| P3-2 | 抗混叠为一阶 IIR（6 dB/oct），对 8 kHz 以上混叠抑制有限；另 `main.cpp:2` 仍 include 遗留的 `driver/i2s.h`（本工程不走 I2S，core 2.0.17 下可编译，属无害残留） | `mic_adc.cpp:970-990`、`476-480`；`main.cpp:2` |

---

# 第三部分 最小化硬件验证方案（无仪器、可重复、短时少量）

## 3.0 约束与三级证据定义

- 不使用示波器、万用表、信号发生器，不新增硬件采购；
- 复用现有 ESP32-S3（N16R8）+ PC + Python 服务（`wifi_server.py`）+ 已生成 WAV；
- 单次录音 ≤ 5 s，每用例重复 3 次（3 次全通过才算通过）；
- **三级证据严格区分，不得混用**：

| 等级 | 含义 | 本轮/历史状态 |
|---|---|---|
| **L1 源码静态检查通过** | 代码路径存在、参数自洽、无逻辑断点（本报告第二部分） | 已完成，结论见 §2 |
| **L2 软件离线验证通过** | 在 PC 端用合成/仿真数据验证重采样/封装/字节账（4B 系列 host_sim 已完成） | 已完成（4B.4–4B.8），**不等价于真机** |
| **L3 真实硬件验证通过** | 真机 + 真麦克风 + PC 服务端到端跑通，且有量化指标 | **本轮未执行，待 5B** |

> 任何"L3 通过"的结论必须由 §3.2 的量化指标支撑；"Whisper 识别出文字"单独**不足以**证明 L3（见 P1-3）。

## 3.1 通用采集前置（每个用例都做）

1. 烧录按 §4 清单执行，回读四地址校验通过后才上电运行；
2. 串口日志以 `[mic] dma`、`[mic] obs`、`[mic] SEND`、`[mic] RPTF` 四类为采集口径，落到单一日志文件；
3. PC 侧记录：每次会话的 RPTF `total`、RECM 包数、WAV 时长、WAV data 字节数；
4. 每用例记录：**墙钟录音时长**（从首次 SPEAK 包到 tail 包，PC 侧时间戳差）。

## 3.2 核心量化方法（贯穿所有用例，消解 P1-3）

```
真实输出速率 (samples/s) = (RPTF total 字节 ÷ 2) ÷ 墙钟录音时长(s)
通过标准: 16000 × (1 ± 3%) 即 15520 ~ 16480 samples/s
一致性: |RPTF total − Σ RECM bytes| == 0（逐字节相等）
内部自洽: fs_app 与 fs_est 偏差 ≤ 2%；采样期间 clp == none
```

说明：`fs_est`/`fs_app` 只作**内部自洽**判据（设备自报），`真实输出速率` 才是外部判据（字节 ÷ 墙钟）。二者必须同时满足，缺一不可。

## 3.3 用例 T1：设备启动稳定性

| 项 | 内容 |
|---|---|
| 目的 | 确认无复位循环、初始化全链成功 |
| 操作 | 按 §4 烧录后上电，静置 60 s，不录音 |
| 采集字段 | `[mic] adc_digi_initialize/controller_configure/start` 三行无 `failed`；`[mic] dma ok` 计数持续增长；`ovf` 不持续增长；`inv_state` 不持续增长 |
| 通过标准 | 60 s 内无重启（`rst:`/`boot:` 首行只出现 1 次）；`dma ok` 单调递增且 ≥ 100/s；`ovf` 增量 = 0 或仅首秒偶发 |
| 证据级别 | L3 |
| 对应问题 | 验证 P1-1 已正确消解 |

## 3.4 用例 T2：ADC DMA 持续运行

| 项 | 内容 |
|---|---|
| 目的 | 确认 DMA 长时不中断、不积压 |
| 操作 | 上电后静音环境运行 120 s，中途不做语音 |
| 采集字段 | `[mic] dma`：`ok/timeout/inv_state/ovf/non4/bad_ch/bad_sample/other/samples/pcm`；`[mic] obs`：`full`(读满连续次数)、`stale`(无数据毫秒)、`upd` |
| 通过标准 | `non4=0`、`bad_ch=0`、`bad_sample=0`（解析零错误）；`stale` 不持续 > 100 ms；`full` 不连续 ≥ 2；`ovf` 增量 ≤ 1/120 s |
| 证据级别 | L3 |
| 对应问题 | A4/A5、P2-2 |

## 3.5 用例 T3：输入采样率估算稳定性

| 项 | 内容 |
|---|---|
| 目的 | 确认估算器收敛且不长期顶限幅 |
| 操作 | 上电后连续运行 120 s（含 2 次 5 s 语音），全程采集 `[mic] obs` |
| 采集字段 | `fs_raw / fs_est / fs_app / src(nom|est) / upd / win_s / win_us / drop / short / clean / trend / rng / qent / qend / clp` |
| 通过标准 | ① 启动 10 s 内 `src` 由 `nom` 转 `est`；② 稳定期 `fs_est` 波动范围 ≤ ±2%（同设备同环境）；③ `clp == none` 占稳定期 ≥ 95% 采样；④ `upd` 持续增长（证明自适应生效，非冻结）；⑤ `drop+short` 占比 ≤ 5% |
| 证据级别 | L3 |
| 对应问题 | B1–B9，尤其 B4（`upd` 冻结）、B7（`step` 停初值） |

> 若 `src` 长期停在 `nom` 或 `upd` 不增长 → 直接判定该用例失败，不得进入 T5。

## 3.6 用例 T4：PCM 输出速率接近 16000 samples/s

| 项 | 内容 |
|---|---|
| 目的 | 用外部量测证明真实输出速率（**核心用例**） |
| 操作 | 朗读「你好，今天怎么样」5 s（提前起读、延后收尾），重复 3 次 |
| 采集字段 | PC 侧：RPTF `total`、RECM 包数、墙钟录音时长、WAV data 字节；设备侧：`fs_app`、`_statPcmOut` 增量、`clp` |
| 通过标准 | ① `total ÷ 2 ÷ 时长` ∈ [15520, 16480]；② `total == Σ RECM bytes`；③ `WAV data 字节 == total`；④ 3 次测量极差 ≤ 300 samples/s；⑤ `clp == none` |
| 证据级别 | L3 |
| 对应问题 | **P1-3**、C1/C5、D6 |

## 3.7 用例 T5：WAV Header 与真实 PCM 一致性

| 项 | 内容 |
|---|---|
| 目的 | 区分"Header 声明"与"数据事实" |
| 操作 | 取 T4 生成的 WAV，用 `pc/analyze_wav.py`（`sha256 bd44558c…`，只读运行，不修改脚本）分析 |
| 采集字段 | `nchannels / sampwidth / framerate / nframes`；`nframes × 2 == data 字节`；实测时长 vs 声明时长 |
| 通过标准 | `nchannels=1`、`sampwidth=2`、`framerate=16000`（声明值）；**且** `nframes == total/2`；**且** `声明时长 == 墙钟时长 ± 3%`。三项同时成立才通过；仅 Header 正确不算通过 |
| 证据级别 | L3 |
| 对应问题 | P1-3、C5 |

## 3.8 用例 T6：真实语音「你好，今天怎么样」完整性

| 项 | 内容 |
|---|---|
| 目的 | 确认 pre-roll + SPEAK→END 尾块完整，无截断、无静音头和尾巴缺失 |
| 操作 | 正常语速朗读该句，说完后保持静音 1.5 s（> `silenceMs=1200`）触发 END |
| 采集字段 | 设备：`[mic] SEND` 首包/尾包时间戳、`VAD state`、`_sessionBytes`；PC：RECM 包数、`wifi_server.py` 的 PLAY 回应日志（消解 P2-3） |
| 通过标准 | ① 首包包含 pre-roll（首个约 250 ms 有声，无"吃字"）；② 尾包在停止说话后 1.2–1.8 s 内到达；③ 会话内 RECM 包数 × 3200 B 与 `total` 差额 < 1 包；④ PC 收到了 PLAY 回应（证明未卡在 `_waitingForPlayback`） |
| 证据级别 | L3 |
| 对应问题 | D2/D3/D4、P2-3 |

## 3.9 用例 T7：Whisper 识别完整语句

| 项 | 内容 |
|---|---|
| 目的 | 端到端可用性（**辅助判据，不可单独作为通过依据**） |
| 操作 | 对 T4/T6 的 WAV 调用 `transcribe`（`voice_pipeline.py`） |
| 采集字段 | 识别文本、字符错误率（人工对比）、识别耗时 |
| 通过标准 | 3 次中 ≥ 2 次识别出「你好，今天怎么样」语义完整（允许标点/同音差异） |
| 证据级别 | L3（**辅助**） |
| 说明 | 若 T4/T5 的真实速率不达标而 T7 通过，**必须判 T4/T5 失败**——Whisper 对 ±10% 速率偏差不敏感，不能反证采样率正确 |

## 3.10 用例-问题覆盖矩阵

| 用例 | 覆盖 A 类 | 覆盖 B 类 | 覆盖 C 类 | 覆盖 D 类 | 消解问题 |
|---|---|---|---|---|---|
| T1 | A1–A3 | — | — | — | P1-1 |
| T2 | A4–A6 | B8 | — | D1 | P2-2 |
| T3 | A6 | B1–B9 | — | — | B4/B7 |
| T4 | — | — | C1/C2/C4/C5 | D6 | **P1-3** |
| T5 | — | — | C5 | D6 | P1-3 |
| T6 | — | — | C3 | D2/D3/D4 | P2-3 |
| T7 | — | — | — | — | 端到端 |

## 3.11 5B 执行前必须落实的 4 条前置条件

1. **P1-1 消解**：烧录只用 §4 的显式 `esptool … --flash-mode dio` 命令，禁止 `pio run -t upload`；烧后回读 `0x0` 必须为 `e9 03 02 4f`。
2. **P1-2 消解**：重新构建并记录 `firmware.bin`（预期 ≠ `cf7eacb3…`）的 SHA256 与大小，作为本次验收锚点。
3. **P1-3 消解**：T4/T5 必须执行"字节 ÷ 墙钟"外部量测，禁止用 WAV 头或 Whisper 结果作为采样率证据。
4. **P2-3 监控**：每会话必须确认 PC 侧 PLAY 回应存在，否则该会话数据作废（不算失败，但不可计入通过）。

---

# 第四部分 烧录前安全检查清单（仅制定，本轮未执行任何一项）

## 4.1 构建环境

| 检查项 | 要求 | 依据 |
|---|---|---|
| 构建工具链 | PlatformIO + `framework-arduinoespressif32@3.20017.241212`（Arduino-ESP32 2.0.17 / IDF 4.4） | `platformio.ini:12`；`~/.platformio/packages/framework-arduinoespressif32@3.20017...` 已存在。**不得升级 core**，否则 `driver/adc.h` legacy `adc_digi_*` 与 `driver/i2s.h` 可能消失，导致 `mic_adc.cpp`/`main.cpp` 编译失败 |
| 环境选择 | `esp32-s3-n16r8-wifi`（`FIRMWARE_MODE_WIFI`） | `platformio.ini` env 段 |
| 源码基线 | 构建前 `sha256sum mic_adc.cpp mic_adc.h` 必须等于 `1890d457…ba6a` / `dc2b3671…e59d` | 本报告 §1.1 |
| 构建后记录 | `firmware.bin` 大小 + SHA256 写入 5B 报告 | P1-2 |

## 4.2 目标芯片与分区

| 检查项 | 要求 |
|---|---|
| 芯片 | ESP32-S3，N16R8（16 MB Flash / 8 MB OPI PSRAM） |
| 分区表 | `partitions = default_16MB.csv`（`platformio.ini:22`），**不得修改分区表内容** |
| PSRAM | `board_build.arduino.memory_type = qio_opi`（仅影响 PSRAM 配置，不影响 bootloader flash mode，需注意勿混淆） |

## 4.3 bootloader flash 模式（最高优先，P1-1）

| 检查项 | 要求 |
|---|---|
| 必须 | `--flash-mode dio` |
| 禁止 | `--flash-mode qio`（会把 bootloader byte2 由 `0x02` 改写为 `0x00` → ROM 阶段 QIO 加载失败 → 看门狗复位循环，OP-4B.2/4B.3 已真机证实） |
| 禁止 | `pio run -t upload`（会按 `platformio.ini:19` 的 qio 烧录） |
| 烧前校验 | `xxd -l 4 bootloader.bin` 必须为 `e9 03 02 4f`（byte2=`0x02`）；当前产物已符合 |
| 烧后校验 | 回读 `0x0` 前 4 字节必须为 `e9 03 02 4f`；回读 `0x10000` 应为 `e9 05 02 4f`（byte2=`0x02`=DIO，byte1 为段数） |

## 4.4 烧录地址与镜像清单（四地址，与 OP4B_1 §3.1 一致）

```
esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after no_reset \
  write_flash --flash-mode dio --flash-freq 80m --flash-size 16MB \
  0x0     firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/bootloader.bin \
  0x8000  firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/partitions.bin \
  0xE000  ~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin \
  0x10000 firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/firmware.bin
```

| 地址 | 镜像 | 本次只读实测 |
|---|---|---|
| `0x0` | bootloader.bin | 15104 B，头 `e9 03 02 4f`（DIO） |
| `0x8000` | partitions.bin | 3072 B，头 `aa 50 01 02` |
| `0xE000` | boot_app0.bin | 框架内置，与 OP-4B.0 口径一致 |
| `0x10000` | firmware.bin | 922208 B，`cf7eacb3…`，头 `e9 05 02 4f` |

## 4.5 NVS 与分区保留

| 检查项 | 要求 |
|---|---|
| NVS 区 | `0x9000–0xE000` **不得写入**。四地址清单不含该区间，天然安全 |
| otadata | `0xE000–0xFFFF` 为 otadata，属预期写入（非 NVS） |
| 命令禁区 | 严禁 `erase_flash`、`--erase-all`、`erase_region` |
| 校验方式 | 烧录输出中 `eras` 命中应仅 4 段扇区级擦除（bootloader/partition/otadata/app0），无全片擦除 |

## 4.6 设备配置与网络参数保留

| 检查项 | 要求 |
|---|---|
| 配置存储 | `device_config.cpp`（`sha256 270a6974…`，未修改）负责设备配置读写，存于 NVS；不烧 NVS ⇒ 配置**保持原值** |
| WiFi 参数 | 若上次已配网，本次烧录后应保持；**5B 首启需先确认能连上既有 WiFi**，未连上不得改烧 NVS 分区，只能通过现有配置入口重新配网 |
| 反向验证 | 烧录后检查配置值（服务器 IP/端口/设备名）与烧录前一致；若丢失，说明误触 NVS，立即停止并排查 |

## 4.7 失败恢复路径

| 场景 | 恢复动作 |
|---|---|
| 烧录中断（USB 掉线） | 重新进入下载模式（BOOT+RESET）后重跑同一四地址命令，无需擦除 |
| 烧后复位循环 | 立即用**已验证镜像**（919600 B / `1276b45a…`）按同一命令以 `--flash-mode dio` 回退 |
| 无法进入下载模式 | 按住 BOOT 再 RESET，保持 BOOT 至 `esptool` 显示 `Connecting...` 成功 |
| 误改 NVS 导致配置丢失 | 停止烧录，通过配置入口重新配网（**禁止**通过写 NVS 镜像恢复） |

## 4.8 启动后确认无复位循环

| 检查项 | 方法 | 通过标准 |
|---|---|---|
| 无重启 | 串口日志首行 `rst:`/`boot:` 在 60 s 内只出现 1 次 | 只 1 次 |
| 正常引导 | 看到应用启动日志与 WiFi 连接成功 | 均出现 |
| DMA 起来 | `[mic] dma ok=` 持续递增 | 单调递增 |
| bootloader 未被改写 | 回读 `0x0` = `e9 03 02 4f` | 一致 |

## 4.9 明令禁止项（红线）

1. **禁止擦整片 Flash**（`erase_flash` / `--erase-all`）；
2. **禁止覆盖/写入 NVS 区**（`0x9000–0xE000`）；
3. **禁止修改分区表**（`default_16MB.csv` 内容与 `0x8000` 镜像均不得改动）；
4. **禁止使用 qio 模式烧录**；
5. **禁止升级 Arduino-ESP32 core**（会破坏 legacy ADC/I2S 头文件依赖）；
6. **禁止烧录未经本机验证的第三方镜像**（含他人提供的 `firmware.bin`）。

---

# 第五部分 结论

## 5.1 判定

**判定：LIMITED（有条件放行）**

- 无 P0；
- 存在 3 项 P1（P1-1 烧录模式流程风险、P1-2 当前镜像未经真机验证、P1-3 WAV 头采样率为写死值导致验证口径风险），因此不满足"无阻止验证的 P0/P1"的 PASS 定义；
- 三项 P1 均可在 5B 执行前通过 §3.11 的 4 条前置条件消解，**不构成 BLOCKED**。

## 5.2 是否建议进入 OP-4D.5B

**建议进入 OP-4D.5B**，前提是逐条落实：

1. 烧录仅用 §4.4 显式 `--flash-mode dio` 命令（P1-1）；
2. 重新构建并记录新镜像哈希与大小（P1-2）；
3. 采样率验收使用"字节 ÷ 墙钟"外部量测，禁止 WAV 头/Whisper 反证（P1-3）；
4. 每会话确认 PC 侧 PLAY 回应（P2-3）。

## 5.3 本报告的证据边界

- 全部 A/B/C/D 结论均为 **L1 源码静态检查** 结论，基于 `mic_adc.cpp=1890d457…`、`mic_adc.h=dc2b3671…`、HEAD=`25afd3bb…` 的确定基线；
- 4B 系列的 L2 软件离线验证结论可复用，但**不能替代** L3；
- 本报告**不包含任何 L3 真实硬件验证结果**，5B 才能产生；
- 本轮未编译：当前构建产物（`cf7eacb3…`）来自既有构建目录，其与当前源码的对应关系以 mtime 一致性（均 2026-11-24 17:08）为间接佐证，**不作为编译通过的证据**。

---

## 附录 A 本次审计动作清单（证明只读）

| 动作 | 次数 | 是否写入 |
|---|---|---|
| `sha256sum` / `stat` / `xxd -l 4` | 多次 | 否（只读） |
| `grep` / `sed -n` / `ls` | 多次 | 否（只读） |
| `git status` / `git diff --stat` / `git rev-parse HEAD` | 只读查询 | 否 |
| 编译 / 仿真 / 烧录 / 擦除 / 复位 / 开串口 / 连设备 / NVS 读写 | **0 次** | — |
| Git 写操作（add/commit/stash/checkout） | **0 次** | — |
| 源码/配置/历史报告/脚本/仿真资产修改 | **0 次** | — |
| 本报告写入 | 1 次 | 仅 `OP-4D.5A_RELEASE_READINESS_REPORT.md` |

## 附录 B 证据行号索引（快速定位）

| 主题 | 位置 |
|---|---|
| GPIO→通道映射 | `main.cpp:29`、`main.cpp:893-894`、`mic_adc.cpp:39`、`mic_adc.cpp:125` |
| DMA 初始化/配置/启动 | `mic_adc.cpp:190`、`206-227`、`245` |
| 非阻塞读取 | `mic_adc.cpp:285-289` + `mic_adc.h`（`MIC_DMA_READ_TIMEOUT_MS=0`） |
| 错误分支 | `mic_adc.cpp:300-330`（`312`/`316`/`328`）、`mic_adc.cpp:352-355` |
| TYPE2 解析 | `mic_adc.cpp:412-426`、`428` |
| 采样率估算 | `mic_adc.cpp:590-592`、`621`+、`646`、`936`、`1031-1032` |
| 趋势/复位 | `mic_adc.cpp:601-604`、`617`、`766`、`775`、`835`、`875`、`891` |
| step 计算与限幅 | `mic_adc.cpp:948-968`（`959-962`、`967-968`） |
| 抗混叠 | `mic_adc.cpp:970-990`、`476-480` |
| 重采样 | `mic_adc.cpp:508-534`（`510`/`518`/`522`/`527`/`531`/`533`） |
| RingBuffer | `mic_adc.cpp:544-573`（`552-558`、`566-568`、`573`）、`1150`、`1164-1222`、`1231-1239` |
| DMA 统计日志 | `mic_adc.cpp:1001-1021`、`1074-1095`、`1139` |
| 主循环 | `main.cpp:1158`、`main.cpp:1186`、`main.cpp:1149`、`main.cpp:1289` |
| 上传链 | `mic_uploader.cpp:481`、`483`、`495`、`554`、`561` |
| pre-roll | `mic_uploader.cpp:34-37`、`45-68`、`612-684` |
| 尾块/RPTF | `mic_uploader.cpp:829-895`、`844`、`864`、`903`、`930` |
| 丢弃/失败 | `mic_uploader.cpp:406`、`595`、`678`、`797`、`887` |
| PC 协议/WAV | `wifi_server.py:461`、`468`、`590-666`、`650`、`879-899`、`1080`、`1237`；`voice_pipeline.py:33`、`35-44` |
| 烧录（历史已验证） | `OP4B_1_DMA_HARDWARE_TEST_REPORT.md` §2.1–§3.3 |
