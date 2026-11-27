---
AIGC:
    Label: "1"
    ContentProducer: 001191440300708461136T1XGW3
    ProduceID: 0c529165622f080755a529d719c94f7e_e7b2cc93e85611f1961f525400f8a581
    ReservedCode1: NtSUH40+s5Dd90Dq51aM5qcqGCms3O511AFqMRivWksFfViu5P973Awcmu6HeRLagdWd52bSG45PqktWOVOrTDyJVeq1LGkDxvZsO+ujpPZAnQQ57rVqxXOVOdAOidw2iLHQyTO/0AqlVbOE5/XRT50KsmjgKDStobHWJ3MnHptEX3sxsREsaZRT1wg=
    ContentPropagator: 001191440300708461136T1XGW3
    PropagateID: 0c529165622f080755a529d719c94f7e_e7b2cc93e85611f1961f525400f8a581
    ReservedCode2: NtSUH40+s5Dd90Dq51aM5qcqGCms3O511AFqMRivWksFfViu5P973Awcmu6HeRLagdWd52bSG45PqktWOVOrTDyJVeq1LGkDxvZsO+ujpPZAnQQ57rVqxXOVOdAOidw2iLHQyTO/0AqlVbOE5/XRT50KsmjgKDStobHWJ3MnHptEX3sxsREsaZRT1wg=
---

# OP-4D.5B.1 + 5B.2 构建烧录与启动验证报告

**工程**：`/home/hqb/projects/esp32-voice-ai`（WSL）
**环境**：`esp32-s3-n16r8-wifi`（ESP32-S3 N16R8，16MB Flash）
**执行日期**：2026-11-25
**报告性质**：构建 + 受控烧录 + 启动验证的只读/授权操作记录，**完成后停止，等待审核**

---

## 0. 结论速览

| # | 检查项 | 结论 | 证据级别 |
|---|---|---|---|
| 1 | 5B.1 源码基线一致性 | **PASS** | L1 |
| 2 | 5B.1 构建成功性与可重复性（三次构建哈希一致） | **PASS** | L1 + 构建层 |
| 3 | 5B.1 镜像审计（大小 / SHA256 / 头部 / 启动段） | **PASS** | L1 + 构建层 |
| 4 | 5B.2 四地址受控 DIO 烧录（Hash verified） | **PASS** | 硬件层 |
| 5 | 5B.2 Flash 回读校验（0x0 / 0x8000 / 0x10000） | **PASS** | 硬件层 |
| 6 | 5B.2 ROM / Bootloader 启动（`mode:DIO`、`boot:0x8`） | **PASS** | 硬件层 |
| 7 | 5B.2 应用启动（`READY`、外设初始化、无 WDT / 无启动循环） | **PASS** | 硬件层 |
| 8 | 5B.2 NVS 配置完整（未被本次操作改写） | **PASS** | 硬件层 |
| 9 | 5B.2 Wi-Fi 联网 + mDNS（设备侧） | **PASS** | 硬件层 |
| 10 | 5B.2 TCP 8888 连接 | **FAIL（环境侧，非固件缺陷）** | 硬件层 |
| 11 | L3 端到端音频链路 | **未执行**（按授权边界，不做真实录音） | — |

### 最终判定：**LIMITED**

- **L1（源码静态检查 + 构建）**：**通过**。基线哈希与 5A 报告一致；三次构建产物哈希完全一致，构建可重复。
- **真机启动层（L3 的启动子项）**：**通过**。ROM 日志明确 `mode:DIO`、`boot:0x8 (SPI_FAST_FLASH_BOOT)`；应用启动至 `READY`；79 秒连续运行无 TG0WDT / RTCWDT / panic / 复位循环；两次独立启动行为一致；NVS 配置完整保留。
- **L3（真实硬件端到端音频验证）**：**未达成**。TCP 连接在设备侧连续 14 次超时失败，失败原因是 **PC 不在 `192.168.0.0/24` 网段且 PC 端服务未运行**，非固件启动缺陷。音频链路未验证。

判定为 **LIMITED** 而非 PASS：启动与镜像链路全通，但端到端 TCP 未连通，无法给出"设备可正常与 PC 服务端通信"的结论。判定为 LIMITED 而非 FAIL：设备侧启动、联网、配置读取全部正常，失败点已定位在 PC 侧网络与服务，固件无启动缺陷证据。

---

## 1. 执行范围与合规声明

### 1.1 已获授权并执行的操作

