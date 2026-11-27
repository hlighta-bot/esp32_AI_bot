# OP-4B.3 Bootloader DIO 最小恢复实验报告

- 实验时间：2026-11-23 15:54:29 ~ 16:00（WSL2 Ubuntu）
- 目标设备：ESP32-S3（CH343 USB-UART，`/dev/ttyACM0`，1a86:55d3，序列号 5C93049290）
- 工作目录：`/home/hqb/projects/esp32-voice-ai`
- 报告路径：`/home/hqb/projects/esp32-voice-ai/OP4B_3_BOOTLOADER_DIO_RECOVERY_REPORT.md`

---

## 0. 核心结论（只回答一个问题）

**问题：恢复 DIO 头后，设备能否越过 ROM 阶段启动故障？**

**答：能，且已证实。** 仅将原始构建产物 `bootloader.bin`（头部 `e9 03 02 4f`，flash_mode=DIO）写回 Flash `0x0000` 后：

1. ROM 阶段正常输出 `mode:DIO, clock div:1`，并完成 `load:0x403c9700` → `entry 0x403c98d0` 的二级 bootloader 移交；
2. 二级 bootloader 已运行（输出 `psramInit(): PSRAM enabled`）；
3. 应用固件正常运行至 `READY`，完成 ST7735S 显示初始化、NVS 配置加载、ADC 连续 DMA 麦克风启动、I2S、舵机 PWM、Wi-Fi 连接（IP 192.168.0.3，RSSI -43 dBm）、mDNS、TCP 服务器连接；
4. 60 秒观察窗内**复位次数 0**，**无 TG0WDT_SYS_RST / RTCWDT_RTC_RST**，彻底摆脱了 OP-4B.1 的 0.909 s 复位循环。

即：OP-4B.2 判定的根因（`--flash_mode qio` 把 bootloader 头 byte2 从 0x02 改写为 0x00，ROM 以 QIO 加载失败进入看门狗循环）**得到反向验证**——只把头恢复成 DIO、不动其他任何区域，故障即消失。

---

## 1. 前置约束与遵守情况

| 约束 | 是否遵守 | 证据 |
|---|---|---|
| 不整片擦除 | 遵守 | 烧录仅擦除 `0x0000`–`0x3fff`（16 KB，bootloader 首区），日志 `Flash will be erased from 0x00000000 to 0x00003fff...`；无 `--erase-all` / `erase_flash` |
| 不写其他地址 | 遵守 | 唯一写入项 `0x0`；0x8000/0xE000/0x10000 仅做只读回读抽查 |
| 不改 NVS/otadata/分区表/应用固件 | 遵守 | 0x8000 回读哈希与 `partitions.bin` 完全相同 |
| 不改源码/platformio.ini/sdkconfig | 遵守 | 所有被 git 跟踪的改动文件 mtime 均早于本次实验开始时间 |
| 不重新编译 | 遵守 | `bootloader.bin` mtime 仍为 `2026-11-23 11:11:40`，`firmware.bin` 仍为 `11:12:23` |
| 不改 portproxy / PC 服务 | 遵守 | 全程未触碰 PC 端服务与端口转发 |
| 不做 Git 写操作 | 遵守 | 仅 `git rev-parse` / `git status` / `git check-ignore` 只读命令 |
| 不二次烧录 | 遵守 | 全程仅 1 次 `write_flash`（T2），其余为 read_flash 与串口监听 |
| 不进入 ADC DMA/音频/Whisper 测试 | 遵守 | 未发起音频采集、DMA 压测或识别测试（设备自身上报的 `[mic] dma` 统计属固件自身日志，未做任何主动测试） |

---

## 2. T1 烧录前检查（全部通过）

