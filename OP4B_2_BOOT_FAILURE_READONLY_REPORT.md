# OP-4B.2 ESP32-S3 启动复位循环只读诊断报告

- 报告时间：2026-11-23
- 诊断对象：OP-4B.1 烧录后出现「60 秒 66 次复位」（TG0WDT_SYS_RST 44 次 / RTCWDT_RTC_RST 22 次，每次仅约 7 行 ROM 输出、无应用层日志）
- 诊断方式：**全程只读**。未烧录、未复位、未断电、未读写设备运行状态、未改源码/配置/分区/NVS、未重新编译、未动串口控制线、未改 portproxy、未触碰独立探针、未做 Git 写操作。
- 证据强度标记：**[已证实]** = 有直接文件字节/日志原文佐证；**[强推断]** = 多条独立证据收敛且无矛盾；**[弱推断]** = 单一证据或存在替代解释；**[未知]** = 现有只读材料无法判定。

---

## 0. 摘要（先给结论）

**根因判定：烧录阶段的 `--flash_mode qio` 把 bootloader 镜像头的 flash 模式字节从 `0x02`(DIO) 改写为 `0x00`(QIO)，ROM 以 QIO 模式加载二级 bootloader 时在第一个段之后失败，进入看门狗复位循环，从未跳转到 bootloader 或应用代码。**

| 编号 | 结论 | 证据强度 |
|---|---|---|
| C1 | 设备未进入二级 bootloader，更未进入 app；所有复位都发生在 ROM 一级加载器内部 | [已证实] |
| C2 | 烧录确实改写了 bootloader 镜像头：byte2 `0x02`→`0x00`，并重算了末 32 字节 SHA-256；其余 15071 字节完全一致 | [已证实] |
| C3 | 日志中 `mode:QIO` 与回读镜像头 byte2=`0x00` 一致；历史成功启动日志为 `mode:DIO` 且对应 byte2=`0x02` | [已证实] |
| C4 | 同一个 bootloader 二进制（SHA256 `2a71d69b…`、entry `0x403c98d0`、段长 1212/3032/10764）在 DIO 模式下曾成功启动；段布局与当前失败固件完全相同 | [已证实] |
| C5 | 本项目历史上已实测复现同一因果：追加 `--flash_mode qio` → 头字节变 `e9 03 00 4f` → `TG0WDT_SYS_RST` 无限复位、应用不启动（P2-C1 阶段记录） | [已证实] |
| C6 | 「本次故障由 QIO 改写导致」：模式级因果已在历史复现，但本次未做 DIO 回烧对照实验 | [强推断] |
| C7 | QIO 下失败的具体物理机制（flash QE 位、4 线读时序、模组接线）未获直接证据 | [未知] |
| C8 | 分区表、otadata、app 镜像、MicAdc/DMA 初始化、PSRAM 段加载均**不是**本次复位循环的原因（故障点早于这些环节） | [已证实] |

---

## 1. 证据来源与只读边界

| 证据 | 路径 | 说明 |
|---|---|---|
| 66 次复位日志 | `temp/op4b1_logs/boot60_loop.log` | 506 行，66 个复位块 |
| 22 次复位日志 | `temp/op4b1_logs/boot20_plain.log` | 169 行，22 个复位块 |
| 烧录日志 | `temp/flash_135240.log` | esptool 完整输出 |
| bootloader 回读 | `temp/op4b1_logs/flash_bootloader_0x0_readback.bin` | 15104 B，0x0 起 |
| coredump 回读 | `temp/op4b1_logs/coredump_stale_0xFF0000.bin` | 65536 B（历史遗留） |
| 构建产物 | `firmware/esp32/.pio/build/esp32-s3-n16r8-wifi/` | bootloader.bin / firmware.bin / partitions.bin |
| 历史成功启动日志 | `temp/boot_round2.log`（OP-3 时期） | POWERON 正常启动全链路 |
| 历史同型故障记录 | `temp/P2-C2-C-PLAN.md`、`temp/report.md`、`temp/P2-C2-C-R1-REPORT.md` | P2-C1 实证与正确烧录命令 |
| 框架 sdkconfig | `~/.platformio/packages/framework-arduinoespressif32/tools/sdk/esp32s3/sdkconfig` | bootloader 日志级别、看门狗参数 |

本次未执行任何串口交互、未重读设备 flash、未修改任何文件（除本报告）。

---

## 2. 启动日志逐行解读

### 2.1 实测块结构（去重后的行模式与出现次数）

对两份日志做「数值归一化 + 频次统计」，出现的**全部**行模式如下（`boot60_loop.log` / `boot20_plain.log`）：