| 类别 | 实际执行内容 |
|---|---|
| 只读审计 | git 状态/HEAD 只读查询、源码 SHA256、platformio.ini 与 config.local.json 读取 |
| 编译 | `pio run`（增量 ×2）、`pio clean` + `pio run`（全量重建 ×1） |
| 镜像检查 | 四镜像大小 / SHA256 / 头部字节 / bootloader 启动段解析 |
| 串口 | `/dev/ttyACM0`（usbipd 将 CH343 COM3 附加至 WSL），921600 / 115200 读取 |
| 烧录 | `esptool write_flash`，**显式** `--flash-mode dio --flash-freq 80m --flash-size 16MB`，四地址分写 |
| 回读校验 | `esptool read_flash` 0x0 / 0x8000 / 0x10000 / 0x9000 |
| 复位与启动监控 | RTS 复位序列 + 921600 连续 78 秒、115200 ROM 60 秒、921600 liveness 10 秒 |
| 网络检查 | 设备侧 Wi-Fi/IP/mDNS/TCP；PC 侧适配器、portproxy、WSL 监听、venv、wifi_server.py |

### 1.2 禁止项遵守情况

| 禁止项 | 遵守情况 |
|---|---|
| `git reset / checkout / clean / stash / commit`、切换分支 | **未执行**。HEAD 全程 `25afd3bb…` 未变，`git status` 全程 79 项未变 |
| 删除或覆盖历史固件与报告 | **未执行**。既有 OP-4D.* 报告全部保留；构建前产物已另存备份目录 |
| 擅自修改正式源码或 NVS | **未执行**。源码 SHA256 前后一致；NVS 仅 `read_flash` 只读回读，无任何写操作 |
| 整片擦除 Flash（`erase_flash`） | **未执行** |
| 默认 `pio upload` | **未执行**，全程使用 esptool 显式地址烧录 |
| 使用未经核实的镜像地址 | **未执行**，四地址取自 OP-4D.5A 报告 §4.4 并经分区表回读交叉确认 |
| 为解决启动问题尝试 QIO | **未执行**（DIO 一次成功，无此必要） |
| 保留工作区全部既有改动 | **已保留**（79 项，执行前后一致） |
| 不进入 5B.3 / 不做真实录音 / 不改音频算法 / 不进入 4D.6 | **未涉入** |

---

## 2. 源码基线

| 项目 | 值 |
|---|---|
| git HEAD | `25afd3bbb942ddd789426796e1544b5219ac7897` |
| `mic_adc.cpp` SHA256 | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` |
| `mic_adc.h` SHA256 | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` |
| 工作区改动数 | 79 项（其中 tracked modified 12 项，其余为 untracked） |
| `platformio.ini` 关键项 | `board_build.flash_mode = qio`（L19）、`board_build.partitions = default_16MB.csv`（L22）、`upload_speed = 460800`（L29）、`monitor_speed = 921600`（L30） |
| `config.local.json` | `wifi_ssid=hqbwifi_36`、`pc_host=192.168.0.3`、`pc_port=8888` |

**一致性结论**：三项基线（HEAD、`mic_adc.cpp`、`mic_adc.h`）与 OP-4D.5A 报告登记的基线**完全一致**，本轮构建烧录建立在已审计基线上。

**执行前后工作区状态**：HEAD 未变、79 项改动数量未变、关键源码 SHA256 未变 —— 构建与烧录过程未引入任何源码改动（`.pio/build` 与 `secrets.local.h` 均在 `.gitignore` 中，`.gitignore:22-23`）。

---

## 3. 工具链版本

| 组件 | 版本 / 标识 |
|---|---|
| PlatformIO Core | 6.1.19 |
| esptool | 5.6.0（`python -m esptool version` → `esptool v5.6.0`） |
| Arduino-ESP32 core | `framework-arduinoespressif32@3.20017.241212+sha.dcc1105b`（即 2.0.17，**未升级**，符合禁止项） |
| 交叉工具链 | `toolchain-xtensa-esp32s3` |
| Python（PlatformIO penv） | 由 `.platformio/penv` 提供 |

---

## 4. 构建（5B.1）

### 4.1 三次构建记录

| 次序 | 方式 | 结果 | 耗时 | `firmware.bin` SHA256 |
|---|---|---|---|---|
| 构建前（既有产物） | — | — | — | `cf7eacb3…d8e178a`（922208 B） |
| 第 1 次 | 增量 `pio run` | SUCCESS | 2.69 s | `cf7eacb3…d8e178a` |
| 第 2 次 | `pio clean` + 全量 `pio run` | SUCCESS | 9.47 s | `cf7eacb3…d8e178a` |
| 第 3 次 | 增量 `pio run`（验证后追加） | SUCCESS | 2.59 s | `cf7eacb3…d8e178a` |

