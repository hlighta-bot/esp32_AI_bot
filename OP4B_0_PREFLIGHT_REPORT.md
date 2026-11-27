# OP-4B.0 正式工程 DMA 真机验证前置检查报告

- 报告生成时间：2026-11-23（本地时间）
- 工程路径：`/home/hqb/projects/esp32-voice-ai`
- 目标环境：`esp32-s3-n16r8-wifi`
- 阶段范围：**仅烧录前只读检查**。本次未烧录、未复位、未上下电、未打开串口、未执行任何连接芯片的命令（无 `esptool flash_id/read_mac/chip_id`、无 `pio run -t upload`、无 `monitor`）
- 检查手段：文件系统读取、SHA256 校验、`git` 只读查询、`pio run`（仅编译）、`pio device list`、系统设备与网络枚举（`Get-NetNeighbor` / `netsh ... show` / `netstat`）、配置文件静态解析

---

## 1. 源码完整性核对

### 1.1 Git 基线

| 项目 | 值 | 判定 |
|---|---|---|
| 当前 HEAD | `25afd3bbb942ddd789426796e1544b5219ac7897` | 与 OP-4A 基线一致 |
| 分支/提交操作 | 未执行任何 commit / checkout / clean / stash | 符合禁止项 |
| 工作区改动条目 | 48 项（10 项 M + 38 项 `??`） | 见 1.3 |
| 工程根目录平台配置 | `firmware/esp32/platformio.ini`（根目录无 platformio.ini） | 与 OP-4A 一致 |

### 1.2 关键源码 SHA256（与 OP-4A 报告比对）

| 文件 | 当前 SHA256 | OP-4A 报告记录值 | 判定 |
|---|---|---|---|
| `firmware/esp32/src/audio/mic_adc.cpp` | `e3ccbde89af6be919d38709b86adb8dacd1ba43625217b50da9754a2c80ff272` | `e3ccbde8…c80ff272`（`OP4A_ADC_DMA_INTEGRATION_REPORT.md` 第 56 行 after 值） | **一致** |
| `firmware/esp32/src/audio/mic_adc.h` | `8e9105d5a66eea3e721b54da835fdea87995581549e239323b10721192dd6054` | `8e9105d5…1192dd6054`（同报告第 57 行） | **一致** |

`OP4A_2_DMA_ERROR_DATA_REVIEW.md` 第 17–18 行记录的复核值亦与上述两个哈希一致。

### 1.3 OP-4A.1 / OP-4A.2 是否改动源码

以文件修改时间形成时序证据（+0900）：

| 文件 | mtime | 结论 |
|---|---|---|
| `mic_adc.h` | 2026-11-23 11:11:28 | OP-4A 集成阶段产物 |
| `mic_adc.cpp` | 2026-11-23 11:14:24 | OP-4A 集成阶段产物 |
| `OP4A_ADC_DMA_INTEGRATION_REPORT.md` | 2026-11-23 11:21:55 | —— |
| `OP4A_1_DMA_FINAL_REVIEW.md` | 2026-11-23 11:55:57 | 晚于源码 mtime |
| `OP4A_2_DMA_ERROR_DATA_REVIEW.md` | 2026-11-23 12:31:21 | 晚于源码 mtime |

两个复核阶段的报告均晚于源码最后修改时间，且源码哈希与 OP-4A 集成结束时记录值完全相同 → **OP-4A.1、OP-4A.2 未修改 `mic_adc.cpp/h`**。

### 1.4 音频算法 / VAD / TCP 协议 / PC 端逻辑是否被意外修改

- `firmware/esp32/src` 范围内 `git diff --stat` 仅 2 个文件：`mic_adc.cpp`（+471/-…，451 insertions/102 deletions 合计统计）、`mic_adc.h`（+82）。其余固件源文件无改动。
- `firmware/esp32/src/main.cpp` mtime 为 2026-09-29 07:21，未变动（VAD/主循环/协议调用入口未动）。
- `pc/` 目录下 `wifi_server.py`（11-22 20:23）、`config.py`（11-20 21:16）、`tts.py`（11-20 21:16）mtime 均早于今日 OP-4A 集成开始时间（11:11），不属于本次链路改动。
- 今日（11-23）被修改的其它文件仅两处：
  - `pc/.env`（08:09，早于 OP-4A 集成起点，属环境配置，本阶段未触碰）；
  - `firmware/esp32/src/secrets.local.h`（13:03:55，由本次 `pio run` 的 pre-build 钩子 `scripts/piopre.py` → `scripts/gen_secrets.py` 从 `config.local.json` 自动重写，属构建产物，内容与 `config.local.json` 一致，无逻辑影响）。

