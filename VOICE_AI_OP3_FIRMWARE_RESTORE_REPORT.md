# VOICE_AI OP-3 正式语音固件恢复与 ADC DMA 集成准备报告

- 生成日期：2026-11-23
- 工程：/home/hqb/projects/esp32-voice-ai（正式）、/home/hqb/projects/esp32-adc-dma-probe（探针）
- 固件环境：esp32-s3-n16r8-wifi　串口：/dev/ttyACM0　USB 桥：CH343(1a86:55d3, S/N 5C93049290)
- 本阶段性质：恢复正式固件 + 只读分析。**未修改任何源码、参数、NVS、Wi-Fi 配置，未移植 DMA。**

---

## 1. 烧录前 Git 与源码状态

| 项目 | 结果 |
|---|---|
| Git HEAD | `25afd3b` |
| 未提交文件数 | 41（全部位于 firmware/esp32 之外） |
| `firmware/esp32` 目录改动 | 无（`git status --porcelain firmware/esp32` 为空） |
| 源码是否被本次操作修改 | 否（构建烧录后复核：HEAD 仍 25afd3b，未提交数仍 41，firmware/esp32 仍无改动） |

**构建配置**：`platform = espressif32`、`board = esp32-s3-n16r8`、`board_build.flash_mode = qio`、`board_build.partitions = default_16MB.csv`、`build_flags` 含 `-DFIRMWARE_MODE_WIFI` 等；实际编译出 flash 模式为 `dio`（与实机 `mode:DIO` 一致，见第 5 节）。

**ADC 采集方式（正式工程现状）**：`adc1_get_raw()` 轮询，无 DMA、无硬件连续采样。实现位于 `src/audio/mic_adc.cpp`。

**音频处理链路完整性核对（全部存在）**：

| 环节 | 位置 | 状态 |
|---|---|---|
| ADC 轮询采集 | mic_adc.cpp `readRawBatch()` | 存在 |
| DC 去除 | `_dcState += (raw-_dcState) >> 8`，再 `raw - _dcState` | 存在 |
| 低通滤波 | 一阶 IIR，`alpha = MIC_LP_ALPHA_FIXED = 6554`（/8192 ≈ 0.8） | 存在 |
| 重采样 | 相位累加器 `phaseStep = 20971`（≈0.32，50 kHz→16 kHz，纯抽取无插值） | 存在 |
| 软件增益 | `_lpState << MIC_GAIN_SHIFT(=1)` | 存在 |
| RingBuffer | `_outRing[MIC_OUT_RING_SAMPLES=4096]`，满则丢最旧 | 存在 |
| VAD | `src/vad/energy_vad.cpp`（EnergyVad，主链路调用 `_vad->update()`） | 存在 |
| TCP 音频发送 | `src/audio/mic_uploader.cpp` → `_wifi->write()`（含 10B/8B 头部协议） | 存在 |

**配置来源核对**：

- `src/config/` + `src/secrets.h` → `secrets.local.h`
- 编译期默认值：`WIFI_SSID="hqbwifi_36"`、`PC_HOST="192.168.0.3"`、`PC_PORT=8888`
- 运行期覆盖：`device_config.h` 通过 NVS 命名空间 `voice_ai` 读取 ssid/password/pc_host/pc_port/vad_rms/vad_min/vad_sil，读取失败才回落编译默认值
- 采集脚：`MIC_GPIO = 1` → `_chan = ADC1_CHANNEL_0`（S3 上 ADC1_CH0 = GPIO1）

**构建产物一致性**：烧录前 `firmware.bin` 时间戳为 2026-09-29 08:02，而 `secrets.local.h` 等生成头更新更晚 → **产物与源码不一致**，按任务要求重新构建后烧录。

---

## 2. Flash 写入范围与 NVS 保留判断

**实际上传命令（实测提取，非推断）**：

```
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 460800 \
  --before default_reset --after hard_reset write_flash -z \
  --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0000  bootloader.bin     (15104 B)
  0x8000  partitions.bin     (3072 B)
  0xE000  boot_app0.bin      (8192 B)
  0x10000 firmware.bin       (916992 B)
```