| 检查项 | 实测 | 判定 |
|---|---|---|
| 镜像路径 | `firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/bootloader.bin` | PASS |
| 文件长度 | `15104` 字节（0x3B00） | PASS（与 OP-4B.0 基线一致） |
| SHA256 | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` | PASS（与 OP-4B.0 基线一致） |
| 前 4 字节 | `e903024f` | PASS |
| 前 16 字节 | `e903024fd0983c40ee00000009000000` | PASS（byte2=0x02 → DIO） |
| 是否 OP-4B.0 原始构建产物 | mtime `2026-11-23 11:11:40.118`，与 `partitions.bin` 同批（11:11:40）；`firmware.bin` 11:12:23；源码 `mic_adc.cpp` 11:14:24 晚于构建 → 本次未重编译 | PASS |
| 串口设备身份 | `/dev/ttyACM0`，`ID_VENDOR_ID=1a86` `ID_MODEL_ID=55d3` `ID_USB_DRIVER=cdc_acm` → 仍为 ESP32-S3 | PASS |
| 命令是否含危险擦除 | 命令中无 `--erase-all`、无 `erase_flash` | PASS |
| 写入目标 | 仅 `0x0` | PASS |
| esptool 可用性 | `.venv` 无 esptool；改用 PlatformIO 内置 `/home/hqb/.platformio/penv/bin/esptool.py`，版本 **esptool v5.6.0** | PASS |

任一不符即停的条件均未触发。

---

## 3. T2 执行：仅将原 bootloader.bin 写入 0x0000（显式 DIO）

### 3.1 完整命令

```bash
/home/hqb/.platformio/penv/bin/esptool.py \
  --chip esp32s3 --port /dev/ttyACM0 --baud 460800 \
  write_flash -z --flash_mode dio 0x0 \
  firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/bootloader.bin