**结论：无意外修改音频算法、VAD、TCP 协议与 PC 端逻辑。**

### 1.5 工作区观察（未处理，仅记录）

- 工程根目录下存在名称异常的目录 `C:\Users\HQB\AppData\Roaming\Tencent\Marvis\...\temp`（历史误操作产物，Windows 路径被当作相对目录创建）。按"不清理、不覆盖工作区"要求，本次保留未动。
- 根目录存在大量 `.bak_*` 备份与 `??` 未跟踪报告（OP3/OP4A 系列），未做任何清理。
- 存在独立探针工程 `firmware/esp32-mic-test`、`firmware/esp32-pindeep`（`M`/`??`），本阶段未触碰。

---

## 2. 固件构建结果

### 2.1 构建命令与环境

```
cd /home/hqb/projects/esp32-voice-ai/firmware/esp32
/home/hqb/.platformio/penv/bin/pio run -e esp32-s3-n16r8-wifi
```

| 项目 | 值 |
|---|---|
| 结果 | **SUCCESS**（`1 succeeded`，耗时 2.63 s，增量构建，仅重编 `src/config/device_config.cpp`） |
| PlatformIO Core | 6.1.19（启动时有"多版本核心共存"告警，previous 6.2.0；不影响本次构建） |
| 平台 | espressif32 7.1.3 |
| 框架包 | `framework-arduinoespressif32 @ 4.20017.260907+sha.dcc1105b` |
| esptool | `tool-esptoolpy @ 2.41100.260830 (4.11.0)` |
| 工具链 | `toolchain-xtensa-esp32s3 @ 8.4.0+2021r2-patch5` |
| 依赖升级 | **未执行**（无 `pio pkg update`、无 SDK 变更） |
| pre-build 副作用 | `scripts/piopre.py` 调用 `gen_secrets.py` 重写 `src/secrets.local.h`，生成时间戳 13:03:55，内容与 `config.local.json` 逐项一致 |

### 2.2 资源占用（构建器输出）

| 资源 | 使用量 | 上限 | 占用率 |
|---|---|---|---|
| RAM | 86,000 B | 327,680 B（320 KB） | 26.2% |
| Flash（应用程序分区判定基准 0x640000） | 919,237 B | 6,553,600 B | 14.0% |

### 2.3 固件产物

