# OP-4D.4B.7 只读调查报告：`temp/host_sim/` 目录归属核查与 CSV 可复算性验证

| 项目 | 内容 |
|---|---|
| 阶段 | OP-4D.4B.7（只读调查，不修复） |
| 执行日期 | 2026-11-24（本地时区 UTC+0900） |
| 工程根 | `/home/hqb/projects/esp32-voice-ai` |
| 主机 | Windows 11 (Build 26300) + WSL2 Linux，根文件系统 `ext4`，设备 `/dev/sdd` |
| 本轮唯一写入文件 | 本文件 `OP-4D.4B.7_investigation.md` |
| 合规声明 | 未重建 `host_sim`、未编译、未运行仿真、未修改任何报告/源码/脚本/CSV/配置、未执行 Git 写操作、未做烧录/复位/串口/NVS 操作、未删除或移动任何文件 |
| 结果状态 | 调查完成，停止等待人工审核 |

---

## 1. 结论摘要（TL;DR）

1. **`temp/host_sim/` 并未消失，也未发生清理事件。** 该目录自始至终位于 **Marvis 会话工作目录的 `temp/`** 下（`.../workspace/conv_90eba22dc5de40a799cdc140e81f6ced/temp/host_sim/`），而非工程根的 `temp/`。工程根 `temp/` 下从未存在过 `host_sim`（`git ls-files temp` 为空，工程 `temp/` 现有 6 个条目：`OP-4D.4B.4_report.md.bak_4b6`、`op4b1b`、`op4b1b2`、`op4b1b3`、`op4b1b4`、`op4b1b5`）。
2. **三个目标文件全部在册且哈希可核。** `harness.cpp`、`build_run.sh`、`summary4b4.py` 均存在于会话 `temp/host_sim/`，另在 `/tmp` 找到 2 个**逐字节相同**的等价副本（`/tmp/build4b4.sh`、`/tmp/sum4b4.py`）与 1 个 `analyze4b4.py` 等价副本（`/tmp/an4b4.py`）；`harness.cpp` **无第二份副本**，只有会话 `temp/host_sim/` 一份物理副本（经 `.marvis` Junction 访问为同一物理文件，File ID 相同）。
3. **`/tmp/sim4b4_out` 下 54 个 CSV 全部在位且已全部取 SHA256。** 构成：`AFTER/` 22 个（17:05:45）+ `BEFORE/` 22 个（17:12:42）+ 顶层旧一轮遗留 10 个（16:49:50，仅 S1–S10）。22 场景覆盖完整（S1–S12、S13p0/250/500/750、S14p0/250/500/750、S15、S16）。
4. **15 次快速跟随可 100% 独立复算。** 判据 `trend_clear_reason == "快速跟随生效-清零"`：AFTER 合计 **15 次**（15 个阶跃类场景各 1 次），BEFORE 合计 **0 次**，与 4B.5/4B.6 声明的"15 次"完全一致。
5. **22 场景可独立复算，但两侧吻合度不对称**：AFTER 侧 12 项收敛时间**全部精确复现**（误差 ≤1 ms）；BEFORE 侧 12 项中 6 项精确、**6 项存在系统性偏移**（升速类 S3/S14p0/S14p250/S14p500/S14p750 残差恒为 +164 ms，S15 为 +136 ms），`fs_est` 与 `fs_applied` 两种口径均无法弥合，指向**报告定稿值与现存 BEFORE CSV 来自不同运行批次**（详见 §8.3）。
6. **目录生命周期的"原因"归类**：属"**路径基准误读**"（报告以相对路径 `temp/host_sim/` 指代会话工作目录下的子目录），已由 3 类独立证据证实；不涉及移动/清理/临时目录失效。因此本轮**不适用**"原因无法确认"的兜底表述，但 §9.4 已列出**仍无法确认**的次生问题。
7. **4B.5 的同源 harness 审查结论现在可以现场复核**（`harness.cpp:131` 精确命中 `m._winMaxGapUs = 0u;`，`#define private public` 位于 73–75 行），Q3/Q4/Q6 的原判依然成立；仅"引用行号 74-76"存在 ±1 行偏差（`#undef private` 实际在 75 行）。

---

## 2. 执行基线与合规控制

### 2.1 只读手段

| 类别 | 使用方式 |
|---|---|
| 文件读取 | `ls` / `find` / `stat` / `cat` / `head` / `sed -n` / `grep` / `sha256sum` / `file`（全部只读） |
| 数据统计 | Python 3.12 只读脚本（`csv.DictReader` 读 CSV 后打印，未写任何文件） |
| 系统信息 | `findmnt` / `systemctl is-enabled` / `ls /etc/tmpfiles.d` / `stat` 时间戳 |
| 未使用 | 编译器、链接器、仿真二进制、`git` 写命令、任何烧录/串口工具、任何 `mv/rm/cp/chmod` |

### 2.2 涉及的关键路径

```
工程根        /home/hqb/projects/esp32-voice-ai
会话工作目录  C:\Users\HQB\AppData\Roaming\Tencent\Marvis\User\oAN1i2dgrKQsqQ1tVbNPeSmerh10\workspace\conv_90eba22dc5de40a799cdc140e81f6ced
会话 temp     <会话工作目录>\temp
仿真输出      /tmp/sim4b4_out/{AFTER,BEFORE}/*.csv
持续可访问别名 C:\Users\HQB\.marvis（→ 上述 User 目录的 Junction）
```