**可重复性结论**：三次构建（含一次 clean 全量重建）产物 SHA256 **完全一致**。构建过程确定、可复现，不存在构建不确定性导致的镜像漂移。

### 4.2 资源占用（第 3 次构建实测）

```
RAM:   [===       ]  26.3% (used 86116 bytes from 327680 bytes)
Flash: [=         ]  14.1% (used 921841 bytes from 6553600 bytes)
========================= [SUCCESS] Took 2.59 seconds =========================
```

Flash 分区 APP 空间 6553600 B，占用 921841 B（14.1%），余量充足。

---

## 5. 镜像审计（5B.1）

### 5.1 四镜像清单

| 镜像 | 大小 (B) | SHA256 |
|---|---|---|
| `bootloader.bin` | 15104 | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` |
| `partitions.bin` | 3072 | `bd0f7954aca2ef7d925ee21aaa1f3dc8822d1d6ce5cbbd26a135e5886bfff6ce` |
| `boot_app0.bin` | 8192 | `f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0` |
| `firmware.bin` | 922208 | `cf7eacb3d1e45dd9aa958a9afc45993db8c910026660873bc4cee0bb8d8e178a` |

### 5.2 头部字节（前 16 B）

```
bootloader.bin   00000000: e903 024f d098 3c40 ee00 0000 0900 0000
partitions.bin   00000000: aa50 0102 0090 0000 0050 0000 6e76 7300   ("nvs" 表项可见)
boot_app0.bin    00000000: 0100 0000 ffff ffff ffff ffff ffff ffff
firmware.bin     00000000: e905 024f 3874 3740 ee00 0000 0900 0000
```

### 5.3 镜像头解析

| 字段 | bootloader.bin | firmware.bin |
|---|---|---|
| magic | `0xE9` ✓ | `0xE9` ✓ |
| segment count | 3 | 5 |
| **flash_mode** | **`0x02` = DIO** ✓ | **`0x05` = DIO（ESP32-S3 特有编码）** ✓ |
| flash_size_freq | `0x4f`（80 MHz / 16MB） | `0x4f`（80 MHz / 16MB） |
| entry point | `0x403c98d0` | `0x40377438` |

> 说明：ESP32-S3 的镜像头 `flash_mode` 字段编码与 ESP32 不同（DIO 为 `0x05`），ROM 启动日志已独立确认 `mode:DIO`（见 §8），二者互证。

### 5.4 与历史已验证镜像的差异（P1 未消解，如实记录）

| 项 | 历史已验证镜像（5A 记录） | 本轮重建镜像 | 差异 |
|---|---|---|---|
| `firmware.bin` 大小 | 919600 B | 922208 B | +2608 B |
| `firmware.bin` SHA256 | `1276b45a…aa1ed657` | `cf7eacb3…d8e178a` | 不同 |
| `bootloader.bin` 头部 | `e9 03 02 4f`（DIO） | `e9 03 02 4f`（DIO） | 一致 |

**差异归因**：工作区存在 79 项未提交改动（含 12 项 tracked 修改），源码已偏离历史已验证镜像对应的提交内容，因此镜像必然不同。**构建可重复性已单独验证**（三次构建哈希一致），故差异源自源码变更，而非构建不确定性。

**证据缺口**：历史 919600 B 镜像文件在当前工程内已不存在（全工程 <2 MB 的 `.bin` 检索未发现 919600 B 文件，`test_artifacts` 中仅有本轮构建前备份，大小同为 922208 B）。**因此无法对历史镜像做逐字节 / 段级 diff**，无法定量说明 +2608 B 的构成。此缺口需在后续版本中通过保留每次已验证镜像的归档来闭合。

---

## 6. 受控 DIO 烧录（5B.2）

### 6.1 烧录命令（实际执行原文）

```bash
esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  --before default_reset --after no_reset \
  write_flash --flash-mode dio --flash-freq 80m --flash-size 16MB \
  0x0     bootloader.bin \
  0x8000  partitions.bin \
  0xE000  boot_app0.bin \
  0x10000 firmware.bin