| 行模式 | boot60 次数 | boot20 次数 | 含义 |
|---|---|---|---|
| `ESP-ROM:esp32s3-20210327` | 66 | 22 | 一级 ROM bootloader 版本（2021-03-27 构建） |
| `Build:Mar 27 2021` | 66 | 22 | ROM 构建日期 |
| `rst:0x7 (TG0WDT_SYS_RST),boot:0x8 (SPI_FAST_FLASH_BOOT)` | 44 | 15 | Timer Group 0 看门狗触发的系统复位；从 flash 启动 |
| `SavedPC:0x400454d5` | 44 | 15 | 复位前 PC，**仅 TG0WDT 复位时出现**，且恒定不变 |
| `rst:0x10 (RTCWDT_RTC_RST),boot:0x8 (SPI_FAST_FLASH_BOOT)` | 22 | 7 | RTC 看门狗复位，**无 SavedPC 行** |
| `SPIWP:0xee` | 66 | 22 | flash 写保护引脚未启用（0xee = 无） |
| `mode:QIO, clock div:1` | 66 | 22 | ROM 按镜像头 spi_mode 选定 QIO，时钟不分频（80 MHz） |
| `load:0x3fce3808,len:0x4bc` | 66 | 22 | 加载段 0：DRAM `0x3fce3808`，1212 字节 |
| `ets_loader.c 78` | 66 | 22 | **ROM 加载器错误路径行号**（成功启动日志中不存在此行） |

**块结构**：每块 7 行；TG0WDT 块为 8 行（多一行 SavedPC）。66 块中 44 块 8 行、22 块 7 行，与复位原因计数严格对应，无第三种形态。 [已证实]

### 2.2 逐行语义

```
ESP-ROM:esp32s3-20210327          ← ROM 固化代码启动，先于一切用户代码
Build:Mar 27 2021                 ← ROM 构建时间
rst:0x7 (TG0WDT_SYS_RST),boot:0x8 ← 本次复位原因 / strapping 启动模式
SavedPC:0x400454d5                ← 上一次复位瞬间的 PC（ROM 地址空间 0x40000000-0x4005FFFF）
SPIWP:0xee                        ← 读自镜像头 wp_pin 字段（0xee 表示不驱动 WP）
mode:QIO, clock div:1             ← 读自镜像头 spi_mode 字节；div1 = 80 MHz
load:0x3fce3808,len:0x4bc         ← 段 0（DRAM）加载，长度 1212 B，与镜像头 seg0 完全一致
ets_loader.c 78                   ← ROM 加载器内部错误打印，随后立即复位
```

- `boot:0x8` = `SPI_FAST_FLASH_BOOT`：模组 strapping 选择了「从 flash 正常启动」，**不是下载模式**。烧录结束后 `Hard resetting via RTS pin` 进入的是正常启动路径，排除了「误入下载模式」这一常见替代解释。 [已证实]
- `SavedPC:0x400454d5` 落在 `0x40000000–0x4005FFFF`（ESP32-S3 片内 ROM 区间），说明卡死点在 ROM 代码内，而非外部 RAM 或 flash 映射区。每次 TG0WDT 复位的 PC **完全相同**（44/44 次一致），说明卡死点是确定性的指令位置，不是随机总线错误。 [已证实]
- `ets_loader.c 78` 的具体源码语义属乐鑫 ROM 私有代码，无法在本地取证 → 其**具体错误类型**为 [未知]；但「该行是错误路径输出」这一点由历史成功日志对照可以直接判定（见 2.3）。 [已证实]

### 2.3 阶段定位：是否进入第二阶段 bootloader

**未进入二级 bootloader。** 论证三条，互相独立：

1. **与历史成功日志对比段数**：`boot_round2.log`（OP-3 时期正常上电）中，ROM 会连续打印 3 条 load 与 1 条 entry：

   ```
   load:0x3fce3808,len:0x4bc      ← seg0
   load:0x403c9700,len:0xbd8      ← seg1（3032 B）
   load:0x403cc700,len:0x2a0c     ← seg2（10764 B）
   entry 0x403c98d0               ← 跳转二级 bootloader
   ```

   本次日志只出现第 1 条 load，随后即为 `ets_loader.c 78`。三条 load + entry 是 ROM 成功加载的**固定输出格式**，缺失即未完成加载。 [已证实]

2. **段长度与 entry 完全对得上**：本次 bootloader 镜像头 `entry=0x403c98d0`、段 0/1/2 长度 `1212/3032/10764`，与历史成功日志打印的 `0x4bc/0xbd8/0x2a0c` 与 `entry 0x403c98d0` 逐项相同 → 是同一个 bootloader 二进制，具备在 DIO 下成功启动的既往记录。 [已证实]

3. **bootloader 自身日志被编译期关闭**：框架 sdkconfig 中 `CONFIG_BOOTLOADER_LOG_LEVEL_NONE=y`、`CONFIG_BOOTLOADER_LOG_LEVEL=0`，二级 bootloader 不会输出任何日志。因此**「没有 bootloader 日志」本身不能证明未进入**；本结论完全依赖第 1、2 条 ROM 输出格式证据，不依赖「日志缺失」推断。 [已证实]

补充一致性证据：应用层日志（`===== PHASE INIT =====`、`[BOOT]`、`adc_digi` 初始化成功等）在本次两份日志中**一次都没有出现**，与「未进入 app」一致。 [已证实]

