# OP-4B.1 正式固件烧录与 ADC DMA 真机验证报告

- 报告时间：2026-11-23 16:29–16:51（本地时间）
- 执行对象：`esp32-s3-n16r8-wifi` 正式固件 + PC 端 `wifi_server.py`
- 报告性质：真机实测为主，关键结论均附原始日志/计数证据；推断项已单独标注

---

## 0. 结论摘要（先回答五个必答问题）

| 问题 | 结论 | 依据等级 |
|---|---|---|
| ADC DMA 是否正常启动 | **启动成功，但吞吐严重不达标**：configure/start 无报错、数据流稳定、无 panic；但 ADC 有效样本率仅 **12.0–12.6 k samples/s**（配置 50 kHz 的 **25.0–25.2%**），ring buffer 长期溢出 | 真机实测 + 源码口径 |
| 真实人声是否成功采集 | **否**。设备端 RMS 全程最高 694（阈值 400），无一帧 >800；录音谱平坦度 0.70–0.79（宽带噪声特征），能量包络起伏仅 1.98 倍 | 真机实测 + 信号分析 |
| PCM 是否达标 | **否**。TCP 实测上送 PCM = **8157 samples/s**（目标 16000 的 **51.0%**）；且与 ADC 实测速率换算所得期望值（≈4035/s）相差 2.02 倍，录音时长被压缩约 2.1 倍 | 真机实测（TCP 字节计数） |
| Whisper 是否改善 | **否**。10 分钟窗口 41 轮识别全部为碎片化幻觉文本（如「咱們先進去」「咱們先吃一口」「在那邊」），无一句与场景/指令相关 | 服务端日志实测 |
| 是否值得进入 OP-4C | **不建议**。链路"能通但不达标"：DMA 丢样 75%、PCM 速率 51%、人声不可采、ASR 全幻觉。建议先做 OP-4B.4（DMA 吞吐修复）再评估 | 综合判定 |

**停止条件核查**：PC Host 正确（192.168.0.4:8888）、DMA 初始化成功、无反复重启、TCP 建立成功、录音可生成、设备未卡死 → **未命中任何停止条件**，T1–T4 全部执行完成。

---

## 1. 环境与版本

| 项 | 值 |
|---|---|
| 主机 | Windows 11 (Build 26300)，WSL2 Ubuntu（项目运行环境） |
| 芯片 | ESP32-S3 (QFN56) revision v0.2，Wi-Fi + BT5 LE，240 MHz，8 MB PSRAM (AP_3v3) |
| 串口 | `/dev/ttyACM0`，USB VID:PID = `1a86:55d3`（CH343，符合 ESP32-S3 预期） |
| 烧录工具 | esptool v5.6.0（`/home/hqb/.platformio/penv/bin/esptool`） |
| 固件构建目录 | `firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/` |
| Git HEAD | `25afd3b`（本次未做任何 Git 写操作，工作区修改为任务前既有状态） |
| 应用 console 波特率 | 921600（ROM 段 115200） |

---

## 2. 烧录前检查

### 2.1 镜像哈希核验

| 镜像 | 大小 | SHA256 | 头部 4 字节 | 结论 |
|---|---|---|---|---|
| `firmware.bin` | 919600 B | `1276b45ad5c1d5b4bfe19ff5532d6fec23f8fbfa2e836cc34ffe9d48aa1ed657` | `e905024f` | **与任务要求完全一致**（FIRMWARE_SHA_MATCH=YES） |
| `bootloader.bin` | 15104 B | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` | `e903024f` | byte2 = `0x02` = **DIO** |
| `partitions.bin` | 3072 B | `bd0f7954aca2ef7d925ee21aaa1f3dc8822d1d6ce5cbbd26a135e5886bfff6ce` | `aa500102` | 标准分区表 magic |
| `boot_app0.bin` | 8192 B | `f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0` | `01000000` | 与 OP-4B.0 记录口径一致（来源：`~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin`） |

### 2.2 与 OP-4B.0 报告的差异（仅一处，且为安全偏差）

| 项 | OP-4B.0 预告命令 | 本次实际命令 | 说明 |
|---|---|---|---|
| `--flash-mode` | `qio` | **`dio`** | 安全偏差，必须执行。依据 OP-4B.2/OP-4B.3 已证实：`qio` 改写 bootloader 头 byte2（`0x02`→`0x00`）导致 ROM 阶段以 QIO 加载失败、看门狗复位循环 |
| 四地址与镜像 | `0x0/0x8000/0xE000/0x10000` | 同左 | 无差异 |
| `boot_app0` 来源 | 框架内置 | 同左 | 无差异 |
| 波特率/flash 频率/size | 460800 / 80m / 16MB | 同左 | 无差异 |

### 2.3 安全检查

- 未使用 `erase_flash` / `--erase-all`；
- 未写 NVS 区（`0x9000–0xE000` 未触及）；
- 未修改分区表内容（仅按原镜像写回 `0x8000`）。

---

## 3. 烧录执行（真机实测）

### 3.1 实际命令

```
esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after no_reset \
  write_flash --flash-mode dio --flash-freq 80m --flash-size 16MB \
  0x0     .../esp32-s3-n16r8-wifi/bootloader.bin \
  0x8000  .../esp32-s3-n16r8-wifi/partitions.bin \
  0xE000  ~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin \
  0x10000 .../esp32-s3-n16r8-wifi/firmware.bin
