# OP-4D.4B.8 归档报告：host_sim 离线仿真资产安全归档

| 项目 | 内容 |
|---|---|
| 阶段 | OP-4D.4B.8（离线仿真资产归档，不含任何执行） |
| 归档日期 | 2026-11-24 20:54（本地时区 UTC+0900） |
| 归档操作 | `mkdir -p` + `cp -a -n`（保留属性、不覆盖已有） |
| 判定 | **PASS** |
| 完成状态 | 归档完成、逐字节校验通过，停止等待人工审核；未开始 OP-4D.5 |

---

## 1. 归档目的

4B.7 调查确认：`host_sim` 仿真资产自始位于 **Marvis 会话工作目录的 `temp/`**，属会话级临时位置，其中 `harness.cpp` 为**全盘唯一物理副本**（无任何备份），而会话 `temp` 存在被平台清理的风险。本阶段将 4B.4 的完整仿真资产**复制**（非移动）到工程内的持久位置，建立可追溯、可校验的归档副本，供后续复现与审查使用。

**归档不改变任何资产内容**：未修改脚本、未修正其中的绝对路径、未删除/移动/重命名任何源文件。

---

## 2. 源与目标路径

| 项 | 路径 |
|---|---|
| 源（Windows 侧） | `C:\Users\HQB\AppData\Roaming\Tencent\Marvis\User\oAN1i2dgrKQsqQ1tVbNPeSmerh10\workspace\conv_90eba22dc5de40a799cdc140e81f6ced\temp\host_sim` |
| 源（WSL 侧，`wslpath -u` 实测求值） | `/mnt/c/Users/HQB/AppData/Roaming/Tencent/Marvis/User/oAN1i2dgrKQsqQ1tVbNPeSmerh10/workspace/conv_90eba22dc5de40a799cdc140e81f6ced/temp/host_sim` |
| 目标（归档根） | `/home/hqb/projects/esp32-voice-ai/test_artifacts/OP-4D.4B/host_sim` |
| 归档清单 | `/home/hqb/projects/esp32-voice-ai/test_artifacts/OP-4D.4B/host_sim/ARCHIVE_MANIFEST.sha256` |
| 本报告（工程根） | `/home/hqb/projects/esp32-voice-ai/OP-4D.4B.8_ARCHIVE_REPORT.md` |
| 本报告（output 副本） | `/home/hqb/projects/esp32-voice-ai/output/OP-4D.4B.8_ARCHIVE_REPORT.md` |

WSL 侧路径经 `wslpath -u` 实际求值并 `realpath` 确认，非猜测拼接。源目录存在性检查：**存在**。

---

## 3. 归档前检查结果（步骤一）

### 3.1 源目录递归清单（类型 / 大小 / mtime / 相对路径）

| 类型 | 字节 | mtime | 相对路径 |
|---|---|---|---|
| f | 19791 | 2026-11-24 17:05:31 | `harness.cpp` |
| f | 950 | 2026-11-24 16:51:13 | `build_run.sh` |
| f | 1810 | 2026-11-24 17:10:37 | `summary4b4.py` |
| f | 2016 | 2026-11-24 17:03:43 | `analyze4b4.py` |
| d | — | 2026-11-24 16:45:42 | `stub/` |
| f | 1085 | 2026-11-24 16:45:17 | `stub/Arduino.h` |
| d | — | 2026-11-24 16:45:42 | `stub/driver/` |
| f | 1929 | 2026-11-24 16:45:42 | `stub/driver/adc.h` |
| f | 351 | 2026-11-24 16:45:26 | `stub/esp_err.h` |

合计：**7 个文件、2 个目录、27932 字节**。源目录内不含日志文件、不含 CSV、不含二进制。

### 3.2 符号链接 / Junction 检查

源目录递归 `find -type l` **空输出** → 归档范围内**无符号链接、无 Junction**，`cp -a` 未遇到跨路径的属性歧义，不存在"把 Junction 当普通文件复制"的情形。

> 说明：4B.7 曾记录的 `C:\Users\HQB\.marvis\…` 是**到 User 目录的 Junction**，它指向的正是本阶段源目录的父级链路；本阶段以 User 目录下的真实路径为源，未经由 Junction 访问，故不涉及。

### 3.3 54 个 CSV 是否在源目录内