```

- esptool 版本：**v5.6.0**（`esptool.py` 入口，提示该名称已弃用）
- 未指定 `--flash_freq` / `--flash_size`（保持镜像头内既有值 0x4f：80 MHz + 16 MB，与镜像头一致）
- 未指定 `--erase-all`；未指定任何其他写入地址
- 日志：`temp/op4b3_logs/t2_flash_20261123_155429.log`
- 时间：15:54:29 → 15:54:31，退出码 0

### 3.2 日志关键行（原文）

```
Chip type:          ESP32-S3 (QFN56) (revision v0.2)
MAC:                a4:cb:8f:d3:5b:88
Changing baud rate to 460800...
Configuring flash size...
SHA digest in image updated.
Flash will be erased from 0x00000000 to 0x00003fff...
Compressed 15104 bytes to 10429...
Writing at 0x00003b00  100.0% 10.18kB/10.18kB [0s]
Wrote 15104 bytes (10429 compressed) at 0x00000000 in 0.4 seconds (314.1 kbit/s).
Verifying written data...
Hash of data verified.
Hard resetting via RTS pin...
```

### 3.3 关于 `SHA digest in image updated.`

- 本次**未出现** OP-4B.1 中导致事故的 `Flash params set to 0x00..`（即未把 mode 改成 QIO）。
- esptool v5.6.0 在写入前按目标 flash 参数重算镜像校验字段并回写。因镜像是幂等的（其头本就是 DIO/80MHz/16MB），重算结果与原值相同——这一点已由 T3 的**逐字节比对 `BYTE_DIFF=none`** 硬性证明：最终落盘内容与磁盘上的原始构建产物完全等同（含 SHA256 全文一致）。
- 擦除范围 0x00000000–0x00003fff 为写 15104 B 镜像所需的最小扇区组，**不含** 0x8000（分区表）、0x9000（NVS）、0xE000（otadata）、0x10000（app0）。

---

## 4. T3 回读校验（通过，未触发停止条件）

| 校验项 | 结果 |
|---|---|
| 回读范围 | `0x0`，15104 字节 → `temp/op4b3_logs/t3_readback_20261123_155519.bin` |
| 回读 SHA256 | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` |
| 镜像 SHA256 | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` |
| 回读前 16 字节 | `e903024fd0983c40ee00000009000000` |
| 镜像前 16 字节 | `e903024fd0983c40ee00000009000000` |
| 逐字节差异 | `cmp -l` 输出文件为空 → **BYTE_DIFF=none（0 字节差异）** |
| 头部恢复判定 | byte2=0x02 → **DIO 已恢复**（原 `e9 03 00 4f` → 现 `e9 03 02 4f`） |
| digest 判定 | 回读全文哈希与构建产物一致 → 校验和有效 |
| 0x8000 分区表 | 回读 3072 B SHA256 `bd0f7954aca2ef7d925ee21aaa1f3dc8822d1d6ce5cbbd26a135e5886bfff6ce`，与 `partitions.bin` **完全相同** → 未改动 |
| 0xE000 otadata | 前 64 B `01000000ffffffff…9a984347…`（正常 otadata 结构，未被写入） |
| 0x10000 app 头 | `e905024f38743740ee0000000900…` → byte2=0x02，app 镜像头**本就是 DIO**，未被 QIO 污染 |

结论：仅 0x0000 区域被重写，且写入结果与原始产物完全一致；其他关键区域内容未发生变化。

---

## 5. T4 串口观察

### 5.1 关于波特率的重要发现（T4 执行偏离说明）

- 按 T4 要求，先以 **115200** 监听 60 秒：仅收到 **286 字节**，且全部为不可读乱码（`7e 66 6e fe d2 ce …`）。
- 判定为波特率不匹配：该工程 `platformio.ini` 的 `monitor_speed=921600`，应用侧 console 实际以 **921600** 输出。
- 因此补做两组**非写入**观察（不改 flash、不重烧）：
  - **921600 无复位监听 60 秒** → 得到纯文本应用日志（printable_ratio=1.0，0 次复位）；
  - **921600 + 一次硬件复位（仅拉低 EN/RTS，不拉低 IO0，不进入下载模式）20 秒** → 得到完整应用启动链；
  - **115200 + 同一方式复位 15 秒** → 命中 ROM 阶段文本（ROM 日志固定 115200，与 app 段 921600 分离）。

### 5.2 ROM 阶段输出（115200，复位后，原文）

```
ESP-ROM:esp32s3-20210327
Build:Mar 27 2021
rst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)
SPIWP:0xee
mode:DIO, clock div:1
load:0x3fce3808,len:0x4bc
load:0x403c9700,len:0xbd8
load:0x403cc700,len:0x2a0c
entry 0x403c98d0
[   206][I][esp32-hal-psram.c:96] psramInit(): PSRAM enabled
```

- `mode:DIO`：恢复成功（OP-4B.1 失败时为 `mode:QIO`）。
- `load:0x403c9700` 与 `entry 0x403c98d0`：与历史成功日志 `boot_round2.log` 完全一致。
- `rst:0x1 (POWERON)`：单次上电复位，非看门狗复位。
- `psramInit(): PSRAM enabled`：**二级 bootloader 已正常执行并移交到应用**。
- 之后出现乱码属正常现象 —— 应用将 UART 切到 921600。

### 5.3 应用层输出（921600，复位后，原文节选）

```
[display] ST7735S 160x80 ready @ 20 MHz
[config] loaded from NVS: ssid=hqbwifi_36 host=192.168.0.4 port=8888 vad_rms=400
[wifi] initialized: ssid=hqbwifi_36 pc=192.168.0.4:8888
[mic] dma started: store=16384 B intr=1024 B read_max=4096 B timeout=0 ms
[mic] ready (ADC continuous DMA), gpio=1 chan=0 fs=50000
[config-web] HTTP config server started (STA mode).
[robot-event] route registered on shared WebServer: POST /robot/event
Wi-Fi mode enabled (TCP client + ADC mic).