### 2.4 三类看门狗的辨析（ROM / bootloader / 应用运行期）

| 看门狗 | 配置值（框架 sdkconfig） | 本次是否参与 | 判定依据 |
|---|---|---|---|
| ROM 阶段 TG0 看门狗 | ROM 固化，不可配 | **参与**（44 次 `TG0WDT_SYS_RST`） | 复位原因码 `0x7`，且复位前 PC 在 ROM 区间 |
| ROM 阶段 RTC 看门狗 | ROM 固化，不可配 | **参与**（22 次 `RTCWDT_RTC_RST`） | 复位原因码 `0x10` |
| bootloader RTC WDT | `CONFIG_BOOTLOADER_WDT_ENABLE=y`，`TIME=9000 ms` | **未参与** | 实测周期约 0.909 s，远小于 9 s |
| 应用 Task WDT | `CONFIG_ESP_TASK_WDT=y`，`PANIC=y`，`TIMEOUT=5 s` | **未参与** | 未进入 app；周期远小于 5 s |
| 应用 Int WDT | `CONFIG_ESP_INT_WDT=y`，`TIMEOUT=300 ms` | **未参与** | 未进入 app（且 INT_WDT 复位不会表现为纯 ROM 日志） |

**关键量化**：`boot60_loop.log` 覆盖 60 秒、66 次复位 → 平均周期 **0.909 s/次**。这个量级既不符合 bootloader 的 9 s，也不符合 app 的 5 s，只符合 ROM 固化看门狗的量级。这条单独就足以排除「bootloader 卡死」与「app 卡死」。 [已证实]

### 2.5 TG0WDT 与 RTCWDT 交替出现的机制

实测序列为严格周期性的「TG0、TG0、RTC」重复（44 : 22 = 2 : 1），并非随机分布。 [已证实]

机理（[强推断]，与全部数据吻合且无矛盾）：

- ROM 在启动早期同时启用 Timer Group 0 看门狗与 RTC 看门狗，两者超时阈值不同（TG0 较短）。
- `TG0WDT_SYS_RST` 属**系统复位**，RTC 域不掉电，因此复位后 ROM 能打印上次的 `SavedPC` → 44 次全带 SavedPC。
- `RTCWDT_RTC_RST` 属**RTC 域复位**，RTC 域被重置，PC 记录丢失 → 22 次全无 SavedPC。
- RTC 看门狗计数器在系统复位后不清零、持续累积，故两次「TG0 复位」后必然溢出触发一次「RTC 复位」，形成固定 2:1 节奏。

该解释同时说明：**「有 PC / 无 PC」不是两种不同故障，而是同一卡死点在两种看门狗下的记录差异**。据此可确定单一故障点，而非多故障叠加。 [强推断]

---

## 3. 镜像与 Flash 回读核对

### 3.1 构建产物镜像头（ESP32-S3 镜像头为 24 字节，非 8 字节）

`bootloader.bin`（15104 B，SHA256 `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363`）：

| 字段 | 值 |
|---|---|
| magic | `0xE9` |
| segment_count | 3 |
| **spi_mode（byte2）** | **`0x02` → DIO** |
| spi_speed/spi_size（byte3） | `0x4F`（高半字节 size=16 MB，低半字节 freq=80 MHz） |
| entry_addr | `0x403C98D0` |
| chip_id | `0x0009`（ESP32-S3） |
| hash_appended | 1 |
| seg0 | `0x3FCE3808`，1212 B（DRAM） |
| seg1 | `0x403C9700`，3032 B（IRAM） |
| seg2 | `0x403CC700`，10764 B（IRAM） |

`firmware.bin`（919600 B，SHA256 `1276b45a…1ed657`）：

| 字段 | 值 |
|---|---|
| segment_count | 5 |
| **spi_mode（byte2）** | **`0x02` → DIO** |
| entry_addr | `0x40377438` |
| seg0 | `0x3C0A0020`，204448 B（**PSRAM 段**） |
| seg1 | `0x3FC94F10`，22600 B（DRAM） |
| seg2 | `0x40374000`，35072 B（IRAM） |
| seg3 | `0x42000020`，623064 B（flash 映射 rodata） |
| seg4 | `0x4037C900`，34312 B（IRAM） |

### 3.2 回读镜像与差异定位

`flash_bootloader_0x0_readback.bin`（15104 B，SHA256 `f0b7de8899c4c68632d541d0a3a9efc0ef344db7f070dd342219fd4dc09f774b`）：

| 字段 | 构建产物 | 回读镜像 | 是否相同 |
|---|---|---|---|
| magic / segs / chip_id | `E9` / 3 / `0x0009` | 同 | 相同 |
| **spi_mode（byte2）** | `0x02`（DIO） | **`0x00`（QIO）** | **不同** |
| spi_size/freq（byte3） | `0x4F` | `0x4F` | 相同 |
| entry_addr | `0x403C98D0` | `0x403C98D0` | 相同 |
| 段 0/1/2 地址与长度 | 1212 / 3032 / 10764 | 完全相同 | 相同 |
| checksum 字节 | 未变（未出现在差异清单中） | 未变 | 相同 |
| 末 32 字节 SHA-256 | `a84365db…` | `511a79e0…` | **不同** |