| 检查项 | 结果 |
|---|---|
| 源目录内 `*.csv` | **0 个** |
| `/tmp/sim4b4_out` 下 CSV | **54 个**（AFTER 22 / BEFORE 22 / 顶层遗留 10） |

**结论：54 个 CSV 不在源资产范围内**，它们位于 WSL `/tmp/sim4b4_out`，属独立仿真输出目录，且 4B.7 已确认其哈希与场景覆盖。按本阶段授权，**如实报告为不在源资产范围，未搬入、未补造、未改动**。

### 3.4 目标目录冲突检查

| 对象 | 归档前状态 |
|---|---|
| `test_artifacts/` | **不存在** |
| `test_artifacts/OP-4D.4B/` | **不存在** |
| `test_artifacts/OP-4D.4B/host_sim/` | **不存在** |
| 工程根 `output/` | **不存在** |

⇒ 无任何同名文件，**不存在哈希冲突**，未发生覆盖、改名或自动选择。

---

## 4. 归档内容（步骤二）

### 4.1 分类数量

| 分类 | 数量 | 文件 |
|---|---|---|
| harness 源 | 1 | `harness.cpp` |
| 脚本 | 3 | `build_run.sh`、`summary4b4.py`、`analyze4b4.py` |
| stub 头文件 | 3 | `stub/Arduino.h`、`stub/esp_err.h`、`stub/driver/adc.h` |
| CSV | 0 | 不在源资产范围（见 §3.3） |
| **归档文件合计** | **7** | 总字节 **27932** |
| 目录 | 2 | `stub/`、`stub/driver/` |
| 附加元数据 | 1 | `ARCHIVE_MANIFEST.sha256`（563 B，不计入 7 个资产） |

### 4.2 归档后目标目录最终形态

```
test_artifacts/OP-4D.4B/host_sim/
├── ARCHIVE_MANIFEST.sha256      563 B   2026-11-24 20:54  (本阶段生成)
├── analyze4b4.py               2016 B   2026-11-24 17:03
├── build_run.sh                 950 B   2026-11-24 16:51
├── harness.cpp                19791 B   2026-11-24 17:05
├── summary4b4.py               1810 B   2026-11-24 17:10
└── stub/
    ├── Arduino.h               1085 B   2026-11-24 16:45
    ├── esp_err.h                351 B   2026-11-24 16:45
    └── driver/
        └── adc.h               1929 B   2026-11-24 16:45
```

mtime 与源逐一核对，**7/7 全部保留**（`cp -a` 生效）。

### 4.3 harness.cpp 源与副本一致性

| 对象 | 路径 | SHA256 | 字节 |
|---|---|---|---|
| 源 | 会话 `temp/host_sim/harness.cpp` | `a9cbfe51c9ea60f4b19b806ffb308bcdb281098864ec45e04f8927fda873a130` | 19791 |
| 副本 | `test_artifacts/OP-4D.4B/host_sim/harness.cpp` | `a9cbfe51c9ea60f4b19b806ffb308bcdb281098864ec45e04f8927fda873a130` | 19791 |

**逐字节相同**，且与 4B.7 调查报告记录的期望值一致。

---

## 5. 逐字节验证结果（步骤三）

### 5.1 三元组比对（相对路径 | 大小 | SHA256）

对源与目标各自递归生成 `相对路径|大小|SHA256` 三元组清单后 `diff`：

| 比对项 | 结果 |
|---|---|
| 文件三元组 `diff` | **无差异**（输出为空） |
| 目录结构 `diff` | **无差异**（输出为空） |
| 源 / 目标 文件数 | 7 / 7 |
| 源 / 目标 目录数 | 2 / 2 |
| 源 / 目标 总字节 | 27932 / 27932 |

### 5.2 全量哈希（归档副本实测）