**写入/擦除区域与分区表对照**（分区表 `default_16MB.csv`）：

| 分区 | 偏移 | 大小 | 本次是否被写/擦 |
|---|---|---|---|
| bootloader | 0x0000 | ~0x3B00 | **写入**（扇区 0x0-0x3FFF） |
| partition table | 0x8000 | 0xC00 | **写入**（扇区 0x8000-0x8FFF） |
| **nvs** | **0x9000** | **20K** | **未写入、未擦除 → 完整保留** |
| otadata | 0xE000 | 8K | **被 boot_app0.bin 覆盖**（OTA 选择状态重置） |
| app0 | 0x10000 | 6400K | 写入（0x10000 起 916992 B） |
| app1 | 0x650000 | 6400K | 未触及 |
| spiffs | 0xC90000 | 3456K | 未触及 |
| coredump | 0xFF0000 | 64K | 未触及 |

**结论**：

1. 无 `erase_flash`、无 `--erase-all`，仅 `write_flash -z`（压缩写入，按镜像所在扇区擦除）。
2. NVS（0x9000-0xDFFF）不在任何镜像范围内 → **NVS 与其中 Wi-Fi 口令、pc_host/pc_port、VAD 参数均保留**。
3. 分区表与板上现有（探针固件烧录）分区表逐项一致（nvs/otadata/app0/app1/spiffs/coredump 偏移与大小相同）→ 重写不产生布局变化。
4. **须披露的范围外延**：写入包含 bootloader(0x0) 与 otadata(0xE000)，严格意义上超出"仅 APP 分区"。这是 Arduino 框架 `pio run -t upload` 的标准行为（与已批准的 OP-3 命令一致），副作用仅为 OTA 启动选择状态复位（引导回落 app0），**不涉及 NVS/用户数据/Wi-Fi 配置**。
5. NVS 保留的**实证**：设备启动后连接 `192.168.0.4:8888`，而编译默认值为 `192.168.0.3` → 生效的是 NVS 中的 `pc_host`，证明 NVS 内容未被破坏。

---

## 3. 正式固件构建结果

```
cd /home/hqb/projects/esp32-voice-ai/firmware/esp32
pio run -e esp32-s3-n16r8-wifi
```

| 项目 | 结果 |
|---|---|
| 状态 | SUCCESS（5.13 s） |
| firmware.bin | 916992 B |
| Flash 占用 | 14.0% |
| RAM 占用 | 25.0% |
| 生成时间 | 2026-11-23 07:59 |
| MD5 | 77f1b0da864b0247a8fa99e40c9e7c19 |

---

## 4. 实际烧录命令与结果

```
pio run -e esp32-s3-n16r8-wifi -t upload --upload-port /dev/ttyACM0
```

- 前置：WSL 侧出现设备节点（Windows 侧 CH343 经 usbipd attach 后 WSL 内核加载 cdc_acm 生成 `/dev/ttyACM0`，此前该节点缺失，已恢复挂载）
- 结果：`SUCCESS`，17.89 s；`Wrote 916992 bytes (573988 compressed) at 0x00010000 in 13.1 s (≈559.2 kbit/s)`；`Hash of data verified.`；`Hard resetting via RTS pin...`
- 未执行任何擦除命令。

---

## 5. 串口启动日志摘要（921600 8N1）

> 注：固件 `SERIAL_BAUD = 921600`（main.cpp:107），以 115200 读取会得到乱码，首次读取即因此失败，改波特率后正常。