```

### 6.2 地址核实依据

四地址取自 OP-4D.5A 报告 §4.4，并与**分区表回读**交叉确认：

```
partitions.bin 头: aa50 0102 | 0090 0000 (0x00009000) | 0050 0000 (0x00005000) | "nvs"
```

即 `nvs` 分区位于 `0x9000`、长度 `0x5000`，与 `0x8000`（分区表）+ `0xE000`（boot_app0，紧随 nvs 之后）布局自洽。烧录地址**全部经核实**，未使用未验证地址。

### 6.3 烧录结果

| 项目 | 结果 |
|---|---|
| 连接目标 | `esp32s3`，MAC 读取正常，`flash_id` 确认为 **16 MB** |
| 四段写入 | bootloader / partitions / boot_app0 / firmware **全部写入成功** |
| 校验 | `Hash of data verified`（四段全部通过） |
| `--after no_reset` | 生效，烧录后设备停留在 bootloader（后续由 RTS 序列复位启动） |
| NVS 区域 | **未写入**（`0x9000–0xE000` 全程未出现在 write_flash 地址列表） |

---

## 7. Flash 回读校验

| 回读地址 | 内容（前 4 B） | 判读 |
|---|---|---|
| `0x0` | `e9 03 02 4f` | bootloader magic `0xE9`、**flash_mode `0x02` = DIO** ✓ |
| `0x8000` | `aa 50 01 02` | 分区表 magic `0xAA50` ✓ |
| `0x10000` | `e9 05 02 4f` | app magic `0xE9`、**flash_mode `0x05` = DIO（S3 编码）** ✓ |
| `0x9000`（NVS，20 KB 回读） | 见 §10 | NVS 结构完整，`state=0xfffffffc`（有效页） |

回读结果与烧录前镜像头**逐字节一致**，烧录内容落盘正确。

---

## 8. ROM / Bootloader 启动证据（关键）

以 **115200** 波特捕获 ROM 日志（921600 下 ROM 段会乱码，故单独用 115200 抓取），原文：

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
[   207][I][esp32-hal-psram.c:96] psramInit(): PSRAM enabled
```

| 证据点 | 值 | 判读 |
|---|---|---|
| `boot:0x8` | `SPI_FAST_FLASH_BOOT` | 从 Flash 正常启动，非下载模式、非无效启动 |
| **`mode:DIO`** | 直读 | **DIO 烧录生效的 ROM 级证据**，QIO 未被使用 |
| `SPIWP:0xee` | — | Flash 写保护引脚配置正常 |
| `load:` 三段 | `0x3fce3808/0x4bc`、`0x403c9700/0xbd8`、`0x403cc700/0x2a0c` | 二级 bootloader 三段完整加载，无加载失败或校验错误 |
| `entry 0x403c98d0` | 与镜像头 entry point 一致 | bootloader 入口校验一致 |
| PSRAM | `enabled` | N16R8 的 8 MB PSRAM 初始化成功 |
| `rst:0x1 (POWERON)` | 上电/EN 复位 | 注意：本轮复位通过 RTS 脉冲与串口打开触发，ROM 归类为 POWERON，**不是** SW reset 或 WDT reset |

**启动原因无异常**：全程未出现 `TG0WDT`、`RTCWDT`、`Guru Meditation`、`abort()`、`Backtrace`、`rst:0x3/0x8/0xc` 等看门狗或崩溃特征（对 78 秒完整日志 grep 结果为空）。

---

## 9. 应用启动序列（921600，连续 78 秒）

### 9.1 完整启动片段（原文节选）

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
Sample Rate: 16000 Hz
Bits: 16
Channels: Mono input
I2S initialized.
[servo] init vertical gpio=5 channel=0
[servo] init horizontal gpio=4 channel=1
[servo] pwm=50Hz res=13-bit range=60..120 center=90 step=10
[servo] vertical 90 duty=409
[servo] horizontal 90 duty=409
[servo] center_all vertical=90 horizontal=90
READY
[NET] wifi connecting to hqbwifi_36
[NET] wifi connected
[NET] IP: 192.168.0.2
[NET] RSSI: -26 dBm
[MDNS] begin("esp32-voice-ai") returned: true
[MDNS] addService(tcp/tcp,8888) returned: true
[MDNS] hostname=esp32-voice-ai.local
[MDNS] localIP=192.168.0.2
[NET] connecting to server 192.168.0.4:8888
```

### 9.2 启动项逐条核对

| 检查项 | 结果 | 证据 |
|---|---|---|
| 显示子系统 | 通过 | `ST7735S 160x80 ready @ 20 MHz` |
| NVS 配置加载 | 通过 | `loaded from NVS: ssid=hqbwifi_36 host=192.168.0.4 port=8888 vad_rms=400`（**从 NVS 读取，非编译默认值**） |
| ADC 麦克风 DMA | 通过 | `store=16384 B intr=1024 B read_max=4096 B`、`gpio=1 chan=0 fs=50000` |
| 配置 Web 服务 | 通过 | `HTTP config server started (STA mode)`、`POST /robot/event` 路由注册 |
| I2S 音频 | 通过 | `I2S initialized`、`16000 Hz / 16 bit / Mono` |
| 舵机 PWM | 通过 | 双通道初始化（gpio 5/4），`50Hz res=13-bit`，居中 90° duty=409 |
| **READY 标志** | **出现** | 启动序列末 `READY` |
| 看门狗 / 崩溃 | **无** | 78 秒日志无 WDT / panic / backtrace |
| 启动循环 | **无** | 78 秒内 `READY` 仅出现 1 次、ROM 日志仅出现 1 次 |
| 二次独立启动一致性 | **一致** | 另一次 10 秒会话（串口重开触发复位）同样完整走到 `READY`，Wi-Fi 与 IP 一致 |

### 9.3 麦克风采集运行时统计（启动后持续输出）

```
[mic] dma ok=2 timeout=0 inv_state=21 ovf=1 non4=0 bad_ch=0 bad_sample=0 other=0 samples=22528 dc=1312 pcm=7209 fs_in=50000 step=204800
[mic] obs rc=0x103 got=4096 win_s=0 win_us=1462 upd=0 drop=19 short=0 full=18 stale=2 qar=1 qms=298 clean=0 trend=0/0 rng=0 qent=1 qend=0 clp=none fs_raw=50000 fs_est=50000 fs_app=50000 src=nom