---

## 3. 基线哈希核对（调查开始 / 收尾各一次）

### 3.1 源码基线

| 文件 | 期望 SHA256 | 调查开始 | 收尾复核 | 判定 |
|---|---|---|---|---|
| `firmware/esp32/src/audio/mic_adc.cpp` | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` | 一致 | `1890d457…ba6a` | **未变化** |
| `firmware/esp32/src/audio/mic_adc.h` | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` | 一致 | `dc2b3671…e59d` | **未变化** |

### 3.2 报告基线

| 文件 | SHA256（全 64 位） | 大小 / mtime |
|---|---|---|
| `OP-4D.4B.4_report.md` | `30e104b923813c9fe69c461c507e786762e001290a915f1409e3ecfd0dbc1978` | 31550 B / 2026-11-24 19:15:05 |
| `OP-4D.4B.5_review.md` | `abecf5029588f70840e966a97fcab79329b16a71ed8044e63a8956d9b421bd01` | 2026-11-24 18:11:04 |
| `OP-4D.4B.6_report.md` | `b3b8053b5bec74c4d991710c8b9a741f6eff2527d22afa3d65f73157d9fbf0c4` | 2026-11-24 19:21:38 |

三项哈希与 4B.6 收尾记录一致，本轮未改动。

### 3.3 目标文件哈希

| 文件 | SHA256（全 64 位） | 大小 | mtime |
|---|---|---|---|
| `temp/host_sim/harness.cpp` | `a9cbfe51c9ea60f4b19b806ffb308bcdb281098864ec45e04f8927fda873a130` | 19791 B | 2026-11-24 17:05:31 |
| `temp/host_sim/build_run.sh` | `e1076a9d1fb3a977006e1e3ffc44126052d32b94ce54e4d5e16861cbdbe7f655` | 950 B | 2026-11-24 16:51:13 |
| `temp/host_sim/summary4b4.py` | `26db8aa887a0038452f0a697a8339eb1c7dbf6d9438aa47776c5b59faf8fdfc5` | 1810 B | 2026-11-24 17:10:37 |
| `temp/host_sim/analyze4b4.py` | `75605eb200e9a0b66081062173e6f3ed569b621314f0ce577f616f310e016ba8` | 2016 B | 2026-11-24 17:03:43 |

（`temp` 前缀指会话工作目录下的 `temp`，下同。）

---

## 4. 搜索范围与实际执行的只读命令

| # | 范围 | 命令要点 | 结果 |
|---|---|---|---|
| 1 | 工程根全树 | `find /home/hqb/projects/esp32-voice-ai -name 'harness.cpp' -o -name 'build_run.sh' -o -name 'summary4b4.py'` | 0 命中 |
| 2 | `/home/hqb` 全用户目录 | 同上 + `*host_sim*` | 0 命中（仅无关 opentracing stub） |
| 3 | 工程 `temp/` 递归 | `find temp -maxdepth 3`、`ls -la temp` | 无 `host_sim`、无 `backup_b4`；仅 6 个条目：`OP-4D.4B.4_report.md.bak_4b6`、`op4b1b`、`op4b1b2`–`op4b1b5` |
| 4 | 工程 `output/` `backups/` `build/` | `ls -d` | 均不存在 |
| 5 | Git 索引（只读） | `git ls-files temp` | 空 → `temp/` 全部内容均未纳入版本控制 |
| 6 | 会话 `temp/` | `find ... -type f -printf` | 命中 `host_sim/`、`backup_b4/` |
| 7 | `C:\Users\HQB\.marvis` | `stat` + File ID 比对 | 到 User 目录的 **Junction**；`host_sim/harness.cpp` File ID 双方均为 `0x590000000d8de3` → 同一物理文件 |
| 8 | `/tmp` 全目录 | `ls -a`、`find -maxdepth 1`、`grep -l 'harness\|快速跟随生效\|S13p750'` | 命中 `build4b4.sh`、`sum4b4.py`、`patch_d1.py`（后者为 D1 补丁脚本，不含 harness 源码） |
| 9 | Documents | `Documents`、`Documents/esp32-voice-ai-reports`（含 `4B4-wsl-root`） | 仅历史报告副本（如 `OP-4D.4B.4_report.md` `afc416bf…`），**无任何 host_sim 文件** |
| 10 | 备份归档 | `*.tar` `*.tar.gz` `*.zip` `*.7z` `*.bak` 全盘 `find` | 无含 harness 的归档；仅有源码级 `.bak`（`backup_b4/mic_adc.cpp.bak`、`.h.bak`） |
| 11 | Shell 历史 | `grep -n 'host_sim\|sim4b4\|rm -rf\|mv ' ~/.bash_history` | 无记录（历史为空/不含相关命令） |
| 12 | 回收站 | 会话 `temp` 与 `/tmp` 下 `.Trash*`、`$Recycle.Bin` | 无相关条目 |

---

## 5. 三个目标文件的副本清单

### 5.1 `harness.cpp`（唯一物理副本）

| # | 路径 | 大小 | mtime | SHA256 | 性质 |
|---|---|---|---|---|---|
| 1 | `<会话temp>\host_sim\harness.cpp` | 19791 | 17:05:31 | `a9cbfe51…a130` | **正本（唯一）** |
| 1' | `C:\Users\HQB\.marvis\…\temp\host_sim\harness.cpp` | 19791 | 17:05:31 | 同上 | Junction 别名，**非独立副本**（File ID 相同） |