**差异精确统计：共 33 字节，区间 `0x0002` … `0x3AFF`**，分布为：
- `0x0002`：1 字节（`0x02` → `0x00`）
- `0x3AE0–0x3AFF`：32 字节（SHA-256 摘要区整体重算）

其余 15071 字节（99.78%）逐字节一致。 [已证实]

### 3.3 flash_mode 字段编码与「QIO/DIO 到底差什么」

- ESP32-S3 镜像头 byte2 的编码为：`0x00`=QIO、`0x01`=QOUT、`0x02`=DIO、`0x03`=DOUT。
- 该编码被三方独立印证，形成闭环：
  1. esptool 传入 `--flash_mode qio` 后，头字节变为 `e9 03 **00** 4f`（本次回读与历史 P2-C1 实测均为 `0x00`）；[已证实]
  2. 回读镜像 byte2=`0x00` 的日志打印为 `mode:QIO`；[已证实]
  3. 历史成功启动时 byte2=`0x02`，日志打印 `mode:DIO`。[已证实]
- **注意项目历史文档中的一处误读**：`temp/P2-C2-C-PLAN.md` 第 1.2 节把 `e9 03 02 4f` 解读为「字节 1 = DIO（0x03）、字节 2 = 80 MHz（0x02）」。该解读的字节索引偏移了一位（把 segment_count 当成了模式字节）。正确解读为「byte1=段数 3、byte2=`0x02`=DIO、byte3=`0x4F`=16 MB/80 MHz」。结论方向（构建是 DIO、`--flash_mode qio` 会改坏）不受影响，但版本描述需按本节更正。 [已证实]
- 重要事实：**改动的不是 flash 芯片的物理模式，而是 ROM 加载器读取 bootloader 时采用的读命令与时序（4 线 vs 2 线）**。ROM 完全信任该字节并据此配置 SPI 控制器。因此「构建产物是 DIO、烧录写成 QIO」不是描述差异，而是**运行时读取路径的实质改变**。 [已证实]

### 3.4 校验和与 SHA-256 的自洽性

- **SHA-256 覆盖范围已实测确定**：`sha256(file[0 : 0x3AE0])` 与两份镜像各自存储的末 32 字节**完全相等**（构建 `a84365db…`、回读 `511a79e0…` 各自命中）。覆盖范围 = 24 字节头 + 全部段数据 + padding + checksum。 [已证实]
- 说明回读镜像**内部自洽**：SHA 是按改写后的内容重新计算的，符合 esptool `SHA digest in image updated` 的日志；不是 flash 位翻转或写入损坏。 [已证实]
- **checksum 字节在两份镜像间未变**：说明 ESP 镜像 checksum 只覆盖段数据、**不含 header**，因此改 header 的 mode 字节不会破坏 checksum，esptool 也无需重算它。这从数据层面证明「改写是一次合法的、定向的 header 改写」。 [已证实]

### 3.5 烧录日志交叉印证

`flash_135240.log` 关键行：

```
Chip is ESP32-S3 (QFN56) (revision v0.2)
Features: WiFi, BLE, Embedded PSRAM 8MB (AP_3v3)     ← 确认为 N16R8（8MB PSRAM）模组
Auto-detected Flash size: 16MB
Flash params set to 0x004f                            ← 出现 1 次，位于写 0x0 之前
SHA digest in image updated                           ← 出现 1 次，紧随其后
Writing at 0x00000000...  Wrote 15104 bytes ... Hash of data verified.
Hard resetting via RTS pin...
```

- `Flash params set to 0x004f` 的编码：高字节 `0x00` = flash mode index 0（**QIO**），低字节 `0x4F` = 16 MB + 80 MHz。与回读 byte2/byte3 完全对应。 [已证实]
- 该提示**仅在 bootloader 写入前出现一次**，后续 partitions / boot_app0 / firmware 三段写入无此提示。据此判断：**app 镜像头是否也被同步改写，属于 [未知]**（只读约束下无法回读 0x10000 前 8 字节验证；但本次故障点早于 app 加载，不影响根因判定）。
- `Hash of data verified` 是 esptool 对**写入内容**的校验（比对写入前后的数据流），它验证的是「写进去的就是发过去的」，**不验证「写进去的头是否正确」**，因此该行通过并不与故障矛盾。 [已证实]
- 本次烧录把 `--flash_mode` 等参数显式传给了 esptool；对照历史正确烧录（见 6.2），历史上是有意**显式指定 dio** 或**完全不传这三参数**。 [已证实]

---

## 4. 分区表与 OTA 状态（只读核对）

`partitions.bin`（3072 B，SHA256 `bd0f7954…`）解析：