```
ESP-ROM:esp32s3-20210327
Build:Mar 27 2021
rst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)
SPIWP:0xee
mode:DIO, clock div:1
load:0x3fce3808,len:0x4bc / load:0x403c9700,.../ entry 0x403c98d0
[206][I][esp32-hal-psram.c:96] psramInit(): PSRAM enabled

ESP32-S3 WAV AUDIO PLAYER
Sample Rate: 16000 Hz
Bits: 16
Channels: Mono input
I2S initialized.

[NET] wifi connecting to hqbwifi_36
[NET] wifi connected
[NET] IP: 192.168.0.3
[NET] RSSI: -39 dBm
[MDNS] begin("esp32-voice-ai") returned: true
[MDNS] addService(tcp/tcp,8888) returned: true
[MDNS] hostname=esp32-voice-ai.local
[MDNS] localIP=192.168.0.3
[NET] connecting to server 192.168.0.4:8888
[NET] server connected
[NET] server disconnected
[NET] reconnect in 3s
...（此后每 3 秒重连一次，均 connected 后立即 disconnected，持续稳定，无崩溃）

[mic_diag] rms=61 peak=472 dc=1305 thresh=400 endThresh=240 state=0
[vad] candidate start rms=445 threshold=400
[mic_diag] rms=587 peak=2258 dc=1289 thresh=400 endThresh=240 state=0
```

**判定**：

- 正式固件启动成功，banner 正确（WAV AUDIO PLAYER，16 kHz/16 bit）。
- 仅一次 `rst:0x1 POWERON`，**无 panic、无看门狗复位、无反复重启**。
- PSRAM 使能，I2S 初始化成功，mic 采集与 VAD 正常运行（能输出 mic_diag 与 VAD candidate）。
- `mode:DIO` 与 PIO 实际烧录模式一致（platformio.ini 写 qio，但构建出的镜像为 dio；实机以 dio 运行正常）。

---

## 6. Wi-Fi、PC Host、TCP 连接结果

| 检查项 | 结果 |
|---|---|
| Wi-Fi SSID | hqbwifi_36，连接成功，RSSI -39 dBm（强） |
| 设备 IP | 192.168.0.3 |
| mDNS | esp32-voice-ai.local，_tcp 服务 8888 注册成功 |
| 设备使用的 PC Host:Port | **192.168.0.4:8888**（来自 NVS，非编译默认 192.168.0.3） |
| TCP 握手 | Windows 侧观测到 `192.168.0.4:8888 Established`（PID 6672），即三次握手**成功** |
| 连接持续性 | 握手完成后立即被对端关闭，设备每 3 s 重连，循环稳定 |
| 语音会话流程 | **未建立**（被 PC 端阻断，非固件问题） |

**失败位置与根因（只读核查结论）**：

1. Windows 8888 的监听进程为 `svchost`（PID 6672），属服务 **IP Helper / iphlpsvc**，并非 wifi_server。
2. `netsh interface portproxy show v4tov4` 存在两条残留代理：
   `0.0.0.0:8888 → 172.25.219.111:8888`、`192.168.0.8:8888 → 172.25.219.111:8888`
3. WSL 当前 IP 确为 `172.25.219.111` → **转发目标地址正确**，代理链路本身无误。
4. 但 WSL 内 `ss -ltnp | grep 8888` 无任何监听，`pgrep wifi_server` 无进程 → **后端服务未运行**，portproxy 收到连接后无处转发，立即关闭 → 设备端表现为 connected 后立刻 disconnected。

按要求：**未修改任何网络配置、未修改 portproxy、未擅自启动服务**，仅记录并停止。

---

## 7. 正式工程当前 ADC 采集实现

文件：`src/audio/mic_adc.cpp`（352 行）、`mic_adc.h`

**初始化**（`MicAdc::begin(int gpio)`）：
- 通道校验 1..10，`_chan = gpio - 1`；`MIC_GPIO=1` → `ADC1_CHANNEL_0`
- `adc1_config_width(ADC_WIDTH_BIT_12)`
- `adc1_config_channel_atten(_chan, ADC_ATTEN_DB_12)`（11 dB 档，满量程约 3.1 V）

**采集节拍**（`poll()`）：
- `micros()` 节流，`MIC_POLL_US = 2000`（2 ms 一次）
- 每次调用 `readRawBatch()` 读 **100 个** `adc1_get_raw()`

**单样本处理链**（在 `readRawBatch()` 内逐样本执行）：