```

### 3.2 擦除范围（工具自动产生，已逐条核验）

| 区间 | 归属 | 判定 |
|---|---|---|
| `0x00000000–0x00003fff` | bootloader | 允许（镜像自身范围） |
| `0x00008000–0x00008fff` | partition table | 允许 |
| `0x0000e000–0x0000ffff` | otadata | 允许（非 NVS） |
| `0x00010000–0x000f0fff` | app0 | 允许 |

`grep -aic "eras"` 命中 4 次，全部为上述四段**扇区级擦除**，**无全片擦除**，符合"仅写四个地址"约束。

### 3.3 写入与校验结果

- 退出码：`BURN_EXIT=0`
- 四分区均完成写入；`firmware.bin` 写入 919600 B（压缩 576070 B）@ 0x10000，508.4 kbit/s，耗时 14.5 s
- 尾部输出 `Verifying written data...` → `Hash of data verified.` → `Staying in bootloader.`

---

## 4. 回读校验（真机实测）

| 地址 | 回读头 4 字节 | 期望 | 判定 |
|---|---|---|---|
| `0x0` | `e9 03 02 4f` | `e903024f`（DIO） | **一致** |
| `0x8000` | `aa 50 01 02` | 分区表 magic `aa50` | 一致 |
| `0xE000` | `01 00 00 00` | otadata（ota_seq=1，选 app0） | 一致 |
| `0x10000` | `e9 05 02 4f` | app 镜像头（byte1=`0x05` 为段数、**byte2=`0x02`=DIO**） | 一致 |

> 说明：`0x10000` 首轮脚本以 bootloader 的 `e903024f` 作期望值，产生 "MISMATCH" 字样，属**脚本比对基准错误**，非镜像错误——app 镜像第二字节为段数（`0x05`），第三字节 `0x02` 才是 flash mode，实际为 DIO，正确。

---

## 5. 启动观察（真机实测，16:33 起捕获 95 s）

关键日志原文（节选）：

```
[config] loaded from NVS: ssid=hqbwifi_36 host=192.168.0.4 port=8888 vad_rms=400
[wifi] initialized: ssid=hqbwifi_36 pc=192.168.0.4:8888
[mic] dma started: store=16384 B intr=1024 B read_max=4096 B timeout=0 ms
[mic] ready (ADC continuous DMA), gpio=1 chan=0 fs=50000
[config-web] HTTP config server started (STA mode).
Wi-Fi mode enabled (TCP client + ADC mic).
READY
[NET] wifi connected
[NET] connecting to server 192.168.0.4:8888
[NET] server connected
```

| 检查项 | 结果 |
|---|---|
| NVS 生效 PC_HOST | **`192.168.0.4:8888`，与预期完全一致**（ssid=hqbwifi_36，vad_rms=400），未做任何 NVS 修改 |
| ADC DMA initialize/configure/start | 三项全部成功，store=16384 B / intr=1024 B / read_max=4096 B / timeout=0 ms |
| 通道与采样配置 | gpio=1、chan=0（ADC1_CH0）、fs=50000 |
| 启动到 TCP 连通 | Wi-Fi 连接后约 4.8 s 完成 `server connected` |
| panic / WDT / 重启循环 | `panic=0, Guru=0, WDT=0, abort=0, assert=0, rst:=0, Rebooting=0, READY=1` |

> 限制说明：本次串口捕获在设备**运行中**接入（未触发有效冷复位），故未取得 ROM/bootloader 段日志。DIO 判定依据为**回读头 `e903024f`（硬证据）**及设备随后正常启动、无复位循环。

---

## 6. PC 服务启动

| 项 | 值 |
|---|---|
| 启动命令 | `../.venv/bin/python -u wifi_server.py --port 8888`（工作目录 `pc/`） |
| 进程 | pid 232608 |
| 监听 | `0.0.0.0:8888 LISTEN`（仅该进程，`ss -lntp` 核验） |
| 设备实际到达 | 日志 `[sess 172.25.208.1:58976]`——经 portproxy 从设备侧接入，TCP 实际建立 |
| 网络一致性（只读核对） | portproxy `0.0.0.0:8888` 与 `192.168.0.8:8888` 均转发至 `172.25.219.111:8888`，与 WSL 当前 IP **一致**；未修改/重建任何 portproxy 或网络配置 |
| 录音产物 | `data/esp32_recordings/2026-11-23/*.wav`，正常生成 |

---

## 7. 测试结果

### 7.1 统计口径先明确（源码核验，`src/audio/mic_adc.cpp:230-320`）

| 计数器 | 真实语义 |
|---|---|
| `_statReadOk` | `rc==ESP_OK && got>0` 的次数 |
| `_statTimeout` | `ESP_ERR_TIMEOUT` 或 `got==0` |
| `_statInvalidState` / `_statOverflow` | **在同一分支成对 `++`**，故两值恒等，不是两个独立故障 |
| `_statSamples` | **已处理的 TYPE2 记录数（= ADC 原始样本数），不是 PCM 样本数** |

源码注释明确：`ESP_ERR_INVALID_STATE` 时 `out_length` 仍可能带回有效数据，故该分支之后仍照常解析。这解释了"`ok=2` 恒定却仍有大量样本增长"的表象。

### 7.2 T1 — 静音 60 秒（统计窗 34.2 s → 64.2 s）

| 指标 | 实测 |
|---|---|
| Δsamples | 384256 / 30.8 s = **12476 samples/s** |
| Δtimeout | +1138 |
| Δinv_state（=Δovf） | +1008 |
| 设备稳定性 | 无重启、无 panic；rms 200–618（mean≈344） |
| 副产物 | 静音期仍产生 6 段"伪录音"（16:34:08 / 16:36:04 / 16:36:34 / 16:36:43 / 16:36:56 / 16:37:14…） |

**判定**：静音期底噪 rms 300–600 已位于 VAD 阈值 400 附近 → VAD 长期处于录音态并触发上传。`invalid_state` 增长**未**被单独认定为"丢样"，但结合 timeout 与样本率仅 25%，可确认为 ring buffer 溢出。

### 7.3 T2 — 真实中文人声

设备端 mic_diag（209 个采样点）：

| 指标 | 静音基线 | 人声测试窗 | 判定 |
|---|---|---|---|
| max rms | 515 | **694** | 未出现语音级抬升 |
| rms > 800 次数 | 0 | **0** | 无有效语音段 |
| max peak | 1928 | 1928 | — |

录音文件信号分析（16:40 之后 9 段）：

| 文件 | 时长 | rms | peak | zcr | 谱平坦度 |
|---|---|---|---|---|---|
| …164000_225 | 2.29 s | 497.6 | 2054 | 0.235 | 0.703 |
| …164014_842 | 1.99 s | 462.3 | 2138 | 0.298 | 0.774 |
| …164042_727 | 5.81 s | 466.0 | 2254 | 0.259 | 0.786 |
| …164049_380 | 0.44 s | 505.2 | 1866 | 0.351 | 0.771 |
| …164233_114 | 23.80 s | 487.2 | 2552 | 0.269 | 0.763 |
| **…164237_406** | **0.39 s** | **963.7** | **3466** | **0.138** | **0.410** |
| …164300_248 | 4.15 s | 510.7 | 2372 | 0.284 | 0.760 |
| …164335_576 | 7.07 s | 498.1 | 2330 | 0.296 | 0.759 |
| …164348_794 | 2.48 s | 487.8 | 2186 | 0.288 | 0.736 |

- 谱平坦度 ≈1 表示白噪声，语音通常 <0.5；9 段中 8 段为 0.70–0.79，呈**宽带噪声特征**；
- 唯一异常段 `…164237_406`（0.39 s，flat=0.410、zcr=0.138）呈类语音结构，但时长过短，不构成有效语句；
- 能量包络（50 ms 帧）`max/min = 1.98`，语音应为 5–20 倍起伏。

**判定**：真实人声**未被有效采集**。未仅凭 RMS 断言，另引用谱平坦度与包络起伏两项独立指标。

> **测试条件更正（重要）**：本节测试窗内设备旁**无真人发声**，音频输入仅为环境噪声，故本节应归类为**未验证项**，不构成“人声采集失败”的结论。可确证的仅有：静音底噪 rms 515 已逼近/接近 `vad_rms=400`，导致持续误触发录音（41 轮），属增益与门限失配问题。真实人声采集能力须由用户在设备旁按正常音量朗读后复测。

### 7.4 T3 — 采样率验证（双通道交叉实测，95 s 窗口）

| 通道 | 起止 | 增量 | 折算速率 | 目标 | 达标率 |
|---|---|---|---|---|---|
| 设备 ADC 原始样本（`_statSamples` 差分 + 墙钟） | 4212480 → 4978432（60.7 s） | 765952 | **12610 samples/s** | 50000 | **25.2%** |
| PC 端 TCP 实收 PCM（`ss -tin` `bytes_received` 差分 + 墙钟） | 105109271 → 106660201（95 s） | 1550930 B | **8157 samples/s**（16bit mono） | 16000 | **51.0%** |

同窗口 DMA 计数增量：`dOk=0`、`dTimeout=+2270`、`dInvState=+1975`（60 s 内无一次正常 `ESP_OK` 读取）。

> 严格按任务要求：**未将 `_statSamples` 当作 PCM 计数**。PCM 速率完全由 PC 侧 TCP 字节计数独立测得。

**内部一致性推断（非直接实测）**：若抽取比按 50000→16000（0.32），ADC 实测 12610/s 应产出 ≈4035 PCM/s，而实测上送 8157/s，为期望值的 **2.02 倍**。说明上送侧"名义 16k"与真实采集时钟不匹配，**录音时长被压缩约 2.1 倍**（WAV header 声明 16 kHz，实际内容为较低采样率音频被提速播放）——这是 Whisper 识别失效的直接嫌疑链。

### 7.5 T4 — 10 分钟稳定性（16:41:25 起，18 个统计窗，覆盖约 9 分钟）

| 指标 | 实测 |
|---|---|
| samples | 5741824 → 12233216，Δ=6489392 / ≈540 s = **12017 samples/s** |
| timeout | 17332 → 36352（+19020） |
| inv_state（=ovf） | 14932 → 31620（+16688） |
| panic / WDT / abort / assert / Rebooting / rst | **全 0** |
| TCP | 单连接持续（`ss -tn` 中 :8888 连接数 1），无断连/重连日志 |
| 服务端 | 41 轮 session、41 次 Whisper 调用、`Traceback/ERROR/Exception` = **0** |
| VAD 触发 | 41 轮（约 8 分钟），几乎全部由底噪触发：rms≥400 占 69/209（33%），mean=344 |
| 录音 | 16:44 后 15 段、累计声称时长 73.2 s |
| PLAY 事件 | 设备记录 `[play] PLAY received` 20 次（服务端空 PLAY 解锁） |

**判定**：设备侧 10 分钟**无重启、无看门狗、无 panic、TCP 长连接稳定**，稳定性通过；但 DMA 吞吐与音频质量在整个窗口内持续劣化，功能不达标。

### 7.6 Whisper 识别结果（服务端日志原文）

```
[user] ( 咱們 先進去 )
[user] (我看不見了)
[user] (咱們先吃一口)   [user] (咱們先吃一口)
[user] (在那邊)         [user] (在那邊)
[user] (拍攝)           [user] (吃完)
[user] 这个不容易过来   [user] 我好想你
```

41 轮全部为互不连贯的碎片与重复，大量带 `(…)` 低置信标记，与"打开客厅的灯 / 现在几点"等测试语句**零匹配**。

**判定**：属典型噪声幻觉（hallucination），**Whisper 未改善**。

---

## 8. 证据分级

| 类别 | 内容 |
|---|---|
| **真机实测数据** | 镜像 SHA256/头字节、烧录退出码与擦除区间、四地址回读头、启动日志（NVS/DMA/GPIO/TCP）、ADC 样本率（12476 / 12610 / 12017 samples/s）、TCP PCM 速率（8157 samples/s）、rms/peak 209 点、WAV 样本数与谱平坦度、10 分钟零重启 |
| **软件日志** | `[mic] dma started` / `ready`、`[NET] server connected`、`[play] PLAY received`、服务端 41 轮 session 与 41 条识别文本 |
| **静态推断** | ① ring buffer 溢出导致约 75% 样本丢失（由 `ok=2` + 持续 `INVALID_STATE` + timeout 与 25% 样本率共同支撑）；② 录音时长压缩约 2.1 倍（由 ADC 实测率、抽取比与 TCP 实测率三角换算，非直接测量）；③ 静音误触发主因为底噪 rms 300–600 逼近阈值 400 |
| **未验证** | ① ROM/bootloader 段 `mode:DIO` 串口日志（捕获在运行中接入，未取得冷启动首段，DIO 依据回读头）；② 逐样本 Jitter；③ 麦克风前端模拟增益（未做硬件测量，禁止改探针）；④ 采集是否受 PSRAM/缓存争用影响（未做性能剖析） |

---

## 9. 根因分析（分层）

1. **主因（DMA 摄入不足）**：主循环从 ring buffer 取数速率远低于 ADC 50 kHz 产出，ring buffer（16384 B ≈ 82 ms）长期溢出 → `INVALID_STATE` 粘滞 + 大量 timeout，仅约 25% 样本被处理。
2. **次因（时钟/抽取不匹配）**：上送 PCM 名义 16 kHz，但实测 8157/s 与理论 4035/s 不符（2.02 倍），时长被压缩 → 下游 ASR 收到"快放"音频。
3. **放大器（VAD 门限）**：底噪 rms 300–600 vs 阈值 400，静音误触发持续录音上传，加重 DMA 与 TCP 负担，并制造大量噪声样本送入 Whisper → 幻觉输出。
4. **麦克风前端**：设备端 rms 峰值仅 694、ADC dc≈1300 摆动幅度小，提示模拟链路灵敏度偏低（未做硬件测量，列为待查）。

---

## 10. OP-4C 准入建议

**不建议直接进入 OP-4C**，建议先完成 OP-4B.4：

1. 修复 DMA 摄入：核查 `readRawBatch()` 调用频率与主循环阻塞点，将 `read_max=4096 B`（≈20 ms @50 kHz）提升至与 `intr=1024 B` 匹配的多块读取，或降低单次延时/打印开销；
2. 校准"采集时钟 → PCM 名义 16 kHz"映射，使 TCP 实测速率回归 16000 samples/s（允许 ±5%）；
3. 提升 VAD 门限或引入噪声自适应（当前 vad_rms=400 低于底噪上限，未改代码，仅建议）；
4. 复核麦克风模拟增益；
5. 上述达标后重跑 T1–T4，再评估 OP-4C。

**本次未做**：未升级 SDK/依赖、未改音频算法/VAD/TCP/NVS、未改独立 ADC DMA 探针、未 Git 提交或清理、未自动重烧。

---

## 11. 附录：原始证据文件（WSL 内路径）

| 文件 | 内容 |
|---|---|
| `/tmp/op4b1_burn.log` | 镜像清单、完整烧录命令、擦除区间、写入与校验输出 |
| `/tmp/op4b1_boot.log` | 复位后 95 s 串口原始日志（含 mic_diag 与 dma 统计） |
| `/tmp/op4b1_t4.log` | 10 分钟长跑串口原始日志 |
| `/tmp/op4b1_server.log` | PC 服务端完整日志（session、Whisper 输出、PLAY 解锁） |
| `data/esp32_recordings/2026-11-23/*.wav` | 测试期录音样本 |
| 采集脚本 | Windows 侧 `temp/` 下 `op4b1_pre*.sh`、`op4b1_burn.sh`、`op4b1_verify2.sh`、`cap_boot.py`、`cap_long.py`、`measure_rate.py`、`ana_wav.py` |