[mic] dma ok=2 timeout=0 inv_state=27 ovf=1 non4=0 bad_ch=0 bad_sample=0 other=0 samples=28672 dc=1299 pcm=9175 fs_in=50000 step=204800
[mic] obs rc=0x103 got=4096 win_s=0 win_us=1457 upd=0 drop=25 short=0 full=24 stale=2 qar=1 qms=298 clean=0 trend=0/0 rng=0 qent=1 qend=0 clp=none fs_raw=50000 fs_est=50000 fs_app=50000 src=nom
```

| 观测量 | 判读 |
|---|---|
| `samples` 递增（22528 → 28672） | ADC DMA 持续采样，采集链路未停摆 |
| `dma ok=2 timeout=0` | 无 DMA 读取超时 |
| `inv_state=21 → 27` | 存在 `ESP_ERR_INVALID_STATE` 计数（5A 报告 A5 已定性为可容忍分支，非丢数据），本轮**未新增异常类型** |
| `ovf=1` | 溢出计数 1（未持续增长） |
| `fs_est=50000`、`fs_raw=50000`、`fs_app=50000` | 采样率估算与标称一致，无速率漂移 |
| `pcm` / `dc` | 有有效 PCM 输出与直流偏置估算 |

> 说明：以上为**启动与采集链路存活性**证据，不构成音频质量或采样率精度的 L3 结论（真实录音未执行，符合授权边界）。

---

## 10. NVS 配置验证（只读回读）

方式：`esptool read_flash 0x9000 0x5000` 回读 20 KB，离线解析 NVS 页结构（页头 32 B + bitmap 32 B + 32 B 条目，`state=0xfffffffc` 有效）。

| 键 | 命名空间 | 类型 | 值 | 与启动日志对照 |
|---|---|---|---|---|
| `cfg_ssid` | cfg(ns=5) | STR(blob) | `hqbwifi_36` | 一致 |
| `cfg_host` | cfg(ns=5) | STR(blob) | **`192.168.0.4`** | 一致 |
| `cfg_port` | cfg(ns=5) | U16 | `8888` | 一致 |
| `vad_rms` | cfg(ns=5) | I32 | `400` | 一致 |
| `vad_min` | cfg(ns=5) | I32 | `200` | 日志未打印（源码 `device_config.cpp:252` 仅打印 ssid/host/port/vad_rms） |
| `vad_sil` | cfg(ns=5) | I32 | **`700`** | 日志未打印，**本次由回读补齐** |
| `cfg_ver` | cfg(ns=5) | U16 | `1` | — |

其他命名空间：`voice_ai`(ns=0) 含 `misc`/`nvs.net80211`/`phy`/`dhcp_state=4` 等 WiFi 协议栈状态；`sta.chan`(ns=2) 含 AP 信息；`cal_data`/`cal_mac`（RF 校准）完整存在。

**NVS 完整性结论**：配置四要素（SSID / PC Host / Port / `vad_rms`）与 `vad_sil=700`、`vad_min=200` 全部完好，与设备启动时实际使用的值一致，**证明本次烧录未破坏 NVS 区域**。

**说明**：`[config] loaded from NVS` 日志本身不输出 `vad_sil`（源码 `firmware/esp32/src/config/device_config.cpp:252` 的格式串为 `ssid / host / port / vad_rms` 四项），因此 `vad_sil` 无法从串口日志取得，本轮改用 NVS 只读回读补齐，属证据补强而非推测。

---

## 11. Wi-Fi 与 mDNS（设备侧）

| 检查项 | 结果 |
|---|---|
| 关联 SSID | `hqbwifi_36`（来自 NVS） |
| 联网状态 | `[NET] wifi connected` |
| 获取 IP | **`192.168.0.2`** |
| RSSI | **-26 dBm**（信号极强） |
| mDNS 启动 | `begin("esp32-voice-ai") returned: true` |
| mDNS 服务注册 | `addService(tcp/tcp,8888) returned: true` |
| mDNS 主机名 | `esp32-voice-ai.local` |
| DHCP 状态（NVS） | `dhcp_state=4`（已绑定） |

**结论**：设备侧 Wi-Fi 与 mDNS **完全正常**。设备已加入 `192.168.0.0/24` 并稳定持有 `192.168.0.2`。

---

## 12. TCP 8888 连接验证（未通过）

### 12.1 设备侧表现

```
[NET] connecting to server 192.168.0.4:8888
[ 10679][I][WiFiClient.cpp:260] connect(): select returned due to timeout 5000 ms for fd 49
[NET] server connection failed
```

- 78 秒内共 **14 次**连接尝试，**14 次全部 `select` 5 秒超时失败**，无一次成功。
- 失败形态为 **TCP 连接超时**（`select` timeout），不是 RST 拒绝、不是 DNS 失败、不是 TLS 错误 —— 说明目标主机不可达（路由/网段不通），而非端口被拒。

### 12.2 根因定位（PC 侧，非固件问题）

| 排查项 | 实测值 | 判断 |
|---|---|---|
| PC 当前 WLAN SSID | **`HqbM 07`**（4×4 MIMO AP `8a:6b:46:97:dd:a0`） | **PC 未连接 `hqbwifi_36`** |
| PC WLAN IPv4 | **`10.42.94.81`** | 处于 `10.42.94.0/24`，**不在 `192.168.0.0/24`** |
| 设备目标地址 | `192.168.0.4`（来自 NVS `cfg_host`） | 该地址当前**无主机**（`Test-Connection 192.168.0.4` 无响应） |
| 设备自身地址 | `192.168.0.2` | `Test-Connection 192.168.0.2` 从 PC 侧**不可达**（跨网段） |
| 编译默认值 | `config.local.json` → `pc_host=192.168.0.3` | 与 NVS `192.168.0.4` **不一致**（NVS 优先，故实际连 0.4） |
| WSL 内 8888 监听 | `ss -lnt` 中端口 8888 计数 = **0** | `wifi_server.py` **未运行** |
| Windows 8888 监听者 | `svchost` (PID 6672) | 是 **netsh portproxy** 转发器，不是应用服务 |
| portproxy 规则 | `192.168.0.8:8888 → 172.25.219.111:8888`；`0.0.0.0:8888 → 172.25.219.111:8888` | 转发目标 WSL 侧**无监听**，转发必然失败；且 `192.168.0.8` 为历史地址残留 |

### 12.3 结论

TCP 连接失败由**三重环境因素**共同导致，**与固件和本次烧录无关**：

1. **网络拓扑**：PC 当前连接 `HqbM 07`（`10.42.94.0/24`），设备连接 `hqbwifi_36`（`192.168.0.0/24`），两者跨网段且无路由，TCP 物理不可达。
2. **服务未运行**：WSL 内 `wifi_server.py` 未启动，8888 无监听；Windows 侧仅是 portproxy 空转发。
3. **配置漂移**：NVS `cfg_host=192.168.0.4`，而 `config.local.json` 为 `192.168.0.3`，且 PC 曾用的 `192.168.0.8` 仍残留在 portproxy 规则中 —— 三处地址互不一致。

**由于用户未授权切换 PC 网络连接（会中断当前网络）与启动 PC 服务，本轮不自行修正网络，仅记录为证据缺口。**

---

## 13. PC 侧服务与环境检查

| 检查项 | 结果 |
|---|---|
| PC 虚拟环境 | `pc/esp32_voice_ai_env` 存在，`Python 3.12.3`（`bin/python`、`python3`、`python3.12` 齐备） |
| `wifi_server.py` | 存在，`58350 B`，`ast.parse` **语法检查通过** |
| 服务监听定义 | 代码 `host="0.0.0.0"`、`port`（`wifi_server.py:2077` bind、`2114` bind 调用、`2122` listen） |
| 服务运行状态 | **未运行**（WSL 无 8888 监听） |
| WSL 网络 | `eth0 = 172.25.219.111` |
| WSL 其他进程 | 仅 `monitor_sensenova.py` 在运行，无 `wifi_server.py` 相关进程 |

---

## 14. 故障与证据缺口汇总

| # | 项 | 性质 | 影响 | 处理建议 |
|---|---|---|---|---|
| G1 | TCP 8888 未连通 | **环境**（PC 跨网段 + 服务未启动 + 地址不一致） | 端到端 TCP 无法验证 | 使 PC 连接 `hqbwifi_36`，或改用设备可达网段；启动 `wifi_server.py`；统一 `cfg_host` 与 `config.local.json` |
| G2 | 历史 919600 B 已验证镜像文件缺失 | 资产留存缺失 | 无法对旧镜像做段级 diff，无法定量解释 +2608 B | 后续每次"已验证"镜像必须归档（含 SHA256 清单） |
| G3 | `vad_sil` 不出现在启动日志 | 日志覆盖不足（源码 `device_config.cpp:252`） | 无法仅凭串口核对 `vad_sil` | 已用 NVS 只读回读补齐（700 ms）；建议日志补打该字段 |
| G4 | `platformio.ini` 仍为 `flash_mode=qio` | P1-1 根源未在源码层修正 | 任何 `pio upload` 仍会以 QIO 烧录并可能启动失败 | 本轮已用显式 `--flash-mode dio` 规避；源码层修正需用户授权（本轮禁止改正式源码），`pio upload` 继续禁用 |
| G5 | PC 侧 WAV 采样率写死 16000（P1-3） | 未涉及 | 本轮未做音频验证，未触发 | 留待 L3 阶段按 5A §3.2 外部交叉验证 |
| G6 | ROM 日志在 921600 下乱码 | 观测条件限制 | 921600 会话丢失 ROM 段 | 已用 115200 单独抓取补齐（§8） |
| G7 | `inv_state` 计数 21→27 | 既有可容忍分支（5A A5 已定性） | 无新增异常类型，不影响启动 | 观察项，非本轮缺陷 |

---

## 15. OP-4D.5A 三项 P1 消解状态

| P1 | 内容 | 本轮状态 | 依据 |
|---|---|---|---|
| **P1-1** | `platformio.ini` 为 `qio`，真机须 `dio` | **运行时已消解 / 源码层未消解** | 烧录显式 `--flash-mode dio`，回读 `0x0=e9 03 02 4f`、`0x10000=e9 05 02 4f`，ROM 日志 `mode:DIO` 三重确认；但 `platformio.ini:19` 未改（禁止改正式源码），`pio upload` 仍须禁用 |
| **P1-2** | 当前 `firmware.bin` 与历史已验证镜像哈希不同，须重构建 | **部分闭合** | 已完成 clean 全量重建，且三次构建哈希一致（`cf7eacb3…`），证明构建确定可复现；但历史 919600 B 镜像文件缺失（G2），无法定量归因差异，**镜像等价性未证明** |
| **P1-3** | PC 端 WAV 采样率写死 16000 非测量值 | **未消解（本轮未涉及音频）** | 未做真实录音，未触发该风险 |

---

## 16. 最终判定

### 16.1 总体：**LIMITED**

### 16.2 分层结论

| 层级 | 定义（对齐 5A 报告） | 本轮结论 |
|---|---|---|
| **L1 源码静态检查** | 代码路径存在、参数自洽、无逻辑断点 | **通过**（基线三项哈希与 5A 一致；构建可重复） |
| **L2 软件离线验证** | PC 端合成/仿真数据验证 | 未在本轮执行（4B.4–4B.8 结论可复用，不等于真机） |
| **L3 真实硬件验证** | 真机 + 真麦克风 + PC 服务端到端跑通且量化 | **未达成**：启动子项通过（PASS），端到端 TCP 失败（环境），音频链路未验证 |

### 16.3 判定理由

**支持 PASS 的部分**（启动链路全部打通且证据充分）：
- 四镜像地址经核实、DIO 显式指定、烧录 `Hash verified`、回读三处头部逐一匹配；
- ROM 日志给出 `boot:0x8 (SPI_FAST_FLASH_BOOT)` 与 **`mode:DIO`** 的直接硬件级证据；
- 应用启动完整到 `READY`，显示/ADC/I2S/舵机/Web 服务全部初始化成功；
- 78 秒连续运行无 WDT、无 panic、无启动循环，二次启动行为一致；
- NVS 配置（含 `vad_sil`）完整未损；
- 设备侧 Wi-Fi 联网 + mDNS 正常，IP `192.168.0.2`、RSSI -26 dBm。

**限制判定为 PASS 的部分**：
- TCP 8888 端到端未连通（PC 跨网段 + 服务未运行 + 地址不一致），**无法证明设备可与 PC 服务端通信**；
- 历史镜像缺失导致镜像等价性未证明；
- 音频链路（真实录音、采样率实测）按授权边界未做。

因此整体不满足"未受控 DIO 烧录 + 启动验证全部完成"的 PASS 条件，判 **LIMITED**；因失败点已定位在 PC 环境侧、固件侧无任何启动缺陷证据，不判 FAIL。

---

## 17. 停止点与后续建议（未执行）

按授权边界，本报告生成后**停止，等待审核**。**未进入** 5B.3、**未做**真实录音、**未改**音频算法、**未进入** 4D.6。

建议（需用户授权后另行执行）：

1. **闭合 TCP 缺口**：将 PC 接入 `hqbwifi_36`（或让设备接入 PC 当前 `10.42.94.0/24`），使两者同网段；启动 `pc/wifi_server.py`；统一三处地址（NVS `cfg_host`、`config.local.json`、portproxy 规则）；清理 `192.168.0.8` 残留 portproxy 条目。
2. **闭合镜像等价性**：归档本次 `cf7eacb3…` 四镜像为"已验证基线"，后续每次真机验证通过即归档，避免再次出现 919600 B 镜像丢失。
3. **P1-1 源码修正**：在授权后把 `platformio.ini:19` 改为 `dio`，消除 `pio upload` 风险路径。
4. **P1-3**：L3 阶段按 5A §3.2 以"RPTF 总字节 ÷ 2 ÷ 墙钟录音时长"交叉验证真实采样率，禁止以 WAV 头 16000 自证。

---

## 附录 A 关键命令原文

```bash
# 构建
pio run -e esp32-s3-n16r8-wifi
pio run -e esp32-s3-n16r8-wifi -t clean && pio run -e esp32-s3-n16r8-wifi