| 相对路径 | SHA256 | 字节 |
|---|---|---|
| `harness.cpp` | `a9cbfe51c9ea60f4b19b806ffb308bcdb281098864ec45e04f8927fda873a130` | 19791 |
| `build_run.sh` | `e1076a9d1fb3a977006e1e3ffc44126052d32b94ce54e4d5e16861cbdbe7f655` | 950 |
| `summary4b4.py` | `26db8aa887a0038452f0a697a8339eb1c7dbf6d9438aa47776c5b59faf8fdfc5` | 1810 |
| `analyze4b4.py` | `75605eb200e9a0b66081062173e6f3ed569b621314f0ce577f616f310e016ba8` | 2016 |
| `stub/Arduino.h` | `a771b345343bce11487ed5bbe8f62bec7413d5057373bf5bb3414008b0141a7c` | 1085 |
| `stub/esp_err.h` | `6a985b321a8e01b6abba14f06bf45f6a62c87482537a6f1e28829e2e2153c52d` | 351 |
| `stub/driver/adc.h` | `6285af7e64ceb5325fd9c38b67b9f2d99d21bdc2872b1ef6eac67acbd17836c5` | 1929 |

四个已知文件的哈希与任务书给出的期望值**全部吻合**（`harness.cpp` `a9cbfe51…`、`build_run.sh` `e1076a9d…`、`summary4b4.py` `26db8aa8…`、`analyze4b4.py` 2016 B）。

### 5.3 manifest 反向校验

```
analyze4b4.py: OK        build_run.sh: OK        harness.cpp: OK
stub/Arduino.h: OK       stub/driver/adc.h: OK   stub/esp_err.h: OK
summary4b4.py: OK
```
`sha256sum -c ARCHIVE_MANIFEST.sha256` → **7/7 OK，退出码 0**。

> 判定不依赖 `cp` 退出码（`cp` 退出码亦为 0，但仅作辅助信息）：一致性结论完全由上述三元组 `diff` + `sha256sum -c` 双通道独立得出。

### 5.4 CSV 分组统计（存档参照，未归档）

| 分组 | 数量 | 位置 | mtime |
|---|---|---|---|
| AFTER | 22 | `/tmp/sim4b4_out/AFTER/` | 2026-11-24 17:05:45 |
| BEFORE | 22 | `/tmp/sim4b4_out/BEFORE/` | 2026-11-24 17:12:42 |
| 历史遗留（S1–S10，早期试跑） | 10 | `/tmp/sim4b4_out/` 顶层 | 2026-11-24 16:49:50 |
| **合计** | **54** | — | — |

未归档，原因见 §6。

---

## 6. 未归档文件及原因

| 对象 | 位置 | 数量 | 未归档原因 |
|---|---|---|---|
| 仿真输出 CSV | `/tmp/sim4b4_out/{AFTER,BEFORE}/*.csv` + 顶层 10 个 | 54 | **不在源资产范围**（源目录内 CSV 数 = 0）；任务明确要求不得自行搬入或补造；其清单与哈希已在 4B.7 报告 §6 全量记录，可另行追溯 |
| `/tmp` 辅助脚本副本 | `/tmp/build4b4.sh`、`/tmp/sum4b4.py`、`/tmp/an4b4.py` | 3 | 与归档件**逐字节相同**（`e1076a9d…`/`26db8aa8…`/`75605eb2…`），冗余副本，无需入库 |
| `/tmp` 源码备份目录 | `/tmp/op4d4b_bak`、`/tmp/op4d4b_bak2`、`/tmp/baseline_src` | 3 目录 | 为 `mic_adc.cpp/.h` 的历史副本，属源码类备份，不属于 host_sim 仿真资产 |
| `/tmp` 补丁脚本 | `/tmp/patch_d1.py` | 1 | D1 修复脚本，非仿真资产；且含改写源码动作，不应归档为测试资产 |
| 仿真二进制 | `/tmp/sim4b4_AFTER`、`/tmp/sim4b4_BEFORE` | 2 | 平台相关编译产物（Linux x86-64），可由 `build_run.sh` + 归档源码重新生成，非源资产；本阶段禁止编译故不重建 |
| 工程 `temp/` 内容 | `OP-4D.4B.4_report.md.bak_4b6`、`op4b1b`–`op4b1b5` | 6 项 | 与 4B.4 host_sim 资产无关（前者为报告回滚点，后者为更早阶段产物） |
| 会话 `temp/backup_b4/` | `mic_adc.cpp.bak`、`mic_adc.h.bak` | 2 | 源码备份，非仿真资产；且源码已在工程内受版本控制 |

**源目录内 7 个文件已 100% 归档，源目录无遗漏项。**

---