```
raw(0..4095) → 限幅 0..4095
  → _dcState += (raw - _dcState) >> 8            （DC 跟踪，时间常数 ≈ 256 样本）
  → centered = raw - _dcState                     （去 DC，int16 限幅）
  → _lpState = (centered*alpha + _lpState*(8192-alpha)) >> 13,  alpha=6554  （一阶低通，≈0.8）
  → _phaseAcc += 20971; 溢出 0x10000 时抽取一次   （50k→16k 相位抽取，无插值）
  → amplified = _lpState << 1                     （增益 ×2，限幅）
  → 写入 4096 样本环形缓冲（满则 _outTail 前移丢最旧）
```

**任务模型**：**单线程主 loop**。`grep xTaskCreate` 无命中，`g_mic.poll()` 出现在 `loop()`（1158 行附近）与 `checkPlaybackInterrupt()`（播放打断检测）中，`mic_uploader` 的 VAD 更新与 TCP 写也在同一 loop 上下文完成。

**结构性隐患（只描述，本阶段不修改）**：

1. **采样依赖软件时序**：名义 50 kHz 要求 100 次 `adc1_get_raw` 在 2 ms 内稳定完成。而 loop 中还存在 `_wifi->write()`、I2S 播放 `i2s_write(portMAX_DELAY)`、LCD 刷新、`Serial.printf` 日志等阻塞点 → 采样间隔抖动/丢样，时间轴被拉伸，而重采样相位仍按"50 kHz 名义"计算 → **输出音频时间轴失真与节拍漂移**，直接影响 ASR 与端点检测。
2. **低通截止偏低**：一阶 IIR、alpha=0.8 在 50 kHz 域对应截止约 **1.6 kHz**，而 16 kHz 采样可承载 8 kHz 带宽 → 2 kHz 以上（语音清辅音/齿音所在）被大幅衰减。这是识别率偏低的高概率主因之一（留待后续优化阶段）。
3. **纯相位抽取**：0.32 比例直接抽点，抗混叠仅靠上述 1.6 kHz 低通（对 16 kHz 目标属过强，但存在混叠风险与能量损失并存的结构性矛盾）。
4. **无溢出/异常可见性**：`adc1_get_raw` 返回负值仅作 0 处理，无丢样计数、无 DMA 溢出概念，问题不可观测。

---

## 8. 探针工程（已实测 DMA）与正式工程的关键差异

探针实现文件：`src/main.cpp`（99 KB，单文件），使用 **旧版 adc_digi_\* 连续采样驱动**。

| 维度 | 正式工程（voice-ai） | 探针（adc-dma-probe） |
|---|---|---|
| 驱动 | `adc1_get_raw()` 单次轮询 | `adc_digi_initialize` / `adc_digi_controller_configure` / `adc_digi_start` / `adc_digi_read_bytes` / `adc_digi_stop` / `adc_digi_deinitialize` |
| 采样节拍来源 | 软件 `micros()` 节流 2 ms | 硬件定时连续采样 |
| 采样率 | 名义 50000 Hz，目标 16000 Hz（软件重采样） | `FS_HZ = 15625`（探针实测 0 误差点），不降采样 |
| 数据格式 | `int` 直读 12 bit | `ADC_DIGI_OUTPUT_FORMAT_TYPE2`：每样本 32 bit，`data=v&0xFFF`、`channel=(v>>13)&0xF`、`unit=(v>>17)&1` |
| 通道/单元 | `MIC_GPIO=1` → CH0，ADC1 | `PROBE_ADC_CH=0`（=GPIO1，与正式工程同脚），`pattern.unit=0`（SDK 二进制按硬件单元索引解释，`ADC_UNIT_1` 枚举与该 libdriver 不一致） |
| 位宽/衰减 | 12 bit / `ADC_ATTEN_DB_12` | 12 bit / `ADC_ATTEN_DB_12`（一致） |
| 缓冲 | 自管 `int16 _outRing[4096]`（约 256 ms@16k） | `xRingbuffer` 16 KB（`RING_BYTES`），`INTR_BYTES=1024`（每中断 256 样本），`CHUNK=4096` |
| 读取方式 | 处理链内联，无阻塞 | `adc_digi_read_bytes(buf, 4096, &got, 100 ms)` 阻塞式整块读 |
| 异常处理 | 无 | `0x107 TIMEOUT` 计数；`0x103 ESP_ERR_INVALID_STATE` 视为 overflow_flag 粘滞、**数据仍有效继续解析**；`got%4!=0` 计入 bad_len 且不按 TYPE2 解析 |
| 生命周期管理 | 无（一次 begin 后常在） | Phase Gate：`initialize/configure` 仅一次，`start/stop` 走 `dma_start_safe/dma_stop_safe` 闸门，失败置 `dma_unknown=1` 拒绝后续采样；停止态有 drain 排空（上限 32768 B/300 ms） |
| 任务模型 | 主 loop 单线程 | 主 loop 单步状态机（`phase_run_step` 每次 loop 一次 read） |