结论：`harness.cpp` 全盘仅 1 份物理副本，**无可替代的独立备份**。其内容包含 22 场景全量定义（`harness.cpp:305–410`）、白盒注入 `#define private public`（73–75 行）、`_winMaxGapUs = 0u`（131 行）。

### 5.2 `build_run.sh`（1 份正本 + 1 份等价副本）

| # | 路径 | 大小 | mtime | SHA256 | 性质 |
|---|---|---|---|---|---|
| 1 | `<会话temp>\host_sim\build_run.sh` | 950 | 16:51:13 | `e1076a9d…f655` | 正本 |
| 2 | `/tmp/build4b4.sh` | 950 | 16:49 前 | `e1076a9d…f655` | **逐字节相同**的可用副本 |

脚本关键内容（现场读取）：`ST=` 直接硬编码会话 `temp/host_sim` 绝对路径（第 12 行），`OUT=/tmp/sim4b4_out/$TAG`（13 行），`cd "$PROJ"`（18 行），编译命令 `g++ -std=gnu++17 -O2 -Wall -Wextra -I "$SRC" -I "$ST/stub" "$ST/harness.cpp" "$SRC/mic_adc.cpp" -o "$BIN"`（21–26 行）——**脚本自包含，与调用时的 cwd 无关**。

### 5.3 `summary4b4.py`（1 份正本 + 1 份等价副本）

| # | 路径 | 大小 | mtime | SHA256 | 性质 |
|---|---|---|---|---|---|
| 1 | `<会话temp>\host_sim\summary4b4.py` | 1810 | 17:10:37 | `26db8aa8…dfc5` | 正本 |
| 2 | `/tmp/sum4b4.py` | 1810 | — | `26db8aa8…dfc5` | **逐字节相同** |

附带：`analyze4b4.py`（2016 B，`75605eb2…6ba8`）与 `/tmp/an4b4.py` 哈希相同，亦为等价副本。

### 5.4 副本可得性判定

- **可完全重建的实验资产**：`build_run.sh`、`summary4b4.py`、`analyze4b4.py`（均有逐字节相同副本）、`stub/` 三个头文件（`Arduino.h`、`esp_err.h`、`driver/adc.h`，均只有 1 份）。
- **单点资产**：`harness.cpp`（唯一），一旦该物理文件丢失，22 场景定义与 `_statSamples`/`_winMaxGapUs` 注入逻辑将无法逐字节恢复，只能凭 CSV 反推场景参数。

---

## 6. `/tmp/sim4b4_out` 54 个 CSV 清单与哈希

### 6.1 数量与时序

| 位置 | 数量 | mtime | 说明 |
|---|---|---|---|
| `/tmp/sim4b4_out/AFTER/` | 22 | 2026-11-24 17:05:45 | 修复后（D1 生效） |
| `/tmp/sim4b4_out/BEFORE/` | 22 | 2026-11-24 17:12:42 | 修复前（4B.2 原始备份） |
| `/tmp/sim4b4_out/`（顶层） | 10 | 2026-11-24 16:49:50 | 早期试跑遗留，仅 S1–S10，**不属于 22 场景正式集** |
| **合计** | **54** | — | — |

旁证：`/tmp/sim4b4_AFTER`、`/tmp/sim4b4_BEFORE` 两个二进制 mtime 分别为 17:05:45、17:12:42，与 CSV 生成时刻一致；CSV 时刻晚于 `harness.cpp` 末次修改（17:05:31），时序自洽。

### 6.2 AFTER 22 个（mtime 均 17:05:45）

| 场景 | 字节 | SHA256 |
|---|---|---|
| S1 | 13769 | `ba3e8c5ab07b68675dee33789bf435eaca8506f5db6a35f6ba2e11d1cbec18f0` |
| S2 | 8985 | `6511fd047e7b9c8ec72413c03157439a108bae1bb4110a82a45e26e0c831103d` |
| S3 | 13595 | `3a35fbb0c7e670ef39a3b5a508744c4105d8e5a967912786da99a5aab17fdf2d` |
| S4 | 5226 | `e6c8636bfd134a1865f97f464ac2c44ef15e445e1990e3de792795349e7d4a2f` |
| S5 | 13699 | `a85fbb61b920765cb2f4eeb7b3e01768100d1fa45334d0f4407454deea9e2781` |
| S6 | 13861 | `25bbf01c105b4e2166d4688017e0bf5e42e5c2363830c200fe377da84d754f8e` |
| S7 | 13661 | `e2dde8d4b1584f03aedac741cc408ecedcb1760fb132aa39a447acb85080d388` |
| S8 | 13835 | `d0a5a919d5533fcd6d24706b782351b3276e30cf7ce93658be9ff861a2a66e50` |
| S9 | 15254 | `61e1be5ba475ad398171e1d27479f5fd04435be45f5141e28ad760ce2d436560` |
| S10 | 19542 | `945084c041522832f7b00c13e65883f234716dd00663ae8032a6a05b7c5b0b30` |
| S11 | 5564 | `bf88c101dc31be6226a58c65ecb8e029195422a82cb0ea2aa3ec40361b91ee90` |
| S12 | 7437 | `70e21208a438350952ced9802505fb6c454edaedf558501ec1e45f59a50e8e47` |
| S13p0 | 5153 | `2d090d22949207930d2fa99dd3b7ccb98e5cded6ddaa54b66ed4ce2e28d67fa0` |
| S13p250 | 5279 | `1b95937a9f3fdf2383b267a2c13a2820f2e5e74e6d8d6256a3329e30b9c6b68f` |
| S13p500 | 5390 | `2048be5570a43378b09dab201942e676098550bd43ac8877079e46b78ba59298` |
| S13p750 | 5500 | `bff26431137bc9ae9ffe8dedccdbc7a783a31e845d7150632fa9f8f1c2f079c5` |
| S14p0 | 6129 | `44e9010c25a5cc510cd82c782a2a1f50ed2093d7853aa741edf9a8dd85905408` |
| S14p250 | 6019 | `89761e960e546df93b03f47625968d5b43810214e2419982081d87d4248bfba6` |
| S14p500 | 5909 | `efc02047ee2b1760e5580ea09cc90635e803a4ea5efe10a79d912ee9bd3c82e5` |
| S14p750 | 5815 | `ef5842244af349efdf2f517f632d04f7e933030aebe830c79ce8a80c4a6abe56` |
| S15 | 7408 | `51d99ee304c9880107735bc5501cec89de93d9083c0df67a848694fd38ad5c14` |
| S16 | 6170 | `125d8af3695bcfc8655098ac3827d7a8d516acecfda689e7a02bec848da14b2e` |