| label | type | subtype | offset | size | 说明 |
|---|---|---|---|---|---|
| nvs | 1 | 0x02 | `0x009000` | `0x005000`（20 K） | 参数区 |
| otadata | 1 | 0x00 | `0x00E000` | `0x002000`（8 K） | OTA 选择记录 |
| app0 | 0 | 0x10 | `0x010000` | `0x640000`（6400 K） | OTA slot 0，本次固件写入处 |
| app1 | 0 | 0x11 | `0x650000` | `0x640000`（6400 K） | OTA slot 1，本次未写入 |
| spiffs | 1 | 0x82 | `0xC90000` | `0x360000`（3456 K） | 文件系统 |
| coredump | 1 | 0x03 | `0xFF0000` | `0x010000`（64 K） | 崩溃转储（内容为历史遗留） |

- **无 factory 分区**，纯双 OTA 布局；与 `default_16MB.csv` 一致、与 OP-4B.0 预检记录一致。 [已证实]
- 烧录地址对照：bootloader@`0x0`、partitions@`0x8000`、boot_app0@`0xE000`、firmware@`0x10000`，全部落在分区表声明的范围内，**无跨区覆盖**（app0 起点正好 `0x10000`，长度 919600 B < 6400 K）。 [已证实]

`boot_app0.bin`（8192 B）OTA 记录解析：

| 记录 | ota_seq | seq_label | ota_state | crc（存储） | crc（按 28 字节重算） |
|---|---|---|---|---|---|
| entry0（`0x0000`） | `0x00000001` | 20×`0xFF` | `0xFFFFFFFF`（UNDEFINED） | `0x4743989A` | `0xFED95616`（不匹配） |
| entry1（`0x0020`） | `0xFFFFFFFF` | 20×`0xFF` | `0xFFFFFFFF` | `0xFFFFFFFF` | — |

- 结构判定：entry0 为「首次 OTA 选择」形态（seq=1、state=UNDEFINED），entry1 为空白。 [已证实]
- **CRC 算术不匹配**：按 `esp_ota_select_entry_t` 布局（seq 4 + label 20 + state 4 = 28 字节受 CRC 覆盖）重算得 `0xFED95616`，与存储值 `0x4743989A` 不等。可能原因：ESP ROM CRC 实现细节差异，或 Arduino 预置 `boot_app0.bin` 本身为「故意无效」形态。 [未知]
- 无论 CRC 是否有效，**该分支都不会引发本次现象**：
  - 有效 → 选中 app0 启动；
  - 无效 → 无 factory 分区时 bootloader 的既定行为是尝试第一个 OTA 分区（app0）。
  - 两种情况都要等到**分区表解析阶段**，而本次复位发生在 ROM 加载 bootloader 阶段，尚未读取分区表。 [已证实]

**结论：分区表与 OTA 状态本身健康，且与本次故障无因果关系；属排除项。** [已证实]