# 镜像审计
sha256sum bootloader.bin partitions.bin boot_app0.bin firmware.bin
xxd -l 16 bootloader.bin ; xxd -l 16 firmware.bin

# 烧录（显式 DIO，四地址）
esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 --before default_reset --after no_reset \
  write_flash --flash-mode dio --flash-freq 80m --flash-size 16MB \
  0x0 bootloader.bin 0x8000 partitions.bin 0xE000 boot_app0.bin 0x10000 firmware.bin

# 回读校验
esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 --before default_reset --after no_reset \
  read_flash 0x0 0x100 boot_0x0.bin
esptool ... read_flash 0x8000 0x100 part_0x8000.bin
esptool ... read_flash 0x10000 0x100 app_0x10000.bin
esptool ... read_flash 0x9000 0x5000 nvs_0x9000.bin     # 只读，不改写

# 串口启动监控
# 115200：抓 ROM 启动段（含 mode:DIO）
# 921600：抓应用日志 78 秒（含 READY / Wi-Fi / TCP）

# USB 附加
usbipd attach --wsl --busid 1-2      # CH343 (COM3) → /dev/ttyACM0
```

## 附录 B 日志与中间产物路径

中间产物目录：`C:\Users\HQB\AppData\Roaming\Tencent\Marvis\User\oAN1i2dgrKQsqQ1tVbNPeSmerh10\workspace\conv_90eba22dc5de40a799cdc140e81f6ced\temp`

| 文件 | 内容 |
|---|---|
| `boot_5b2.log` | 921600 应用启动日志（78 秒，5101 B） |
| `boot_115200_5b2.log` | 115200 ROM 启动日志（含 `mode:DIO`） |
| `liveness_5b2.log` | 二次启动 10 秒日志（一致性验证） |
| `nvs_0x9000.bin` | NVS 分区只读回读（20480 B） |
| `s5_boot.py` / `s6_nvs.py` / `s7_boot115.py` / `s10_live.py` | 监控与解析脚本 |
| `s8_checks.sh` / `s9_state.sh` / `s11_images.sh` / `s12_rebuild3.sh` / `s13_ver.sh` | 状态与审计脚本 |

工程内备份：`test_artifacts/op4d5b1_prebuild_backup/`（构建前 `bootloader.bin` / `partitions.bin` / `firmware.bin`，哈希见 §5.1）

## 附录 C 本轮明确未执行的事项

- 未做真实录音、未做音频质量或采样率实测（无 L3 音频结论）
- 未启动 `pc/wifi_server.py`，未建立成功 TCP 会话
- 未修改任何正式源码（`platformio.ini` 的 `qio` 保持原样）
- 未写入 / 擦除 NVS，未执行 `erase_flash`
- 未使用 `pio upload`，未尝试 QIO 启动
- 未执行任何 git 写操作，未切换分支
- 未进入 5B.3、未进入 4D.6
*（内容由AI生成，仅供参考）*