================================
ESP32-S3 WAV AUDIO PLAYER
================================
Sample Rate: 16000 Hz / Bits: 16 / Channels: Mono input
I2S initialized.
[servo] init vertical gpio=5 channel=0 / horizontal gpio=4 channel=1
[servo] pwm=50Hz res=13-bit range=60..120 center=90 step=10
[servo] center_all vertical=90 horizontal=90
READY
[NET] wifi connecting to hqbwifi_36
[NET] wifi connected
[NET] IP: 192.168.0.3
[NET] RSSI: -43 dBm
[MDNS] begin("esp32-voice-ai") returned: true
[MDNS] hostname=esp32-voice-ai.local
[NET] connecting to server 192.168.0.4:8888
[NET] server connected
```

持续运行统计（60 秒窗口末尾）：

```
[mic] dma ok=1 timeout=2743 inv_state=4092 ovf=4092 non4=0 bad_ch=0 bad_sample=0 other=0 samples=2728960 dc=1312
```

### 5.4 观察指标汇总

| 指标 | 实测 |
|---|---|
| ROM 是否出现 `mode:DIO` | 出现 1 次（复位后） |
| `load:0x403c9700` / `entry 0x403c98d0` | 均出现，与历史成功基线一致 |
| 是否进入应用层 | 是（`READY` + 全量初始化日志） |
| Wi-Fi 连接 | 成功，IP `192.168.0.3`，RSSI -43 dBm |
| TCP 服务器连接 | 成功（`192.168.0.4:8888`） |
| `TG0WDT_SYS_RST` / `RTCWDT_RTC_RST` | **0 次** |
| 60 秒内复位次数 | **0 次**（对比 OP-4B.1：平均 0.909 s 一次，66 次） |
| ROM 日志波特率 | 115200 |
| 应用 console 波特率 | 921600 |

---

## 6. T5 停止条件判定

| 停止条件 | 是否命中 | 处置 |
|---|---|---|
| ROM 出现 QIO 或无任何 ROM 输出 | 否（DIO 正常输出） | 继续 |
| 回读头部不等于 `e9 03 02 4f` | 否（逐字节一致） | 继续 |
| 出现新的看门狗复位循环 | 否（0 次） | 继续 |
| 设备正常启动进入应用 | **是** | **实验达成，立即停止** |

未进行第二次烧录，未开展后续音频/DMA 测试。

---

## 7. Git 与工作区一致性

| 项 | 实验前（T1） | 实验后 |
|---|---|---|
| `git rev-parse HEAD` | `25afd3bbb942ddd789426796e1544b5219ac7897` | `25afd3bbb942ddd789426796e1544b5219ac7897`（未变） |
| `git status --porcelain` 条目数 | 50 | 51 |
| 被跟踪文件改动（`M`） | 11 项 | 11 项，**完全相同的清单** |
| 新增未跟踪条目 | — | 仅 `temp/`（本次实验的中间产物与日志目录） |

被跟踪的 11 个 `M` 文件 mtime 全部早于本次实验开始时间 15:54:29（最晚为 `firmware/esp32/src/audio/mic_adc.cpp` 11:14:24），可证明本次实验未修改任何受版本控制的源码、配置或文档。

说明：
- 本次实验的全部写入均落在未跟踪目录 `temp/op4b3_logs/` 内；`git check-ignore` 对该目录无输出，说明 `temp/` 尚未被 `.gitignore` 覆盖，属既有仓库卫生问题，本次未做任何 Git 写操作去处理。
- 本报告文件写入后，`git status` 会再增加 1 条未跟踪条目（`?? OP4B_3_BOOTLOADER_DIO_RECOVERY_REPORT.md`），不涉及任何被跟踪文件改动。

---

## 8. 结论分级

### 8.1 已证实（有直接证据）

1. 原始 `bootloader.bin` 头部为 `e9 03 02 4f`（DIO），长度 15104 B，SHA256 `2a71d69b…`，属 OP-4B.0 原始构建产物，本次未重编译。
2. 该镜像写入 `0x0000` 后，回读内容与镜像**逐字节完全一致**，头部为 `e9 03 02 4f`，digest 通过。
3. 写入仅触及 `0x0000`–`0x3fff`；`0x8000` 分区表哈希与 `partitions.bin` 完全相同；`0xE000`、`0x10000` 仅被只读抽查。
4. 复位后 ROM 输出 `mode:DIO, clock div:1`、`load:0x403c9700`、`entry 0x403c98d0`，并进入二级 bootloader（`psramInit(): PSRAM enabled`）。
5. 应用完整启动至 `READY`，Wi-Fi（IP 192.168.0.3 / RSSI -43 dBm）、mDNS、TCP 连接均成功。
6. 60 秒观察窗内复位 0 次，无 `TG0WDT_SYS_RST` / `RTCWDT_RTC_RST`。
7. 本次实验未修改任何受 Git 跟踪的文件，HEAD 未变。

### 8.2 推断（证据支持但非直接观测）

1. OP-4B.1 的复位循环由 bootloader 头 flash_mode 被改写为 QIO 导致；本次仅恢复该字节即消除故障，构成强反向验证（直接因果证明仍依赖对 ROM 内部行为的假设）。
2. bootloader 被 QIO 化而 app 未受影响：当前 `0x10000` app 头仍为 `e9 05 02 4f`（DIO），与"污染仅限 bootloader 头"的推断一致。
3. ROM 阶段日志固定 115200、应用 console 为 921600：由两轮不同波特率采样的可读性差异推断，未从 sdkconfig/eFuse 直接读取验证。

### 8.3 未知（本次未解决）

1. esptool v5.6.0 输出 `SHA digest in image updated.` 的内部行为细节（是否重算后写回同值）。仅能确认最终落盘字节与原镜像完全相同。
2. OP-4B.1 当时为何只把 bootloader 头写成 QIO 而未影响 app 镜像头（两者应用相同 `--flash_mode qio`），具体机制未查明。
3. 无复位条件下（长时间静置）ROM 阶段日志不会自发出现，因此 ROM 段的观察依赖主动复位；未验证冷启动（拔插电源）路径下的差异。
4. `temp/` 目录未被 `.gitignore` 覆盖，仓库卫生问题保留未处理。

---

## 9. 证据文件清单

| 文件 | 说明 |
|---|---|
| `temp/op4b3_logs/t2_flash_20261123_155429.log` | T2 烧录完整日志 |
| `temp/op4b3_logs/esptool_version_20261123_155429.txt` | esptool 版本（v5.6.0） |
| `temp/op4b3_logs/t3_readback_20261123_155519.bin` | 0x0 区域回读 15104 B |
| `temp/op4b3_logs/t3_diff_20261123_155519.txt` | 逐字节比对结果（空 = 无差异） |
| `temp/op4b3_logs/t3_part_20261123_155519.bin` | 0x8000 分区表回读 3072 B |
| `temp/op4b3_logs/t3_otadata_20261123_155519.bin` | 0xE000 前 64 B |
| `temp/op4b3_logs/t3_app_20261123_155519.bin` | 0x10000 app 头前 64 B |
| `temp/op4b3_logs/t4_serial.bin` | 115200 无复位 60 秒（286 B 乱码，波特率不匹配） |
| `temp/op4b3_logs/t4b_serial_921600.bin` | 921600 无复位 60 秒应用日志（3158 B） |
| `temp/op4b3_logs/t4c_reset_921600.bin` | 921600 + 复位 20 秒应用启动链（2606 B） |
| `temp/op4b3_logs/t4d_reset_115200.bin` | 115200 + 复位 15 秒 ROM 阶段日志（436 B） |

---

## 10. 一句话总结

把 flash_mode 从 QIO 改回镜像原生的 DIO、且只改 `0x0000` 这一个区域，设备即刻从"每 0.909 s 复位一次"恢复为正常启动并稳定运行；故障根因与修复手段均已闭环验证。