| 文件 | 绝对路径 | 大小（字节） | SHA256 |
|---|---|---|---|
| 应用固件 | `/home/hqb/projects/esp32-voice-ai/firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/firmware.bin` | 919,600 | `1276b45ad5c1d5b4bfe19ff5532d6fec23f8fbfa2e836cc34ffe9d48aa1ed657` |
| ELF | `.../firmware.elf` | 15,285,580 | `fbebb10e321210ff22202cf8cccef0eb86509e0bebde1a88dcfcc4db4c307b87` |
| 引导程序 | `.../bootloader.bin` | 15,104 | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` |
| 分区表二进制 | `.../partitions.bin` | 3,072 | `bd0f7954aca2ef7d925ee21aaa1f3dc8822d1d6ce5cbbd26a135e5886bfff6ce` |
| OTA 引导镜像 | `~/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin` | 8,192 | `f94c5d786a7a8fab06ac5d10e33bf37711a6697636dc037559ea19cc410a17f0` |

### 2.4 产物与源码一致性交叉验证（重点）

`firmware.bin` mtime 为 11:12:23，早于 `mic_adc.cpp` 的 mtime 11:14:24。经核查，这不是"陈旧固件"，理由如下三条独立证据：

1. **内容签名判定**：SCons 依赖签名基于文件内容而非仅时间戳。本次构建中 `mic_adc.cpp.o`（11:12:19）未被重编，说明构建器判定其输入内容与上次构建完全一致；且 `mic_adc.cpp` 当前哈希与 OP-4A 集成结束时记录值逐字符相同，即 11:14 的写入是一次内容完全相同的重写。
2. **符号级验证**：`mic_adc.cpp.o` 的未定义符号含 `adc_digi_controller_configure` / `adc_digi_initialize` / `adc_digi_read_bytes` / `adc_digi_start` / `adc_digi_deinitialize`，且 `adc1_get_raw` 引用数为 **0** → 目标文件确为 DMA 后端。
3. **链接产物验证**：`firmware.bin` 内含 `ESP_ERR_INVALID_STATE` 与 ADC continuous 相关字符串；同时内含 `hqbwifi_36`、`192.168.0.3`、`esp32-voice-ai` 等当前生成配置值。

补充：本次构建重编了 `device_config.cpp`（因 `secrets.local.h` 于 11:22 被重新生成），但因重编结果内容签名未变，链接器未重新产出 `firmware.bin`，属正常增量行为。

---

## 3. 烧录条件只读检查

### 3.1 串口设备识别

| 项目 | 值 |
|---|---|
| WSL 侧设备节点 | `/dev/ttyACM0` |
| 硬件 ID | `USB VID:PID=1A86:55D3 SER=5C93049290 LOCATION=1-1:1.0` |
| 描述 | USB Single Serial |
| 板级 hwids 期望 | `boards/esp32-s3-n16r8.json` → `["0x1A86", "0x55D3"]` → **匹配** |
| Windows 侧 | 无 `COMx` 设备（设备已由 usbipd 挂载进入 WSL，故 Windows 不再枚举为串口） |
| 探测方式 | `pio device list` 与 `Win32_PnPEntity` 枚举，均未打开端口 |

### 3.2 烧录配置（静态解析）

`firmware/esp32/platformio.ini`（`env:esp32-s3-n16r8-wifi` 继承 `env:esp32-s3-n16r8`）：

| 配置项 | 值 |
|---|---|
| board | `esp32-s3-n16r8`（项目自定义 `boards/esp32-s3-n16r8.json`） |
| framework | arduino |
| 分区表 | `default_16MB.csv`（board build.partitions 与 platformio.ini 双重指定一致） |
| flash 容量 | 16 MB |
| F_CPU / F_FLASH | 240 MHz / 80 MHz |
| flash_mode | `qio`；`board_build.arduino.memory_type = qio_opi`，`board_build.psram_type = opi` |
| upload.speed | 460800 |
| monitor_speed | 921600 |
| build_flags | `-DCORE_DEBUG_LEVEL=3 -DARDUINO_USB_CDC_ON_BOOT=0 -DFIRMWARE_MODE_WIFI` |
| upload.offset_address | 未显式配置 → 取默认 `0x10000` |

### 3.3 分区表与烧录地址

`default_16MB.csv`（框架 `tools/partitions/`）：

| 分区 | 类型/子类型 | 偏移 | 大小 |
|---|---|---|---|
| nvs | data/nvs | `0x9000` | `0x5000`（20 KB） |
| otadata | data/ota | `0xE000` | `0x2000`（8 KB） |
| app0 | app/ota_0 | `0x10000` | `0x640000`（6.4 MB） |
| app1 | app/ota_1 | `0x650000` | `0x640000`（6.4 MB） |
| spiffs | data/spiffs | `0xC90000` | `0x360000`（3.375 MB） |
| coredump | data/coredump | `0xFF0000` | `0x10000`（64 KB） |

上传镜像集与地址（`framework-arduinoespressif32/tools/platformio-build.py` 第 212–218 行、`platforms/espressif32/builder/main.py` 第 313 行）：

| 镜像 | 烧录地址 | 占用区间 | 是否触及 NVS |
|---|---|---|---|
| `bootloader.bin` | `0x0000` | `0x0000–0x3B00` | 否 |
| `partitions.bin` | `0x8000` | `0x8000–0x8BFF`（4 KB 块 `0x8000–0x8FFF`） | 否（NVS 从 `0x9000` 起） |
| `boot_app0.bin`（框架内置） | `0xE000` | `0xE000–0xFFFF`（otadata） | **否**（该区为 otadata，非 NVS） |
| `firmware.bin` | `0x10000` | `0x10000–0x1F072F` | 否（仅在 app0 内） |

- 应用体积 919,600 B ≪ app0 容量 6,553,600 B，**不越界进入 app1 / spiffs / coredump**。
- NVS 区 `0x9000–0xDFFF` 与上述所有镜像区间**无重叠**，且 NVS 起始地址与分区表镜像末端（`0x8FFF`）在 4 KB 扇区边界上完全对齐。

### 3.4 NVS 保护情况

| 保护条件 | 状态 |
|---|---|
| 烧录方案是否含 `erase_flash` / 全片擦除 | **不包含**（`pio run -t upload` 仅写上述 4 个镜像） |
| 是否写入 NVS 分区 | **不写入**（镜像集不含 NVS 区间） |
| 是否修改分区表结构 | 写入的是**同一份** `default_16MB.csv` 生成的 `partitions.bin`，结构不变（非变更分区表） |
| 是否会被重置的相邻区 | `otadata`（`0xE000`）会被 `boot_app0.bin` 覆盖 → 仅重置 OTA 选择状态，**不影响 NVS 键值** |
| 是否修改 bootloader | 会被同版本 `bootloader.bin` 覆盖（正常升级动作，非破坏性） |

### 3.5 本阶段无法确认（需连接芯片，已禁止执行）

- 实际芯片型号与 revision（无法用 `flash_id` / `chip_id` 被动获取）
- 实际 Flash 容量/模式是否与 board 配置一致（静态配置为 16 MB / QIO）
- NVS 当前内容（是否存有运行时网络配置）
- 当前 otadata 状态与正在引导的分区
- 目标芯片当前运行的固件版本与实际行为

---

## 4. PC 服务依赖状态（只读）

### 4.1 服务端代码与运行状态

| 检查项 | 结果 |
|---|---|
| 入口 | `pc/wifi_server.py`（TCP 监听实现位于 `_server.bind()/listen()`，默认端口取 `config.WIFI_TCP_PORT`） |
| 绑定 | `WIFI_HOST_BIND = 0.0.0.0`，`WIFI_TCP_PORT = 8888`（`pc/config.py` 第 320/341 行） |
| 当前是否运行 | **未运行**（WSL 内 `ss -ltn` 无 `:8888` 监听；`ps` 无 `wifi_server.py` 进程） |
| 本次动作 | 仅静态读取与枚举，**未启动服务** |

### 4.2 Python 环境与依赖

| 依赖 | 状态 |
|---|---|
| venv | `/home/hqb/projects/esp32-voice-ai/.venv`，Python 3.12.3 |
| edge-tts | 已安装 7.3.1 |
| sounddevice | 已安装 0.5.6 |
| numpy | 已安装 2.5.5 |
| requests | 已安装 2.34.2 |
| ffmpeg | `/usr/bin/ffmpeg` 存在（TTS MP3→WAV 转码依赖） |

### 4.3 ASR（whisper.cpp）依赖

| 项目 | 状态 |
|---|---|
| CLI | `/home/hqb/ai-apps/whisper.cpp/build/bin/whisper-cli`，997,440 B，可执行 |
| 模型 | `/home/hqb/ai-apps/whisper.cpp/models/ggml-base.bin`，142 MB |
| 结论 | 与 `pc/config.py` 第 75–90 行常量路径一致，**齐备** |

### 4.4 端口与 portproxy（只读）

| 项目 | 值 |
|---|---|
| Windows 8888 监听 | `0.0.0.0:8888 LISTENING`，PID 6672（`svchost.exe`，即 portproxy 转发服务） |
| portproxy 规则 | `192.168.0.8:8888 → 172.25.219.111:8888`；`0.0.0.0:8888 → 172.25.219.111:8888` |
| WSL 当前 IP | `172.25.219.111`（与转发目标**一致**） |
| 主机 WLAN IPv4 | `192.168.0.4`（portproxy 中 `192.168.0.8` 条目**已失效**，由 `0.0.0.0` 条目覆盖） |
| 网络配置改动 | **无**（仅 `show` / `netstat` / 邻居表查询） |

---

## 5. 风险与未确认事项

| 编号 | 风险项 | 影响 | 建议 |
|---|---|---|---|
| R1 | 固件默认 `PC_HOST = "192.168.0.3"`（`config.local.json` → `secrets.local.h` → `firmware.bin` 内已确认），而主机当前 WLAN 地址为 `192.168.0.4` | 若运行时以编译默认值连接，下行链路会连到错误目标 | 需用户决策是否经配置页（写入 NVS）或修改 `config.local.json` 后重编；本阶段未改配置 |
| R2 | 邻居表显示 `192.168.0.3` 可达（MAC `A4-CB-8F-D3-5B-88`），且存在 `192.168.0.3 → 192.168.0.4:8888` 的历史 TCP 记录 | 与 R1 相互印证：设备侧可能使用 NVS 中运行时配置指向 `.4` | OP-4B.1 前确认设备侧实际生效的 `pc_host` 来源（NVS 优先于编译默认） |
| R3 | portproxy 存在失效条目 `192.168.0.8:8888` | 若后续按 `.8` 访问会失败 | 使用主机实际地址 `192.168.0.4:8888` 或 `0.0.0.0` 条目；本阶段不改网络 |
| R4 | 固件内 mDNS 名为 `esp32-voice-ai.local`，而 `config` 中 `esp32_hostname = esp32-voice` | mDNS 发现名称与配置不一致 | 仅影响发现方式，不影响烧录；建议后续统一 |
| R5 | `boot_app0.bin` 会写 `otadata`（`0xE000`） | OTA 选择状态被重置（不影响 NVS） | 记录备查；如需保留 OTA 状态，应在 OP-4B.1 前评估 |
| R6 | `firmware.bin` mtime 早于 `mic_adc.cpp` mtime | 易被误判为陈旧固件 | 已用符号级与字符串级证据交叉验证，判为一致；无需 clean 重建 |
| R7 | 构建会重写 `src/secrets.local.h`（pre-build 钩子） | 产生构建副作用文件 | 已确认内容与 `config.local.json` 一致，无逻辑影响 |
| R8 | PlatformIO 存在多核心共存告警（6.1.19 vs 6.2.0） | 可能引起命令解析行为差异 | 本阶段不处理；建议后续统一核心版本 |

**未确认事项（均需连接/复位芯片，本阶段禁止）**：芯片型号与 revision、实际 Flash 容量/模式、NVS 现有内容、otadata 状态、当前运行固件版本、设备实际网络地址与 `pc_host` 生效值。

---

## 6. 结论：是否具备进入 OP-4B.1 的条件

| 判定维度 | 结论 |
|---|---|
| 源码基线 | 通过（HEAD 一致、`mic_adc.cpp/h` SHA256 与 OP-4A 记录完全一致、OP-4A.1/4A.2 未改源码、算法/VAD/协议/PC 逻辑未动） |
| 固件构建 | 通过（SUCCESS；`firmware.bin` 919,600 B；RAM 26.2%；Flash 14.0%；产物 SHA256 已记录） |
| 烧录条件 | 基本通过（设备 `/dev/ttyACM0` 识别且 VID/PID 与板级定义匹配；分区表与 4 个镜像地址可静态确认；NVS 区与镜像集无重叠） |
| NVS / 擦除方案 | 通过（方案不含 `erase_flash`、不写 NVS、分区表结构不变） |
| PC 服务依赖 | 通过（venv/edge-tts/ffmpeg/whisper.cpp+ggml-base 齐备；8888 由 portproxy 转发至 WSL 且 IP 一致；服务未启动） |
| 待决风险 | R1/R2（`pc_host` 地址不一致）、R3（portproxy 失效条目）需在真机验证前确认 |

**综合结论：技术条件已具备进入 OP-4B.1（在用户明确授权后执行烧录），但建议先就 R1/R2 的 `pc_host` 生效来源达成一致**，否则可能出现"固件烧录成功、下行语音链路连不上"的假失败。

本报告完成后停止，等待用户明确授权 OP-4B.1。