## 7. Junction 与 `/tmp` 辅助副本处理说明

1. **Junction**：源目录递归检查无符号链接/Junction，归档全程按普通文件逐字节复制，无跳过、无解引用替换。`C:\Users\HQB\.marvis` 虽为到 User 目录的 Junction，但本阶段源路径直接取自 User 目录真实路径，未穿过 Junction，故不产生重复副本或循环。
2. **`/tmp` 辅助副本**：仅作**交叉验证参照**使用（`build_run.sh` ↔ `/tmp/build4b4.sh`、`summary4b4.py` ↔ `/tmp/sum4b4.py`、`analyze4b4.py` ↔ `/tmp/an4b4.py` 三对哈希相同，进一步佐证归档件未被篡改）。**未复制、未移动、未删除** `/tmp` 下任何文件。
3. **源资产状态**：会话 `temp/host_sim/` 7 个文件、2 个目录**原样保留**，mtime 未变（仍为 16:45–17:10），归档为纯增量复制。

---

## 8. 复现限制

1. **`build_run.sh` 写死会话临时目录**：脚本第 12 行将 `ST` 硬编码为 `C:\Users\HQB\…\temp\host_sim`（会话级路径），第 13 行 `OUT=/tmp/sim4b4_out/$TAG`。归档副本**按任务要求未做任何修改**，因此直接以工程内归档目录执行仍需人工调整 `ST`（或将归档目录映射回原路径）。这是**已知限制，非缺陷修复项**，本阶段不加注释、不改内容。
2. **归档件只读引用原则**：后续复现应复制一份到工作目录后再按需修改，避免污染归档原件（归档件哈希以 `ARCHIVE_MANIFEST.sha256` 为准）。
3. **编译依赖**：`build_run.sh` 需 `g++ -std=gnu++17` 与 `-I …/stub`，源码取自 `$PROJ/firmware/esp32/src`；本阶段**未编译、未运行**，故归档的可用性未做运行时验证（仅做静态字节一致性验证）。

---

## 9. 已知审查限制（沿用 4B.5 / 4B.6 / 4B.7 结论，未因归档而改变）

| # | 限制 | 性质 |
|---|---|---|
| 1 | `harness.cpp` 采用 `#define private public`（73–75 行）白盒注入访问私有成员 → 观测行为在"仅可观测"意义下成立，但**不构成对外接口契约**，属白盒限定 | 中等（架构性） |
| 2 | **Q3 两条隔离分支离线零覆盖**：`_statOverflow` 未被注入 → overflow 隔离分支无数据；`_winMaxGapUs` 在 `harness.cpp:131` 每 tick 被置 0 → 真机 `>80ms` 判据无覆盖。归档不改变该事实 | P2（覆盖缺口） |
| 3 | `R_read` 为**应用消费速率**，不等于 DMA 生产速率；不得由 `R_read` 反推真实 ADC 采样率 | 结论边界 |
| 4 | "300ms 隔离结束"仅表示应用侧隔离逻辑到期，**不代表 DMA 队列已排空**；积压风险说明仍然成立 | 结论边界 |
| 5 | 4B.7 已记录：4B.4 §5 BEFORE 侧 5 项收敛值存在 +164 ms、S15 +136 ms 与现存 CSV 的残差，原始批次产物不可得 | P3（可对齐性） |
| 6 | 4B.4 §10 复现命令以工程根为基准不可执行（路径基准问题），归档不修正此表述 | P2（文档可用性） |

---

## 10. 声明

本阶段（OP-4D.4B.8）**未执行**以下任何动作：

- 未运行仿真、未执行 `build_run.sh`、未运行任何 Python 脚本（`summary4b4.py` / `analyze4b4.py` 均未运行）；
- 未编译（未调用 PlatformIO / g++ / cmake）；
- 未烧录、未复位、未串口交互、未做任何硬件操作；
- 未修改任何源码、历史报告（4B.4/4B.5/4B.6/4B.7）与仿真脚本；
- 未执行任何 Git 写操作（无 add/commit/checkout/reset/clean）；
- 未删除、未移动、未重命名、未覆盖任何原始资产；
- 未补造缺失文件、未伪造仿真数据、未修改 CSV。

---

## 11. 收尾基线复核表