### 6.3 BEFORE 22 个（mtime 均 17:12:42）

| 场景 | 字节 | SHA256 |
|---|---|---|
| S1 | 14380 | `b250102ac198879d0fa311c595156f17aa44d97b3e4aafa606a5f3095a46680e` |
| S2 | 9576 | `54d2d086bdf5f3167c424488c770be32ff9b305687f1d41dfc972c8261041cf1` |
| S3 | 14175 | `615ef4f99c1554e8909bdb4fdae167efc6a5e781ede7bf212f35f708399dac87` |
| S4 | 5452 | `06855dc8be69d8496afd37d50186b429196106a984dd976f4980c7b7ee297c3d` |
| S5 | 14180 | `b8ab92d935f101d5e46a88431fc312e8adac5b789d9f55b72268c9cb0e399a4b` |
| S6 | 14017 | `71b6bef5aa2b04840e43f227ff0ae987c14a0d976f1e298af8671fe7af4e7673` |
| S7 | 13817 | `fc4a2a9294295a33eb5ad127c3abf56e392d72794ad3b07e1e6d4cff6babea31` |
| S8 | 14334 | `85d12c0e785317876531e5a798d446cc20fe1906e7c344437989935337b2f79c` |
| S9 | 15254 | `61e1be5ba475ad398171e1d27479f5fd04435be45f5141e28ad760ce2d436560` |
| S10 | 20056 | `5cf083ff1aa8da21d8e10b2ca5b9c066b178762eb173748b7135e4cf9d9765ea` |
| S11 | 6013 | `47fd3e6768623fd3ab21cabcc257d790e453808d9987acd93155d922334b81ee` |
| S12 | 7818 | `767fa3136b8e648f158e0304076d82aa13fc13cf7999a59a87a1c4b90b53be47` |
| S13p0 | 5436 | `d02ebaa723fe60b06e6758718fdc75bbe7be3bbe30d9a21f7b4a574c8ccaafd8` |
| S13p250 | 5551 | `c68fe0f8ef9c484ca196b2d3fd7fd069fba297fd0f822a081f70aa66bf5ff806` |
| S13p500 | 5667 | `191157f8b1115f818f279bf180d5072fa15ab1b6a55798c897cf44a61738a3ff` |
| S13p750 | 5782 | `72f8a9e49608b6b2f9d7f9125032ed08f27f0dbccd8a27543747bf5d53e4d591` |
| S14p0 | 6436 | `eded2084aabd91ad604c4522fcc24b5b0ba5e039143dfd9420d23c84f4c79dbe` |
| S14p250 | 6323 | `b3142bc23d3f917da9d3218765fc309eab62c0931cba1bd86dc6d980dbe6f2be` |
| S14p500 | 6209 | `f91c574a3ed0621303ea821142bc8cc2bc47d4ece4cb1a120bf7e26c007a4bee` |
| S14p750 | 6095 | `3cf786f9b6d5eb84842c7ec07ae56e3772876c64163c73a6985ce17ec5b7d176` |
| S15 | 7695 | `e5056dbd01e10fa071d2ecca90d8a551c48a1fd235529be48299c4d3dda953ce` |
| S16 | 6466 | `c96033b22b8c7594c8dae9faa727cfec4f0650e06e679b64979eb800f7b65046` |

**交叉验证点**：`S9`（全程 stall）在 AFTER/BEFORE 两侧哈希**完全相同**（`61e1be5b…6560`）。这与"S9 无速率窗口、代码差异不参与该场景"的预期一致，是 CSV 未被错配/未被人为改写的独立佐证。

### 6.4 顶层遗留 10 个（mtime 均 16:49:50）