**结论**：两者数据物理来源相同（ADC1_CH0/GPIO1、12 bit、11 dB），差异集中在"取样可靠性"与"状态管理"，这正是 DMA 集成要补的部分；音频后处理算法在正式工程侧，探针侧没有。

---

## 9. 下一阶段最小改动 DMA 集成方案（仅方案，未实施）

**方案 A（推荐）— 保持 `MicAdc` 公开接口不变，只替换内部取样源**

公开接口 `begin/poll/available/read/clear` 全部保留，`mic_uploader`、`energy_vad`、`wifi_client`、协议层零改动。

1. `begin(gpio)`：
   - 保留 `adc1_config_width(12bit)` 与 `adc1_config_channel_atten(ADC_ATTEN_DB_12)`
   - 追加 `adc_digi_initialize`（`max_store_buf_size=16384`、`conv_num_each_intr=1024`、`adc1_chan_mask = 1<<chan`、`adc2_chan_mask=0`）**只调用一次**
   - 追加 `adc_digi_controller_configure`：`pattern{atten=ADC_ATTEN_DB_12, channel=chan, unit=0, bit_width=12}`、`sample_freq_hz=50000`、`conv_mode=ADC_CONV_SINGLE_UNIT_1`、`format=ADC_DIGI_OUTPUT_FORMAT_TYPE2`、`conv_limit_en=false`
   - `adc_digi_start()`；均记录 rc，失败即回退到现状轮询路径（保证可运行性）
2. `poll()`：改为"最多一次非阻塞取值"语义
   - `adc_digi_read_bytes(buf, 4096, &got, 0 或 ≤5 ms)`
   - 解析 TYPE2 → 取 `data & 0xFFF`，逐样本调用新增私有 `processSample(int raw)`
   - `rc==ESP_ERR_INVALID_STATE` 时照常解析（数据有效）；`rc==ESP_ERR_TIMEOUT` 只计数；`got%4!=0` 丢弃
   - 移除 `micros()` 节流（采样率由硬件保证），节流仅用于限制单次处理样本量
3. 处理链重构（等价搬移，算法零改动）：
   - 把 `readRawBatch()` 中循环体整体抽成 `processSample(int raw)`：DC 跟踪 → 去 DC → 低通 → `phaseStep=20971` 相位抽取 → `<<1` → 环形写入
   - `phaseStep` **保持 20971 不变**（因硬件取样率仍取 50000，与现有重采样比严格对齐）
4. 兼容点：
   - `checkPlaybackInterrupt()` 中的 `g_mic.poll()` 自动跟随新实现（同一入口），无需改调用点
   - 播放期间 I2S 与 ADC DMA 并行，需实测溢出计数
5. 可观测性（建议同时加，不改音频参数）：
   - 计数 `read_ok / timeout / invalid_state / non_mult4 / overflow`，沿用现有 `[mic_diag]` 行输出，便于与探针口径对照

**风险清单**：