附带风险记录（非本次原因）：框架 sdkconfig 中 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` / `CONFIG_APP_ROLLBACK_ENABLE=y`。若后续 app 启动成功但未调用 `esp_ota_mark_app_valid_cancel_rollback()`，bootloader 在若干次尝试后会回滚到 app1（当前为空白/旧镜像），表现为「启动几次后转去 app1」。这是**修复 QIO 问题之后**需要关注的次要风险。 [强推断]

---

## 5. 构建配置与启动路径

### 5.1 PlatformIO 配置（`firmware/esp32/platformio.ini`）

| 项 | 值 | 影响 |
|---|---|---|
| platform / board | `espressif32` / `esp32-s3-n16r8` | 16 MB flash + 8 MB PSRAM |
| `board_build.flash_mode` | **`qio`** | **上传目标（upload）会用它作为 esptool 的 `--flash_mode`** → 本次改写头的直接来源 |
| `board_build.arduino.memory_type` | `qio_opi` | 选择预编译库变体（flash QIO / PSRAM OPI） |
| `board_build.partitions` | `default_16MB.csv` | 见第 4 节 |
| `board_build.f_cpu` / `f_flash` | 240 MHz / 80 MHz | — |
| `upload.speed` | 460800 | 与烧录日志一致 |
| `monitor_speed` | 921600 | 与实测 115200 不匹配，导致早期串口抓取乱码（OP-4B.1 记录） |
| `build_flags` | `-DCORE_DEBUG_LEVEL=3 -DARDUINO_USB_CDC_ON_BOOT=0 -DFIRMWARE_MODE_WIFI` | `ARDUINO_USB_CDC_ON_BOOT=0` 意味着日志走 UART0（与 ROM 日志同一路输出），符合「ROM 日志可见」的观察 |
| `extra_scripts` | `pre:piopre.py` → `gen_secrets.py` | 只生成 `secrets.local.h`，**不干预 bootloader 与 flash 参数** [已证实] |

**关键机制**：构建阶段由 Arduino 框架的预编译 bootloader 模板产出 `bootloader.bin`（`spi_mode=0x02` DIO），而 `board_build.flash_mode=qio` 只在**上传阶段**生效，esptool 会按它重写镜像头。构建配置与烧录参数的这种错位，是本次故障的配置层根源。 [强推断]

### 5.2 bootloader 二进制来源

- 框架包内**没有**可直接使用的 `bootloader.bin`：`~/.platformio/packages/framework-arduinoespressif32/tools/sdk/esp32s3/` 下仅见 `bin/bootloader_dio_80m.elf`、`bootloader_qio_80m.elf`、`bootloader_qio_120m.elf` 等 **elf**，以及 `libbootloader_support.a`；`.pio/build/.../bootloader.bin` 由 PlatformIO 针对板型链接生成。 [已证实]
- 该生成结果具有跨项目一致性：`firmware/esp32` 与另一工程 `esp32-adc-dma-probe` 的 `bootloader.bin` SHA256 **完全相同**（`2a71d69b…`），大小同为 15104 B。这说明 bootloader 内容稳定、可复现，不是本次故障的变量。 [已证实]

### 5.3 bootloader 与启动相关 sdkconfig

| 项 | 值 | 含义 |
|---|---|---|
| `CONFIG_BOOTLOADER_LOG_LEVEL` | `0`（NONE） | bootloader 全程静默（见 2.3） |
| `CONFIG_BOOTLOADER_WDT_ENABLE` / `TIME_MS` | `y` / `9000` | bootloader 阶段 9 s 复位（本次未达到，见 2.4） |
| `CONFIG_ESP_CONSOLE_UART` / `NUM` / `BAUDRATE` | `y` / `0` / `115200` | 日志走 UART0、115200 |
| `CONFIG_ESPTOOLPY_FLASHMODE` | 同时存在 `"dio"` 字符串与 `FLASHMODE_QIO=y` 宏 | 框架 sdkconfig 内部并存两套表述，实际生效体现在产物头 `0x02`(DIO)；这也是「文档说 qio、产物是 dio」这一长期混淆的根源 |
| `CONFIG_ESPTOOLPY_FLASHSIZE` | `"4MB"` 且 `DETECT=y` | 运行时自动探测，实测探测为 16 MB（与烧录日志 `Auto-detected Flash size: 16MB` 一致） |
| `CONFIG_SPIRAM_MODE_QUAD` / `SPIRAM_TYPE_AUTO` | `y` / `y` | PSRAM 四线、自动探测 |
| `CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT` | `y` | app 崩溃会打印并重启（本次无此类输出，再次印证未进 app） |

### 5.4 应用入口与段布局（下游风险记录）

- entry `0x40377438`，落在 IRAM 段内，入口正常。
- **seg0 是 PSRAM 段（`0x3C0A0020`，204448 B）**：这意味着 app 启动依赖 bootloader 完成 PSRAM 初始化后按段拷入 PSRAM。这是 app 阶段的前置条件，与当前 ROM 阶段故障无关；但若修复 QIO 后仍失败，此处是首个应复查的点。 [已证实]
- 该固件曾在同一硬件上正常跑起（历史日志 `spiram_free=8386035`），说明 PSRAM 段加载链路本身是通的。 [已证实]

### 5.5 全局对象静态初始化与 MicAdc 路径（任务要求逐项排除）

| 检查点 | 结论 | 证据强度 |
|---|---|---|
| `static MicAdc g_mic;`（`main.cpp:142`）是否在全局构造期操作 ADC/DMA | **否**。`MicAdc::MicAdc()` 仅初始化成员（`_chan`、ring 指针/计数、`_dcState=2048`、`_lpState=0`、`_started=false`、`_dmaInitialized=false` 等），**无任何 ESP-IDF 调用** | [已证实] |
| DMA 初始化何时发生 | 全部集中在 `MicAdc::begin()` 内：`adc_digi_initialize()`（mic_adc.cpp L132）、`adc_digi_controller_configure()`（L169）、`adc_digi_start()`（L187）；`_dmaInitialized` 只在 begin 成功路径置 true | [已证实] |
| `begin()` 何时调用 | `main.cpp` `setup()`（L832 起）内 L893 `g_mic.begin(...)`；`poll()` 只在 `loop()`（L1158）与采样辅助函数（L488）中调用 | [已证实] |
| 是否可能「构造期抢占总线导致 ROM 加载失败」 | **不可能**：C++ 全局构造函数的执行本身发生在 **app 阶段**（`__libc_init_array`，由 app 的 `call_start_cpu0` 触发），而本次故障在 ROM 加载 bootloader 时即已发生，二者不在同一执行阶段 | [已证实] |

**结论：MicAdc 与 DMA 初始化路径与本次复位循环无因果关系，属排除项。** [已证实]

---

## 6. 历史固件对比

### 6.1 历史正常启动日志（`temp/boot_round2.log`，OP-3 时期）

| 项 | 历史正常（OP-3） | 本次失败（OP-4B.1） |
|---|---|---|
| 复位原因 | `rst:0x1 (POWERON)` 后持续运行 | `TG0WDT_SYS_RST` / `RTCWDT_RTC_RST` 循环 |
| ROM flash 模式 | **`mode:DIO`** | **`mode:QIO`** |
| ROM load 行 | 3 条（seg0/seg1/seg2）+ `entry 0x403c98d0` | **仅 1 条（seg0）** |
| `ets_loader.c 78` | **不存在** | 每块必现 |
| 二级 bootloader → app | 正常（`[BOOT]`、`===== PHASE INIT =====`、`adc_digi` 初始化成功、`spiram_free=8386035`） | 完全无输出 |
| 段布局（bootloader） | `0x4bc / 0xbd8 / 0x2a0c`，entry `0x403c98d0` | 完全相同（1212 / 3032 / 10764，entry `0x403c98d0`） |

**对比意义**：唯一的实质差异是 flash 模式（DIO → QIO）。段布局、entry、模组型号、板级配置、分区表全部未变。这构成「差异唯一化」的强证据。 [已证实]

### 6.2 本项目历史同型故障实证（P2-C1）

`temp/P2-C2-C-PLAN.md` 第 1.2 节原文记录：

> **判定规则**：烧录时不得传 `--flash_mode` / `--flash_freq` / `--flash_size`。P2-C1 已实证：追加 `--flash_mode qio` 会把头字节改写为 `e9 03 00 4f`，设备进入 `TG0WDT_SYS_RST` 无限复位，应用不启动。

`temp/P2-C2-C-R1-REPORT.md` 亦记录镜像头核对基准：「bootloader `e903024f`、firmware `e905024f`；烧录命令不得含 `--flash_mode/-freq/-size`」。

`temp/report.md` 记录了曾经成功的烧录命令形态（显式 dio）：

```
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 460800 \
  --before default_reset --after hard_reset write_flash -z \
  --flash_mode dio --flash_freq 80m --flash_size 16MB \
  0x0000 bootloader.bin  0x8000 partitions.bin ...