| 场景 | 字节 | SHA256 |
|---|---|---|
| S1 | 13521 | `06c6c584789bad9d77ba28b257165f1e007e07a88e70925a68c6b43c6b6bd845` |
| S2 | 8725 | `c17285f174813d84c6a0ea6f6a89936020a6f74710d83439b3073422613b1275` |
| S3 | 13244 | `372e69d6afb1133101b0b957898be4c59f3cd1deda8e6ead324734b635e1e829` |
| S4 | 5132 | `d198769d8ed97bd5a702a837e106592d728e73730362ff3fb9ef54da54f03907` |
| S5 | 13218 | `589733ef03ae84b06c970873e73bec0b1d8e6084fe51a68e3e9359fadc7690c0` |
| S6 | 13311 | `97a1cf31b97eab37fd113663969e34a878e05dfc250d961161270d945119cd6c` |
| S7 | 13413 | `d2e83e15731768729edb7fd962571e50d87701d097697bee2adc0298a767cde2` |
| S8 | 11633 | `1d76ea2b8d0914fa88c9981efbc99c6761455b43e000922d2b8b5d6410d553e9` |
| S9 | 310 | `7def9eac198b4b3871d1457912aeec69366c9f0571e964770f1ab850511b7ed9` |
| S10 | 16393 | `26634db2096754f9c4b516041e52807aa3989787f55b94f84571263609be6125` |

说明：顶层 S9 仅 310 B（只有 1 行左右），为早期试跑时 stall 场景未产生窗口事件所致，与正式集 `AFTER/S9`（15254 B，150 DROP 行）不同源，**不可用于复算**。

---

## 7. 场景覆盖与 15 次快速跟随复算

### 7.1 覆盖表（判据：`trend_clear_reason == "快速跟随生效-清零"`；`maxTrendCnt` 取 `max(trend_cnt)`）

| 场景 | AFTER fastFollow | AFTER maxTrend | AFTER WIN/DROP | BEFORE fastFollow | BEFORE maxTrend | BEFORE WIN/DROP |
|---|---|---|---|---|---|---|
| S1 | 0 | 1 | 121/2 | 0 | 0 | 121/2 |
| S2 | **1** | 2 | 80/2 | 0 | 0 | 80/2 |
| S3 | **1** | 2 | 120/2 | 0 | 0 | 120/2 |
| S4 | 0 | 1 | 44/2 | 0 | 0 | 44/2 |
| S5 | **1** | 2 | 120/2 | 0 | 0 | 120/2 |
| S6 | 0 | 1 | 116/8 | 0 | 0 | 116/8 |
| S7 | 0 | 1 | 118/4 | 0 | 0 | 118/4 |
| S8 | 0 | 2 | 121/2 | 0 | 0 | 121/2 |
| S9 | 0 | 0 | 0/150 | 0 | 0 | 0/150 |
| S10 | 0 | 1 | 118/56 | 0 | 0 | 118/56 |
| S11 | **1** | 2 | 49/2 | 0 | 0 | 49/2 |
| S12 | **1** | 2 | 63/4 | 0 | 0 | 63/4 |
| S13p0 | **1** | 2 | 44/2 | 0 | 0 | 44/2 |
| S13p250 | **1** | 2 | 45/2 | 0 | 0 | 45/2 |
| S13p500 | **1** | 2 | 46/2 | 0 | 0 | 46/2 |
| S13p750 | **1** | 2 | 47/2 | 0 | 0 | 47/2 |
| S14p0 | **1** | 2 | 53/2 | 0 | 0 | 53/2 |
| S14p250 | **1** | 2 | 52/2 | 0 | 0 | 52/2 |
| S14p500 | **1** | 2 | 51/2 | 0 | 0 | 51/2 |
| S14p750 | **1** | 2 | 50/2 | 0 | 0 | 50/2 |
| S15 | **1** | 2 | 64/2 | 0 | 0 | 64/2 |
| S16 | **1** | 2 | 53/2 | 0 | 0 | 53/2 |
| **合计** | **15** | — | — | **0** | — | — |

### 7.2 关键结论

- **AFTER 合计 15 次**，分布于 15 个阶跃/趋势类场景（S2、S3、S5、S11、S12、S13p0/250/500/750、S14p0/250/500/750、S15、S16），每场景恰 1 次；
- **BEFORE 合计 0 次**，符合"D1 修复前无快速跟随路径"的预期；
- 覆盖完整性：22 个场景在两侧均为 22 个 CSV，S1–S12 各 1 个、S13/S14 各 4 相位、S15/S16 各 1 个，**无缺失、无重复**；
- Q3 零覆盖声明可从 CSV 侧间接确认：全部 CSV 的 `fs_clamp` 与隔离原因中**未出现 overflow 相关分支**（`_statOverflow` 无注入），且 `_winMaxGapUs` 恒为 0（`harness.cpp:131`），故两条隔离分支确无数据覆盖。

---

## 8. 22 场景与 15 次触发能否从 CSV 独立复算

### 8.1 结论

- **15 次快速跟随：可以，且已精确复算为 15 次（§7）。**
- **22 场景收敛时间：可以复算，但两侧吻合度不对称** —— AFTER 12/12 精确；BEFORE 6/12 精确、6 项存在系统性残差。

### 8.2 复算方法（可复用）

```
判据：自阶跃时刻 t_step 起，首个满足 |fs_est - target| / target <= 1.50% 的 t_ms，取 (t_ms - t_step)
参数：t_step / target 取自 harness.cpp:305-410 场景表
      S2 (5000, 13192)   S3 (8000, 50000)
      S13p0/250/500/750 (5000/5250/5500/5750, 13192)
      S14p0/250/500/750 (5000/5250/5500/5750, 50000)
      S15 (5000, 60000)  S16 (5000, 20000)
数据：/tmp/sim4b4_out/{AFTER,BEFORE}/<场景>.csv 的 t_ms / fs_est 两列
```