| 风险 | 说明 | 缓解 |
|---|---|---|
| 旧版驱动 API 弃用 | `adc_digi_*` 属 legacy，Arduino-ESP32 2.0.17/IDF 4.4.7 可用；升级 SDK 会失效 | 集成前锁定 SDK 版本；长期可迁 `adc_continuous_*`（需重写） |
| `pattern.unit` 语义错位 | 头文件 `ADC_UNIT_1=1` 与预编译 libdriver 按单元索引解释不一致（探针已用 `unit=0` 验证通过） | 沿用 `unit=0`，并在代码注释标注 SDK 依赖 |
| DMA 与 I2S/Wi-Fi 争用 | 播放时两路 DMA 并行，可能丢样 | 用溢出/超时计数实测；必要时把 `INTR_BYTES` 降到 512 |
| 采样率改 15625 的诱惑 | 探针的 15625 是 0 误差点，但会破坏 `phaseStep=20971`（需改为 ≈67109） | 集成阶段固定 50000，不动重采样比 |
| `adc1_get_raw` 混用 | DMA 启动后不可再与单次读混用 | 集成后彻底移除 `adc1_get_raw` 调用 |
| 内存 | 16 KB ring 落内部 RAM | 现有 RAM 占用 25%，余量充足；`MALLOC_CAP_INTERNAL` 实测可用 |

**方案 B（不推荐）**：独立采样 FreeRTOS 任务 + 队列/环形互斥。改动面涉及线程安全、`MicAdc` 全部状态与 `mic_uploader` 时序假设，回归成本远大于方案 A。

---

## 10. 未解决问题与风险

1. **阻塞：PC 端服务未运行（当前唯一阻断点）**
   wifi_server 未启动，Windows 8888 由 iphlpsvc 经 portproxy 转发至 WSL 172.25.219.111，WSL 内无监听 → 设备 TCP 连上即断。需授权后在 WSL 启动 `pc/wifi_server.py --port 8888` 才能验证语音会话全链路。**未擅自启动。**
2. **PC Host 双源不一致（隐患）**
   编译默认 `PC_HOST="192.168.0.3"`，实际 PC IP 为 `192.168.0.4`，当前仅靠 NVS 生效。一旦 NVS 被擦除（如未来 erase_flash），设备将回落到 `.3` 而失联。建议后续在授权下统一，本阶段未改动。
3. **麦克风电平偏低待基线**
   `mic_diag` 观测 rms 60-590、峰值 472-2510（满量程 32767），DC 偏置约 1289-1316（≈1.05 V）。VAD 阈值 400 处于噪声之上，但整体电平偏低，需后续真实音频基线测试判定增益/偏置合理性。
4. **采样时序抖动未量化**
   本阶段未对"主 loop 阻塞导致的丢样"做计量（无计数埋点），需 DMA 版集成后用同一 `[mic_diag]` 口径对照。
5. **低通截止与语音带宽的矛盾未处理**
   1.6 kHz 一阶低通对 16 kHz 目标明显过窄，属下一阶段音频优化项，本阶段按禁令未调整。
6. **未验证语音会话全链路**
   因 PC 服务缺失，ASR→LLM→TTS 回放未跑通，属环境阻塞而非固件缺陷。

---

## 11. 本阶段结论

- 正式固件已构建（2026-11-23 07:59，916992 B）并成功烧录，烧录范围明确：bootloader(0x0)、partition(0x8000)、boot_app0/otadata(0xE000)、app0(0x10000)；**NVS(0x9000) 未被写入、未被擦除，且由 NVS 生效的 pc_host 实证**；无任何擦除操作。
- 设备启动正常、无 panic、无重启；Wi-Fi 连接 `hqbwifi_36`（RSSI -39 dBm），IP 192.168.0.3，mDNS 注册成功，麦克风与 VAD 工作正常。
- TCP 客户端侧完全正常（握手成功），断连原因定位在 PC 侧服务未运行 + portproxy 转发无后端，属环境问题，未擅自处置。
- 已完成正式工程 ADC 实现剖析、与探针 DMA 实现的逐项差异对比，并给出最小改动的 DMA 集成方案（方案 A）。

**按停止条件：本阶段到此为止，等待审核。未开始 ADC DMA 移植，未修改源码/参数/NVS/网络配置。**