```

**这是本次故障的直接前例：同样的操作、同样的头字节（`e9 03 00 4f`）、同样的复位症状（`TG0WDT_SYS_RST` 无限复位、app 不启动）。** [已证实]

### 6.3 bootloader SHA256 历史记录可得性

| 时期 | bootloader SHA256 | 来源 | 是否可得 |
|---|---|---|---|
| OP-4B.0 / OP-4B.1（本次） | `2a71d69b471e20c2bac7fb469f3c6a807b3ebee780e348e5889db0da849ca363` | `OP4B_0_PREFLIGHT_REPORT.md` | 可得 |
| P2-C2（esp32-adc-dma-probe，11-22） | `2a71d69b…`（同一值） | `P2-C2-C-PLAN.md` | 可得 |
| **OP-3 时期正式固件** | **无 SHA256 记录** | — | **缺失（明确报告缺失）** |

- OP-3 时期的 `bootloader.bin` 哈希值在现有 `temp/` 报告中**没有留存**，无法做哈希级对比。 [已证实为缺失]
- 以**日志结构替代对比**：`boot_round2.log` 打印的段地址/长度/entry 与当前 bootloader 元数据逐项一致（`0x3fce3808+0x4bc`、`0x403c9700+0xbd8`、`0x403cc700+0x2a0c`、`entry 0x403c98d0`），足以判定「同一二进制、曾正常启动」。 [强推断]

---

## 7. 根因排序（按证据强度）

### R1 — 烧录参数 `--flash_mode qio` 改写 bootloader 头，ROM 以 QIO 读取失败导致复位循环 [强推断，模式级因果已证实]

证据链：
1. 构建产物 byte2=`0x02`(DIO)，回读 byte2=`0x00`(QIO)，差异唯一位于 `0x0002` + SHA 区。 [已证实]
2. 烧录日志 `Flash params set to 0x004f`（高字节 0x00=QIO）恰在写入 bootloader 前出现。 [已证实]
3. 失败日志 `mode:QIO`；历史成功日志 `mode:DIO`。 [已证实]
4. 同一 bootloader 在 DIO 下曾完整启动（段布局/entry/PSRAM 全链路正常）。 [已证实]
5. 本项目 P2-C1 曾用同样操作复现同样症状与同样头字节。 [已证实]
6. ROM 在 seg0 后打印 `ets_loader.c 78` 并复位，卡死 PC 恒定 `0x400454d5`（ROM 区）。 [已证实]

尚缺的最后一环：**本次未做「改回 DIO 重烧」对照**（受只读约束），故整体判为强推断而非已证实。

### R2 — QIO 模式在当前模组/flash 上不可用的具体物理原因 [未知]

候选（均无直接证据，需 eFuse/flash 状态读取才能判定）：
- flash QE（Quad Enable）位未置位，4 线读数据线无效；
- 模组 flash 数据线仅 2 线有效（DIO 接线）；
- 80 MHz QIO 时序余量不足，短读（1212 B，可能已预取）可过、长读（3032 B）失败。
**注意**：这些候选解释的是「为什么 QIO 会失败」，不是「为什么本次故障」。R1 不依赖 R2 成立。

### R3 — 二级 bootloader 内部问题（如 bootloader 段校验失败、PSRAM 初始化失败）[已排除]

依据：未跳到 `entry 0x403c98d0`（无 `entry` 打印、无后续 load 行）；复位周期 0.909 s ≠ bootloader WDT 9 s；bootloader 内容可复现且曾正常工作。 [已证实]

### R4 — 应用层问题（MicAdc / DMA / 全局构造 / 任务看门狗 / 崩溃）[已排除]

依据：无任何 app 日志；复位周期 0.909 s ≠ Task WDT 5 s；全局构造在 app 阶段才执行；`MicAdc()` 无硬件调用。 [已证实]

### R5 — 分区表 / otadata / 选错分区 [已排除]

依据：分区表合法、无越界写入；otadata 分支行为（无论 CRC 有效与否）都会指向 app0；且该环节在 ROM 加载 bootloader 之后才发生。 [已证实]

### R6 — 硬件损坏 / 供电 / flash 物理失效 [弱推断，可能性低]

不利证据：ROM 能稳定读出镜像头与 seg0，`Hash of data verified` 全部通过，`Auto-detected Flash size: 16MB` 正常，芯片识别正常，复位点 PC 恒定（确定性故障而非随机故障）。这些都与「flash 物理损坏」不符。仅凭现有只读材料不能 100% 排除，故保留为低概率项。

---

## 8. 下一步最小诊断方案（按侵入性从低到高）

### 阶段 A：纯只读，不需要改设备状态

| 编号 | 动作 | 目的 | 侵入性 |
|---|---|---|---|
| A1 | `espefuse.py --port /dev/ttyACM0 summary`（**只读，不加 burn_efuse**） | 读取 `FLASH_MODE` 等 eFuse，判定 QIO 是否为硬件允许模式 | 需连串口，不写任何内容 |
| A2 | `esptool.py read_flash 0x10000 0x20` 回读 app 镜像头 | 确认 app 头是否也被改成 `0x00`（当前 [未知]） | 需连串口，只读 flash |
| A3 | 用 `xxd -l 4 -p` 复核本地 `bootloader.bin`/`firmware.bin` 头仍为 `e903024f`/`e905024f` | 确认构建产物未被二次污染 | 纯本地读 |
| A4 | 复核 `.../esp32s3/bin/bootloader_dio_80m.elf` 的段表 | 与 `bootloader.bin` 段表比对，确认链接产物无偏移 | 纯本地读 |

### 阶段 B：需要授权的关键验证（写设备，最小化）

| 编号 | 动作 | 说明 |
|---|---|---|
| B1 | 仅重烧 **bootloader** 至 `0x0`：命令显式带 `--flash_mode dio --flash_freq 80m --flash_size 16MB`，或 `write_flash -z 0x0 bootloader.bin` **不传任何 flash 参数**（让 esptool 沿用镜像头 `0x02`） | 单一变量验证 R1；只写 15 KB，不动 app/分区/NVS |
| B2 | 烧后立刻 `read_flash 0x0 0x20` 复核头为 `e9 03 02 4f` | 确认改写未复发（对标 P2-C2 的 T1-S2 判据） |
| B3 | 观察 60 s 串口 | 判定是否出现 `load:0x403c9700`、`load:0x403cc700`、`entry 0x403c98d0` |

### 阶段 C：配置层根治（改源码/配置，需单独授权）

| 编号 | 动作 | 说明 |
|---|---|---|
| C1 | 把 `platformio.ini` 的 `board_build.flash_mode` 改为 `dio`，或改用自定义 upload 命令避免传 `--flash_mode` | 从根上去掉「构建 DIO / 上传 QIO」的错位 |
| C2 | 上传前守卫：断言 `xxd -l 4 -p bootloader.bin` == `e903024f`，且上传日志中不得出现 `Flash params set to` | 参照 `P2-C2-C-PLAN.md` 既有判据，防复犯 |
| C3 | 修复后复查 rollback 风险：确认 app 是否调用 `esp_ota_mark_app_valid_cancel_rollback()` | 避免「能启动但若干次后回滚到 app1」 |

### 阶段 D：不建议的路径

- 不建议用「擦除整片 flash / erase_flash」试错：会清掉 NVS 与 coredump，且对本次故障无诊断价值（故障点在 header，不在数据区）。
- 不建议改 `monitor_speed` 后依赖 bootloader 日志：`BOOTLOADER_LOG_LEVEL=0` 使 bootloader 永远静默，调波特率看不到额外信息。

---

## 9. 结论一句话

**这是一次「烧录参数污染镜像头」导致的 ROM 阶段启动失败，不是固件逻辑、不是 MicAdc/DMA、不是分区或 OTA 问题**；证据是「构建 DIO / 回读 QIO 的 1 字节差异 + 日志 mode 从 DIO 变 QIO + 同一 bootloader 曾正常启动 + 本项目 P2-C1 的同型实测 + 0.909 s 复位周期只匹配 ROM 看门狗量级」。恢复路径是把 bootloader 头还原为 `0x02`(DIO) 后重烧，并在上传环节永久禁传 `--flash_mode`。

---

*本报告依据现有只读材料生成；所有「未知/缺失」项已在正文标注，未作推测性补全。*