### 8.3 复算结果与残差

| 场景 | AFTER 复算 | AFTER 报告(§5) | 判定 | BEFORE 复算 | BEFORE 报告(§5) | 判定 | 残差 |
|---|---|---|---|---|---|---|---|
| S2 | 2434 | 2434 | 精确 | 9434 | 9434 | 精确 | 0 |
| S3 | 572 | 572 | 精确 | 2374 | 2210 | 偏大 | **+164** |
| S13p0 | 2434 | 2434 | 精确 | 未收敛 | 未收敛 | 一致 | — |
| S13p250 | 2108 | 2108 | 精确 | 未收敛 | 未收敛 | 一致 | — |
| S13p500 | 2402 | 2402 | 精确 | 未收敛 | 未收敛 | 一致 | — |
| S13p750 | 2076 | 2076 | 精确 | 未收敛 | 未收敛 | 一致 | — |
| S14p0 | 574 | 574 | 精确 | 2376 | 2212 | 偏大 | **+164** |
| S14p250 | 642 | 642 | 精确 | 2280 | 2116 | 偏大 | **+164** |
| S14p500 | 576 | 576 | 精确 | 2378 | 2214 | 偏大 | **+164** |
| S14p750 | 638 | 638 | 精确 | 2276 | 2112 | 偏大 | **+164** |
| S15 | 580 | 580 | 精确 | 1946 | 1810 | 偏大 | **+136** |
| S16 | 1574 | 1574 | 精确 | 6900 | 6900 | 精确 | 0 |

**残差分析（重要）**

1. 5 项残差恒为 **+164 ms**，恰等于 `8192 / 50000 Hz = 163.84 ms`（50000 Hz 下一个采样窗口的时长）；S15 残差 **+136 ms**，恰等于 `8192 / 60000 Hz = 136.5 ms`（60000 Hz 窗口时长）。残差非随机、且与阶跃后首个窗口时长严格对应，说明**报告值与现存 CSV 的起算口径/运行批次不同**。
2. 已排除"口径"解释：对同一批 BEFORE CSV 分别用 `fs_est` 与 `fs_applied` 复算，`fs_applied` 结果为 S3 2374、S14p0 2376、S14p250 2608、S14p500 2378、S14p750 2604、S15 2628，**与报告值更远**，故 6 项失配不是 est/applied 差异造成（只有 AFTER 侧 est/applied 完全等价）。报告 §5 使用的判据文字表述为 `fs_est`（`OP-4D.4B.4_report.md` §5 判据说明），与 AFTER 复算完全吻合，进一步支持"BEFORE 数值来自另一次运行"。
3. 时序旁证：`BEFORE/` 全目录 mtime 为 **17:12:42**，晚于 `summary4b4.py` 末次修改（17:10:37），而 4B.4 报告定稿 mtime 为 17:20。即 BEFORE 侧在报告出具前被**重跑过一次**，现存 CSV 是重跑结果，报告升速类数值可能保留了重跑前的旧值。
4. **性质判定**：属**统计数字与现存原始数据不完全可对齐**（P3 级、仅限 BEFORE 侧升速场景），不影响 AFTER 侧任何结论（AFTER 12/12 精确复现，含 15 次快速跟随）。**本轮只记录、不修改报告**，是否修订由人工决定。

### 8.4 其他可从 CSV 独立确认的结论

- 趋势链最大长度：AFTER 在 16 个场景达到 `maxTrendCnt=2`，BEFORE 全部为 0 —— 与"D1 修复建立趋势链"一致；
- S4 的 `maxTrendCnt` 实测为 **1**（非注释所称 1→2→3），现场确认 4B.5 Q4 的 P3 结论仍然成立；
- 末态值（`fs_raw`/`fs_est`/`fs_applied`）齐全，可用于独立核对报告的末态表。

---

## 9. `temp/host_sim/` "消失"原因与证据等级

### 9.1 结论

**不是消失，而是路径基准误读（已证实）。** `host_sim` 是 Marvis 会话工作目录 `temp/` 的子目录，报告中的 `temp/host_sim/` 是以**会话工作目录**为基准写成的相对路径；后续阶段（4B.5、4B.6）以**工程根**为基准解读，因而得出"目录不存在/已丢失"的错误判断。

### 9.2 支持证据（3 类独立证据，互不依赖）

| 证据 | 内容 | 强度 |
|---|---|---|
| E1 文件存在性 | 会话 `temp/host_sim/` 内 7 个文件全在，mtime 16:45:17–17:10:37，与 4B.4 执行窗口（16:45–17:20）严格吻合 | 已证实 |
| E2 脚本自证 | `build_run.sh:12` 将 `ST` 硬编码为会话 `temp/host_sim` 绝对路径，第 18 行 `cd "$PROJ"`；即脚本自身与被测源码均按会话 `temp` 定位，与工程 `temp` 无关 | 已证实 |
| E3 工程侧反向证据 | `git ls-files temp` 为空（`temp/` 从未纳入版本控制）；工程 `temp/` 现有 **6 个条目**（1 个 4B.6 备份 + 5 个 `op4b1b*` 目录），无 `host_sim`、无 `backup_b4`；`bash_history` 无 `mv`/`rm`/`host_sim` 记录；`/tmp`、回收站、备份归档均无 `host_sim` 痕迹 → **不存在"从工程 temp 被移走/删除"的过程** | 已证实 |
| 补充 | `C:\Users\HQB\.marvis\…\temp\host_sim\harness.cpp` 与 User 目录下同一文件 File ID 均为 `0x590000000d8de3`，说明"两处存在"实为同一物理文件（Junction），可排除"复制后被删除"的情形 | 已证实 |