| 对象 | 期望值 | 收尾实测值 | 结论 |
|---|---|---|---|
| `firmware/esp32/src/audio/mic_adc.cpp` | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` | 一致 |
| `firmware/esp32/src/audio/mic_adc.h` | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` | 一致 |
| `OP-4D.4B.4_report.md` | `30e104b923813c9fe69c461c507e786762e001290a915f1409e3ecfd0dbc1978` | `30e104b923813c9fe69c461c507e786762e001290a915f1409e3ecfd0dbc1978` | 一致 |
| `OP-4D.4B.5_review.md` | `abecf5029588f70840e966a97fcab79329b16a71ed8044e63a8956d9b421bd01` | `abecf5029588f70840e966a97fcab79329b16a71ed8044e63a8956d9b421bd01` | 一致 |
| `OP-4D.4B.6_report.md` | `b3b8053b5bec74c4d991710c8b9a741f6eff2527d22afa3d65f73157d9fbf0c4` | `b3b8053b5bec74c4d991710c8b9a741f6eff2527d22afa3d65f73157d9fbf0c4` | 一致 |
| `OP-4D.4B.7_investigation.md` | `395674af40bfc3b56f11a2fd3df7d1734669b98f37dd91b6ec5c79e3afd00221` | `395674af40bfc3b56f11a2fd3df7d1734669b98f37dd91b6ec5c79e3afd00221` | 一致 |
| 会话 `temp/host_sim/harness.cpp` | `a9cbfe51c9ea60f4b19b806ffb308bcdb281098864ec45e04f8927fda873a130` | `a9cbfe51c9ea60f4b19b806ffb308bcdb281098864ec45e04f8927fda873a130` | 一致（源未动） |

**补充说明（`git status --porcelain` 只读核对）**：仓库当前仍处于"工作区有未提交改动"的既存状态（`M firmware/esp32/src/audio/mic_adc.cpp`、`M …/mic_adc.h` 等 12 项已跟踪文件 + 多份历史报告为 `??` 未跟踪）。该状态自 4B 系列开始前即存在，**本阶段未新增、未变更任何 Git 状态**：`mic_adc.cpp/.h` 的 `M` 标记对应其**哈希与归档前完全一致**，证明本阶段仅读取、未触碰。`test_artifacts/` 作为新目录出现在未跟踪列表中，属本阶段合法新增资产目录，未执行 `git add`/`commit` 等任何写操作。

---

## 12. 完成判据与判定

| 判据 | 要求 | 实际 | 结果 |
|---|---|---|---|
| 源目录实测存在并递归列入清单 | 是 | 7 文件 / 2 目录 / 27932 B 全部记录 | 满足 |
| 54 个 CSV 归属如实报告 | 是 | 源内 0，`/tmp` 54，明确声明不在归档范围 | 满足 |
| 目标冲突检查 | 无冲突或按要求停止 | 目标三级目录均不存在，无同名、无覆盖 | 满足 |
| 完整复制、保留结构与内容 | 是 | 文件/目录三元组 `diff` 无差异，mtime 7/7 保留 | 满足 |
| 逐字节 SHA256 验证 | 逐文件 | 7/7 一致，manifest `-c` 7/7 OK | 满足 |
| 生成 ARCHIVE_MANIFEST.sha256 | 相对归档根 | 7 行，全量覆盖，可 `-c` 校验 | 满足 |
| 生成归档报告 | 是 | 本文件（工程根 + output 副本） | 满足 |
| 源资产未改动 | 是 | 源 7 文件哈希与 mtime 未变 | 满足 |
| 源码与历史报告未改 | 是 | 复核表全一致 | 满足 |
| 未执行仿真/编译/烧录/硬件 | 是 | 见 §10 声明 | 满足 |

### 判定：**PASS**

**依据**：7/7 个源资产完整入档，逐字节 SHA256 与大小、相对路径三元组双通道校验全部一致；`ARCHIVE_MANIFEST.sha256` 反向校验 7/7 OK；源资产与源码、四份历史报告哈希均未变化；未发生任何覆盖、移动、删除或补造。唯一未入档对象（54 个 CSV、`/tmp` 辅助副本、仿真二进制、源码备份）均有明确归属与排除理由，不构成缺口。

**本阶段在此停止，等待人工审核。未开始 OP-4D.5。**