### 9.3 归类（按任务要求四选一）

| 候选原因 | 判定 |
|---|---|
| 被移动 | **否**（无 `mv` 记录；File ID 指向唯一物理位置） |
| 被清理/删除 | **否**（无删除记录；`/tmp` 与回收站无痕迹；相关文件 mtime 保持原始执行期） |
| 临时目录失效 | **否**（`/tmp` 全程有效，见 §10；且目标文件不在 `/tmp`） |
| 从未存在于工程 `temp` | **是（已证实）** — 正确表述：目录自始位于会话 `temp`，报告的相对路径基准为会话工作目录 |

### 9.4 仍无法确认的次生问题（如实声明）

1. 4B.4 撰写时是否有意省略绝对路径（写作习惯）还是笔误，**无法确认**（无对应草稿或会话记录留存可查）。
2. Marvis 会话 `temp` 目录的保留周期（是否会在会话归档后被清理）**无法确认** —— 该策略不在本机可读配置内；若被清理，`harness.cpp`（唯一副本）将随之丢失，这是当前的**单点风险**，但不属本轮可判定范围。

---

## 10. `/tmp` 与 `temp` 生命周期证据

| 证据 | 观测值 | 对"是否发生清理/失效"的含义 | 可信度 |
|---|---|---|---|
| 根文件系统 | `findmnt -no FSTYPE,SOURCE /` → `ext4 /dev/sdd` | `/tmp` 位于**持久磁盘**，不是 tmpfs，重启不自动清空 | 高 |
| 启动时间 | `wtmp` 显示今日 09:00–09:03 多次 reboot，当前会话自 09:03 起 | 16:49–19:39 期间**无重启**，不存在"重启清空 `/tmp`"的时间窗口 | 高 |
| `/tmp` 最早条目 | `.X11-unix`、`.vscode-cpptools-1000`、`codex-roo-bridge.json`、`node-compile-cache` 均 09:03 | `/tmp` 自 09:03 建立后未再被整体清空 | 中高 |
| 清理策略 | `/usr/lib/tmpfiles.d/tmp.conf:11: D /tmp 1777 root root 30d` | 存在 30 天期规则，但 30 天 ≫ 本次 3 小时间窗，**不适用** | 高 |
| 定时器状态 | `systemctl is-enabled systemd-tmpfiles-clean.timer` → `static`（未启用持久计划） | 无周期性清理触发 | 中高 |
| `/etc/tmpfiles.d` | 目录为空（`total 0`） | 无自定义清理规则 | 高 |
| CSV 完整性 | 54 个文件齐全、大小合理、哈希可读、S9 双侧同哈希 | 数据未发生截断/替换/清理 | 高 |
| Shell 历史 | 无 `rm`/`mv`/`host_sim` 相关行 | 无手工搬移或删除痕迹 | 中（历史可能未记录全部 shell） |

**结论**：`/tmp` 在 16:49–19:39 全程有效，无清理、无失效、无重建；`temp/host_sim` 亦无移动或删除证据。两者都**不能**解释为"数据丢失"。

---

## 11. 4B.5 同源 harness 审查结论的可复核性

### 11.1 现在仍可现场确认（已在正本上逐项核对）

| 4B.5 论点 | 引用位置 | 现场核对结果 |
|---|---|---|
| harness 直接链接正式 `mic_adc.cpp`，无第二份趋势逻辑复刻 | 4B.5 §4.2、`build_run.sh:21-26` | **成立**：编译命令仅 `-I` + 两个源文件，无 `-D` 改写（除 `#define private public`） |
| `#define private public` 白盒注入 | 4B.5 §4.3「`harness.cpp:74-76`」 | **成立**，但行号为 **73–75**（73 `#define`、74 `#include`、75 `#undef`）→ 引用存在 1 行偏移 |
| `_winMaxGapUs` 每 tick 置 0，真机 `>80ms` 判据零覆盖（Q3） | 「`harness.cpp:131`」 | **精确命中**：131 行 = `m._winMaxGapUs = 0u;`，上下文 129–133 与审查描述一致 |
| `_statOverflow` 未注入 → overflow 隔离分支零覆盖（Q3） | 4B.5 §4.4 | 成立：CSV 中无 overflow 相关行为，`fs_clamp`/隔离原因仅体现 gap 与样本不足路径 |
| S4 注释写"trendCnt 1→2→3"但实测 maxTrendCnt=1（Q4） | 4B.5 §Q4 | **成立**：CSV 实测 S4 `maxTrendCnt=1` |
| 22 场景、15 次快速跟随（Q1/Q2） | 4B.5 §Q1/Q2 | **成立**：场景表 22 项、AFTER fastFollow 合计 15（§7） |
| harness 生产速率为场景函数、不代表真实采样率（R5） | 4B.5 §6 | 成立：harness 直接注入 `_statSamples`（129 行），速率由场景 lambda 给定 |

### 11.2 已不能确认的部分

1. **复现路径的"原样可执行性"**：`bash temp/host_sim/build_run.sh …`（`OP-4D.4B.4_report.md:409-414`）若以工程根为 cwd 执行会立即失败；需替换为会话 `temp` 的绝对路径，或改用等价的 `/tmp/build4b4.sh`。这是**路径表述问题**，不涉及文件丢失。
2. **BEFORE 侧 6 项收敛数值的原始出处**：现存 `BEFORE/` CSV 无法精确重算出报告值（§8.3），报告数值对应的那次运行产物**已不可得**（可能被 17:12 重跑覆盖）。因此"4B.4 §5 BEFORE 升速收敛值"目前只能引用报告本身，**不能再由原始数据独立佐证**。
3. **`harness.cpp` 的历史中间版本**：17:05:31 之前的版本（对应 16:49 那批顶层 CSV）已被覆盖，无备份，**不可恢复**。

---

## 12. 是否存在可信恢复源（仅建议，本轮不执行）

| 目标 | 可信源 | 可信度 | 恢复方式建议（不执行） |
|---|---|---|---|
| `build_run.sh` | `/tmp/build4b4.sh`（同哈希 `e1076a9d…f655`） | **逐字节等价** | 若人工决定恢复，直接以该副本为准，并核对哈希 |
| `summary4b4.py` | `/tmp/sum4b4.py`（同哈希 `26db8aa8…dfc5`） | **逐字节等价** | 同上 |
| `analyze4b4.py` | `/tmp/an4b4.py`（同哈希 `75605eb2…6ba8`） | **逐字节等价** | 同上 |
| `harness.cpp` | 会话 `temp/host_sim/harness.cpp`（唯一正本） | 唯一来源，无备份 | 建议人工**另存一份归档备份**（含 `stub/` 三个头文件），防止会话 `temp` 被清理 |
| 22 场景参数 | `harness.cpp:305-410`（场景表）+ 本报告 §8.2 | 高 | 如需脱离 harness 复算，可用 CSV + 场景表重建判据 |
| 报告复现命令 | `OP-4D.4B.4_report.md:409-414` | 需修正路径基准 | 建议在后续阶段（4C）改为绝对路径或参数化 |

**明确不构成恢复源的**：顶层 10 个旧 CSV（仅 S1–S10、S9 为 310 B 残片，且生成于 harness 早期版本）、`/tmp/patch_d1.py`（D1 补丁脚本，不含 harness 源码）、Documents 下的报告副本（仅报告正文，无测试资产）。

---

## 13. 收尾基线复核（证明本轮未改动任何既有文件）

| 对象 | 期望值 | 收尾实测 | 结论 |
|---|---|---|---|
| `mic_adc.cpp` | `1890d457…ba6a` | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` | 一致 |
| `mic_adc.h` | `dc2b3671…e59d` | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` | 一致 |
| `OP-4D.4B.4_report.md` | `30e104b9…1978` | `30e104b923813c9fe69c461c507e786762e001290a915f1409e3ecfd0dbc1978` | 一致 |
| `OP-4D.4B.5_review.md` | `abecf502…bd01` | `abecf5029588f70840e966a97fcab79329b16a71ed8044e63a8956d9b421bd01` | 一致 |
| `OP-4D.4B.6_report.md` | `b3b8053b…0c4` | `b3b8053b5bec74c4d991710c8b9a741f6eff2527d22afa3d65f73157d9fbf0c4` | 一致 |
| `temp/host_sim/harness.cpp` | `a9cbfe51…a130` | 同左（调查中两次读取，未写） | 一致 |
| `temp/host_sim/build_run.sh` | `e1076a9d…f655` | 同左 | 一致 |
| `temp/host_sim/summary4b4.py` | `26db8aa8…dfc5` | 同左 | 一致 |
| `/tmp` 下 54 个 CSV | §6 全表 | 全部一致（S9 双侧同哈希） | 一致 |

除本文件外，工程根与 `/tmp` 下未新增、未修改、未删除任何文件。

---

## 14. 遗留事项与建议（供人工审核）

| # | 事项 | 等级 | 建议 |
|---|---|---|---|
| 1 | 4B.4 §10 复现路径以工程根为基准不可执行 | P2（文档可用性） | 4C 阶段将 `temp/host_sim/…` 改为绝对路径或参数化，并注明基准目录 |
| 2 | 4B.4 §5 BEFORE 侧升速 5 项 +164 ms、S15 +136 ms 与现存 CSV 不符 | P3（数据可对齐性） | 人工决定是否按现存 CSV 重算并修订，或在报告中注明"数据来自更早运行批次" |
| 3 | `harness.cpp` 为单点资产，无备份 | P2（资产保全） | 建议人工归档一份到工程外稳定位置（含 `stub/`），本轮未执行 |
| 4 | 4B.5 引用 `harness.cpp:74-76` 实际为 73–75 | P3（引用精度） | 后续阶段修订引用行号 |
| 5 | 4B.6 §6.2/§9 关于"`temp/host_sim/` 缺失"的表述基于错误路径基准 | P2（结论纠正） | 建议在 4C 或人工审核时更正为"位于会话工作目录 temp，报告路径基准需注明" |
| 6 | Q3（overflow / `_winMaxGapUs>80ms` 零覆盖）、Q6（白盒注入未声明）、V1–V5 真机项 | 沿 4B.5/4B.6 | 维持原判，本轮无新证据改变其等级 |

**本轮调查在此停止，等待人工审核。**
