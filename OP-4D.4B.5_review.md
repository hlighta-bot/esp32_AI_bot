# OP-4D.4B.5 独立只读审查报告

**审查对象**：OP-4D.4B.4 修复（D1 趋势状态机 / D2 同源 harness / D3 注释 Unicode 转义）
**审查性质**：独立只读审查（未编译、未烧录、未复位、未开串口、未读写 NVS、无 Git 写操作、未清理任何临时文件或备份）
**审查日期**：2026-11-24
**工程根目录**：`/home/hqb/projects/esp32-voice-ai`

---

## 1. 结论摘要

| 审查项 | 判定 | 说明 |
|---|---|---|
| D1 趋势状态机死代码修复 | **通过** | `_trendCount` 可 1→2→3 连续递增并真实触发快速跟随；全文件仅 4 处赋值点，无无条件清零；`fsClamp!=0` 必然中断趋势链；同源实跑 15 次快速跟随全部命中 |
| D2 同源 harness | **通过（含覆盖缺口）** | `g++` 直接编译正式 `mic_adc.cpp`；无第二份趋势逻辑复刻；BEFORE 链接 4B.2 原始备份；stub 仅替代硬件符号。但 `_statOverflow`/`_winMaxGapUs` 未被注入，2 条隔离分支零覆盖（详见 §4.4） |
| 报告 §5 统计数字一致性 | **不通过（文档缺陷）** | 原始 CSV/二进制复核结果为 **22 个场景、15 次快速跟随**；报告正文称"20 个场景、12 次"（第 15、342、412 行），与自身表格及原始数据矛盾。表格逐项数据与 CSV **完全吻合** |
| D3 注释修复 | **通过** | 仅还原注释中的 `\uXXXX` 字面转义；代码改动仅为"内联清零 → 调用 `resetRateTrend()`"的等价重构；当前文件 0 处残留转义；无字符串/宏/字符常量误改 |
| R_read vs R_prod | **风险仍存，代码已缓解但不可离线证明** | `fs` 本质是读取速率 R_read；DMA 积压尾部仍可能被计入；须真机验证 |
| P0 / P1 缺陷 | **无** | 未发现阻止真机验证的缺陷 |

**最终结论：`LIMITED`（有条件通过）**
D1/D2/D3 三项修复在源码层面成立、且有可独立复现的运行证据；但报告存在场景数与快速跟随次数的口径错误（P2），需先修正为 22 场景 / 15 次再进入真机验证。该错误不影响 D1/D3 的技术结论。

---

## 2. 文件哈希与基线核对

核对方式：`sha256sum`（只读）。期望值取自 4B.4 交付声明。

| 文件 | 实测 SHA256（完整） | 期望值 | 结果 |
|---|---|---|---|
| `firmware/esp32/src/audio/mic_adc.cpp` | `1890d4572848502081a121ee906cc99b6987011be740c6e09b877651d557ba6a` | 同左 | **一致** |
| `firmware/esp32/src/audio/mic_adc.h` | `dc2b36715db4407b3d931ee48b8db2e7364b2ea77ace29bbadde0a9b6370e59d` | 同左 | **一致** |
| `OP-4D.4B.4_report.md` | `afc416bf…8375`（412 行） | 声明相符 | 一致 |
| 4B.2 基线源（`/tmp/baseline_src`，即 `temp/backup_b4`） | cpp `4f0173b9…6df7`、h `89bf5d7d…f9e1` | 4B.3 审查记录的 4B.2 基线 | **一致** |

结论：审查对象与 4B.4 交付物为同一比特流，基线可信，审查可继续。
证据等级：**编译/运行证据**（哈希为磁盘实读）。

---

## 3. D1 趋势状态机审查

### 3.1 状态变量与唯一入口

- `resetRateTrend()`（mic_adc.cpp:601-606）仅做三件事：`_trendDir=0; _trendCount=0; _trendRefFs=0;` —— 单一复位点，无副作用（不改 `_fsInEst`、不改 `_rateUpdates`）。
- `_trendCount` 全文件写入点共 4 处：构造 97、`resetRateTrend()` 604、递增 875、重置为 1 879。**不存在第 2 处无条件清零**（4B.2 原 867 行的缺陷模式已消除，行 888-890 留有溯源注释）。
- `resetRateTrend()` 调用点共 6 处：617（隔离期入口）、766（样本太少）、775（dt 过短）、835（首次可信窗口）、891（不构成链的一环）、898（快速跟随生效后）。

证据等级：**源码事实**（逐行读取 + `grep -n` 全量枚举）。

### 3.2 核心判定链（源码原文，855-899 行）

```cpp
const int8_t dir = (fs > _fsInEst) ? 1 : -1;
const bool consistent =
    (_trendCount > 0u) && (dir == _trendDir) && (_trendRefFs != 0u)
    && (|fs - _trendRefFs| * 10000ULL <= _trendRefFs * 100ULL);   // < 1.00%
if (consistent) { if (_trendCount < 0xFFFFu) _trendCount++; }
else            { _trendDir = dir; _trendCount = 1; }
_trendRefFs = fs;
} else {                        // 即 !(significant && fsClamp==0)
    resetRateTrend();
}
if (_trendCount >= MIC_RATE_TREND_WINS) {   // = 3
    _fsInEst = fs;              // 快速跟随
    resetRateTrend();
} else {
    _fsInEst = (_fsInEst*3 + fs)/4;   // 稳态 1/4 EMA
}
```

- `MIC_RATE_TREND_WINS=3`、`MIC_RATE_TREND_DEV_PCT=200`（2.00%）、1% 一致性判据 → 常量定义见 mic_adc.h:189-190。
- 递增语句在 `consistent` 分支内，受"上一窗已入链 + 同向 + 与参考窗差 <1%"三重约束；**自增后不再有无条件清零**，死代码消除确认。

### 3.3 完整状态转换表

| # | 触发条件（按源码执行顺序） | 动作 | `_trendCount` 变化 | 下一状态 |
|---|---|---|---|---|
| 1 | `stallUs>80ms` 或 `_winMaxGapUs>80ms`（680-681） | `enterRateQuarantine(300ms)`；`resetRateWindow`；`return` | →0（入口 617） | 隔离中 |
| 2 | `_statOverflow != 窗口基线`（683） | 同上 | →0 | 隔离中 |
| 3 | `_readFullStreak >= 2`（684-685，DMA 积压） | 同上 | →0 | 隔离中 |
| 4 | `_quarActive && now < _quarUntilUs`（724） | 直接 `return`（窗口继续累积，不更新估算） | 保持 0 | 隔离中 |
| 5 | `_quarActive && 到期`（728-731） | `_quarActive=0`；`resetRateWindow(nowUs)`；`return`（窗口不跨恢复瞬间） | 保持 0 | 等待首窗 |
| 6 | `firstWin && (newSamples<256 \|\| dtUs<100ms)`（743/746） | `return`（**不**重置窗口，避免低速输入永远凑不满） | 不变 | 等待首窗 |
| 7 | `!firstWin && newSamples<8192 && dtUs<500ms`（757-762） | `return`（窗口继续累积） | 不变 | 窗口累积 |
| 8 | `!firstWin && dtUs>=500ms && newSamples<256`（765-770） | `_rateWinShort++`；`resetRateTrend()`；`resetRateWindow`；`return` | →0 | 新窗口 |
| 9 | `!firstWin && dtUs<1000us`（773-778） | `resetRateTrend()`；`resetRateWindow`；`return` | →0 | 新窗口 |
| 10 | `fsClamp!=0`（799-805 钳制，807 `_rateWinRange++`）且 `significant` 成立 | 走 else 分支 → `resetRateTrend()`（891）；`_trendRefFs` **不更新** | →0 | 新窗口 |
| 11 | `significant==false`（`\|fs-_fsInEst\|/est < 2.00%`） | `resetRateTrend()`（891） | →0 | 新窗口 |
| 12 | `significant && fsClamp==0 && (count==0 \|\| dir≠_trendDir \|\| \|fs-ref\|≥1%)` | `_trendDir=dir`；`_trendCount=1`；`_trendRefFs=fs`（877-882） | =1 | 链中（长度 1） |
| 13 | `significant && fsClamp==0 && count>0 && 同向 && \|fs-ref\|<1%` | `_trendCount++`（874-876）；`_trendRefFs=fs` | 1→2→3 | 链中（长度 +1） |
| 14 | `_trendCount >= 3`（894） | `_fsInEst=fs`（快速跟随）；`resetRateTrend()`；**跳过 EMA** | →0 | 新窗口（est 已对齐） |
| 15 | `1 <= _trendCount <= 2`（901-905） | `_fsInEst=(3*est+fs)/4` | 不变 | 新窗口（EMA 收敛中） |

### 3.4 逐条核验（任务要求的 10 个检查点）

| 检查点 | 结论 | 依据 |
|---|---|---|
| `_trendCount` 能否 1→2→3 连续递增 | **能** | 状态 13；CSV 实测 S2/S3/S5/S11/S12/S13*/S14*/S15/S16 均出现 `trend_cnt=1,2` 后触发（如 S12 序列 1→2→`快速跟随生效-清零`） |
| 达 3 时快速跟随确实执行 | **能** | 状态 14；AFTER 22 场景共 15 次 `快速跟随生效-清零`，BEFORE 0 次 |
| 是否存在无条件/提前清零再次造成死代码 | **不存在** | `_trendCount` 仅 4 处写入；清零全部位于条件分支内（见 3.1） |
| `fsClamp != 0` 是否必然中断趋势链 | **必然** | 状态 10；S11 实测 t=5128ms `fs_clamp=2` 时 `cnt 1→0`，随后连续钳制窗口 `cnt` 恒 0 |
| 偏离不足 2% 是否正确清零 | **正确** | 状态 11；S1/S4 稳态 119/42 次"偏离<2%-清零" |
| 方向反转或相邻窗偏差超 1% 是否重新起链 | **正确** | 状态 12；S5（中途反转）实测"趋势链重置为1"5 次，与报告一致 |
| 隔离入口是否清零趋势 | **是** | 608-618，`resetRateTrend()` 在 `enterRateQuarantine()` 末尾无条件调用；S7/S12 实测 |
| 样本不足 / 时间不足 / 窗口丢弃路径是否残留旧趋势 | **不残留** | 状态 8/9 均先 `resetRateTrend()` 再 `resetRateWindow()`；隔离路径经入口清零 |
| 首次可信窗口是否正确初始化并清零趋势 | **是** | 835-836：`_fsInEst=fs; resetRateTrend();`；S1/S4 等首窗 `est=raw` 且 `cnt=0` |
| 快速跟随执行后趋势状态是否正确复位 | **是** | 状态 14：`_fsInEst=fs` 后立即 `resetRateTrend()`；下一窗 `fs≈est` → `significant=false` → 保持 0，不会连续跟随 |

**关键边界情形（任务特别要求）：`fsClamp != 0` 与 `significant == false` 同时成立。**
两者由同一谓词 `(significant) && (fsClamp == 0u)`（850 行）联合判定，任一为假即进入唯一 else 分支，最终均落到 `resetRateTrend()`，不存在"部分清零"或"保留 `_trendRefFs` 造成后续误判"的路径（`_trendRefFs` 只在 882 行的链逻辑内更新，被清零路径跳过，此时 `_trendCount==0` 使 `consistent` 必为 false，故 `_trendRefFs` 的陈旧值不可能被使用）。**无歧义、无悬挂状态。**
证据等级：**源码事实**（逐行核对）+ **运行证据**（CSV 序列）。

### 3.5 D1 观察项（非缺陷，需知悉）

1. **快速跟随只对"持续 >2% 的大阶跃"生效。** 由于 EMA 每窗以 1/4 权重逼近，`|fs-est|` 会较快落回 2% 带内，此时 `significant` 变假 → 链清零（状态 11）。实测 S11：t=2700ms 出现 `cnt 2→0` 的"偏离<2%"清零。后果：2%~3% 量级的中等阶跃不会走快速跟随，仍由 EMA 收敛（S2 末态残差 0.08%，足以收敛）。
2. **阶跃首窗可能是"混合窗口"**：S11 t=5042ms 窗口 `raw=23953`（13192 与 96000 的混合），未被钳制且入了链（cnt=1），仅 1 窗后被超界清零。该现象由 2% + 1% 双判据兜住，不构成误触发，但说明"阶跃瞬间的窗口"确实会短暂污染趋势链。

---

## 4. D2 同源 harness 审查

### 4.1 "链接正式目标码"的核实（编译命令 + 二进制符号）

`temp/host_sim/build_run.sh` 关键行（原文）：

```bash
g++ -std=gnu++17 -O2 -Wall -Wextra \
    -I "$SRC" -I "$ST/stub" \
    "$ST/harness.cpp" "$SRC/mic_adc.cpp" -o "$BIN"
```

- 正式源码 **以源文件形式参与编译**（`$SRC/mic_adc.cpp`），不是预编译库、不是头文件内联复刻。
- 编译选项只有 `-O2 -Wall -Wextra -std=gnu++17`，**没有任何** `-D` 宏改写（除 harness 内的 `#define private public`，见 4.3）、没有 `-include` 覆盖。
- 二进制符号交叉验证（`nm`）：
  - `/tmp/sim4b4_AFTER` 含 `MicAdc::resetRateTrend()` —— **1 处**；
  - `/tmp/sim4b4_BEFORE` 含 `MicAdc::resetRateTrend()` —— **0 处**。
  该符号是 4B.4 新增函数，AFTER 有、BEFORE 无，构成"AFTER 链接修复版、BEFORE 链接 4B.2 原始版"的**强证据**，而非只看脚本声称。
- 调用点核对：`harness.cpp` 直接实例化 `MicAdc m` 并调用 `m.updateInputRate()`（正式成员函数），未在其内重实现速率窗口、趋势计数或快速跟随逻辑。

证据等级：**编译/运行证据**（编译命令 + 符号表）。

### 4.2 stub 替代范围

`temp/host_sim/stub/` 提供：`Arduino.h`（`micros()/millis()` → 虚拟时钟 `g_host_now_us/ms`；`Serial` → 静默）、`esp_err.h`、`driver/adc.h`（5 个 `adc_digi_*` 空实现，`adc_digi_read_bytes` 返回 `ESP_ERR_TIMEOUT` 且 `out_length=0`）。
范围限于**硬件边界符号**，不含任何被测算法常量或判定逻辑；pid 宏、钳制阈值、趋势阈值全部来自正式 `mic_adc.h`。

### 4.3 私有成员暴露方式

`harness.cpp:74-76`：

```cpp
#define private public
#include "mic_adc.h"
#undef private
```

作用仅为读取 `_statSamples/_fsInEst/_trendCount…` 与注入输入（`m._statSamples`、`m._lastDataUs`、`m._winMaxGapUs`、`m._readFullStreak`）。该宏不改变任何类内控制流、不改变内存布局、不改变判定谓词；`#undef` 已恢复。判定：**可接受的测试访视手段**，但属白盒侵入式手段，需在报告与真机验证中明确其边界。

### 4.4 模拟偏差（D2 的限定条件，必须记录）

| 偏差 | 事实 | 影响 |
|---|---|---|
| 未调用 `begin()/poll()/readRawBatch()` | harness 直接注入 `_statSamples` 等字段，自行复算"每 2 ms 一次 poll、整批 256、单次最多读 1024" | `updateInputRate()` 的真实调用关系成立，但其**上游**由 harness 代为建模 |
| `_winMaxGapUs` 每 tick 强制置 0 | harness.cpp:131 | 真机 `>80ms 间断` 判据（681 行第二子条件）**零覆盖**，stall 仅经 `_lastDataUs` 路径被验证 |
| `_statOverflow` 完全未注入 | harness 无该字段写入 | `overflowed` 隔离分支（683、697-705）**零覆盖**；ring 超容时 harness 只做截断（`want = consumed + RING_SAMPLES`），真机此处会累加 overflow 计数 |
| 记录有效性校验被跳过 | 真机 `readRawBatch` 会剔除 channel/unit 不符与 `rawData > MIC_ADC_MAX_VALUE` 的样本后才 `_statSamples++`；harness 直接把 `take` 累加 | 真机存在无效样本时，相同交付量下 `_statSamples` 更小 → 估算偏高。属保守偏差，离线无法覆盖 |
| poll 节奏固定 2 ms | 真机由主循环驱动，实际间隔未知 | 有效窗口的 `dt` 分布不同，收敛时间需真机复核 |

### 4.5 BEFORE / AFTER 对照有效性

两侧 22 场景的 `quar_enter / quar_end / win_range / win_drops / windows / 总行数` **逐项完全相同**（详见 §5.4），说明场景输入、虚拟时钟、编译参数、收敛判据完全同构，唯一变量是源码版本 —— 对照设计有效。
证据等级：**编译/运行证据**。

### 4.6 D2 判定

**PASS（附 §4.4 覆盖缺口）**：核心声称"harness 链接正式目标码、无第二份趋势逻辑复刻、BEFORE 使用 4B.2 原始备份"三项均经独立证据证实；stub 未篡改被测控制流。限定项为 `overflow`/`_winMaxGapUs`/样本有效性三类硬件路径未被覆盖，属**覆盖不足**而非**同源性造假**，单列为 P2 风险。

---

## 5. 场景数量与快速跟随次数独立统计

统计依据：`/tmp/sim4b4_out/{AFTER,BEFORE}/S*.csv` 原始输出（逐行解析，非报告转述），并以 `/tmp/sim4b4_{AFTER,BEFORE}` 二进制符号、`/tmp/baseline_src` 哈希交叉印证。

### 5.1 场景总数

- 磁盘实际 CSV：**AFTER 22 个、BEFORE 22 个**（S1–S16，其中 S13、S14 各含 p0/p250/p500/p750 四相位）。
- 报告正文（第 15、342、412 行）称"20 个场景"；报告 §5 表格为 16 行（S13/S14 合并成行）。**"20"既非 16 也非 22，属口径错误。**
- 报告 §5 表格逐项数据与 CSV `WIN` 行数**逐项吻合**（S1≈121、S2≈80、S3≈120、S4≈44、S5≈120、S6≈116、S7≈118、S8≈121、S9=0、S10≈118、S11≈49、S12≈63、S13=44–47、S14=50–53、S15≈64、S16≈53）。

### 5.2 快速跟随次数

独立统计（判据：`trend_clear_reason == "快速跟随生效-清零"`，与 harness 的 `fsEst==fsRaw && prevCnt+1>=TREND_WINS` 严格判定一致）：

| 场景 | S1 | S2 | S3 | S4 | S5 | S6 | S7 | S8 | S9 | S10 | S11 | S12 | S13×4 | S14×4 | S15 | S16 | 合计 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| AFTER | 0 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 0 | 0 | 1 | 1 | 4 | 4 | 1 | 1 | **15** |
| BEFORE | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | **0** |

- **报告 §5 表格逐项之和 = 15，与原始 CSV 完全一致。**
- **报告正文"12 次"（第 15、342 行）与表格及原始数据矛盾**，属摘要数字笔误。
- BEFORE 全 22 场景 `trend_cnt` **恒为 0**、且无任何"趋势链递增"行 → 4B.2 死代码的独立复现证据成立。

### 5.3 其它统计项复核

| 报告声明 | 独立复核（CSV 实算） | 结果 |
|---|---|---|
| S5 反向时链重置 5 次 | "趋势链重置为1" = 5 | 一致 |
| S8 递增 39、重置为 1 共 42 | 递增 39、重置 42、偏离<2% 清零 39 | 一致 |
| S8 ±6.2% 噪声未误触发 | 快速跟随 0 次，`maxTrendCnt=2` | 一致 |
| S10 超界 82 窗钳制、隔离 2 次 | `win_range=82`、`quar_enter=2`、`win_drops=27` | 一致 |
| S6 窗口放弃 2 次 | `win_drops=2`、`quar_enter=2` | 一致 |
| S7 隔离入口清零趋势 | `quar_enter=2`、`win_drops=1`，无链递增残留 | 一致 |
| S12 隔离中断趋势链 | `quar_enter=2`、`quar_end=2`，随后重建并跟随 1 次 | 一致 |
| S9 全程 stall 无窗口提交 | `windows=0`、150 行全部"窗口放弃" | 一致 |
| S11 超界中断趋势链后重建 | 钳制窗口 10 个，t=5128ms `cnt 1→0`，后重建并跟随 | 一致 |
| BEFORE 全部场景 maxTrendCnt=0 | 22 场景全部无"趋势链递增" | 一致 |

### 5.4 对照同构性（BEFORE vs AFTER 输入一致性）

| 场景 | clamp 行数 | quarantine 进入 | 隔离结束 | win_range | win_drops | 总行数 | BEFORE 是否同值 |
|---|---|---|---|---|---|---|---|
| S10 | 136 | 2 | 1 | 82 | 27 | 174 | **是** |
| S11 | 10 | 1 | 1 | 10 | 0 | 51 | **是** |
| S12 | 0 | 2 | 2 | 0 | 1 | 67 | **是** |
| S6 | 0 | 2 | 2 | 0 | 2 | 124 | **是** |
| S7 | 0 | 2 | 2 | 0 | 1 | 122 | **是** |
| 其余 17 个 | 0 | 1 | 1 | 0 | 0 | 同 | **是** |

两侧逐项相同 → 场景输入、虚拟时钟、编译参数、判据一致，唯一变量为源码版本。**报告"正反向对称"结论的前提成立。**

---

## 6. 正反向阶跃收敛时间复核（±2% 判据，独立重算）

| 场景 | 阶跃 | BEFORE (ms) | AFTER (ms) | 加速比 | 报告值 | 结果 |
|---|---|---|---|---|---|---|
| S2 | 50000→13192 | 9434 | 2434 | 3.9× | 9434 / 2434 | 一致 |
| S3 | 13192→50000 | 2210 | 572 | 3.9× | 2210 / 572 | 一致 |
| S15 | 20000→60000 | 1810 | 580 | 3.1× | 1810 / 580 | 一致 |
| S16 | 60000→20000 | 6900 | 1574 | 4.4× | 6900 / 1574 | 一致 |
| S14p0 | 13192→50000 | 2212 | 574 | 3.9× | 2212 / 574 | 一致 |
| S14p250 | 同上 | 2116 | 642 | 3.3× | 2116 / 642 | 一致 |
| S14p500 | 同上 | 2214 | 576 | 3.8× | 2214 / 576 | 一致 |
| S14p750 | 同上 | 2112 | 638 | 3.3× | 2112 / 638 | 一致 |
| S13p0/p250/p500/p750 | 50000→13192 | 未在预算内收敛 | 2434 / 2108 / 2402 / 2076 | — | 2076–2434 | 一致 |
| S13 系列 BEFORE | — | 30 s 预算内未收敛（无 ±2% 命中点） | — | — | 报告称未收敛 | 一致 |

- 报告称 S14 加速"3.4–3.9×"，实测下限为 **3.30×**（S14p250），属轻微口径偏差（P3）。
- 未发现"报告夸大加速比"的情况；S13 未收敛的如实披露与 CSV 相符。
证据等级：**运行证据**（CSV 逐行重算）+ **静态推断**（判据解释）。

---

## 7. D3 注释修改审查

审查方式：与 `/tmp/baseline_src`（4B.2 原始源）逐行比对 + 逐字符检查残留 `\u` 转义。

| 检查项 | 结论 | 依据 |
|---|---|---|
| 是否仅修改注释中的字面 `\uXXXX` | **是** | diff 删除 62 行 / 新增 85 行；删除行中 53 行含 `\u` 字面转义且全部为注释；新增行中文为对应还原（如 `\u7a97\u53e3` → `窗口`） |
| 是否误改字符串/字符常量/宏/逻辑 | **否** | 新增代码行 16 条：`resetRateTrend()` 定义（6 行）+ 9 处"内联清零 → 调用 `resetRateTrend()`"等价重构 + 1 条 `significant` 处的 `&& fsClamp==0u` 约束；无字符串常量、无宏定义、无字符字面量变更 |
| 是否有残留不可读转义 | **无** | 当前 cpp `grep -c '\u[0-9a-fA-F]\{4\}'` = **0**（基线为 823 处 / 53 行） |
| 是否有非必要格式化 | **无** | 无缩进风格改写、无空行重排、无行尾空白变动；`mic_adc.h` diff 仅新增 `resetRateTrend()` 声明及其注释 |
| 逻辑等价性 | **等价** | 原内联 `_trendDir=0; _trendCount=0; _trendRefFs=0;` ↔ `resetRateTrend()` 三赋值同序同值；行为由 §3.4 运行证据支持 |

证据等级：**源码事实**（diff 逐行）+ **运行证据**（同源实跑行为一致）。

---

## 8. R_read 与 R_prod 风险审查（不要求解决，只做定性）

| 编号 | 风险 | 现状 | 可由代码控制？ | 证据等级 |
|---|---|---|---|---|
| R1 | `fs` 本质是**读取速率** R_read，非 ADC **生产速率** R_prod | `fs = newSamples*1e6/dtUs`，`newSamples` 来自 `_statSamples` 增量，只反映"被读走的样本" | 部分。已有 backlog 判据（`_readFullStreak>=2` → 300 ms 隔离）与 100 ms 启动隔离 | 源码事实 |
| R2 | DMA 积压时可能把"排空速率"误认为生产速率 | backlog 只在"**连续读满**"时触发；若读取能力仅略高于生产速率，`_readFullStreak` 会周期性归零（读到不满）→ 不判 backlog，仍可能把排空速度计入窗口 | 部分，**存在残余窗口** | 静态推断 + 待真机验证 |
| R3 | 300 ms 隔离结束瞬间 ring 可能仍有旧样本 | 隔离结束用 `resetRateWindow(nowUs)` 重开（绝不跨恢复瞬间），但 ring 积压是否已排空**无水位读数**可判 | **不可**（无水位 API） | 源码事实 + 待真机验证 |
| R4 | 首个可信窗口是否混合两种采样速率 | 窗口起点严格晚于隔离结束，`_rateWinBaseSamples` 取该时刻快照 → **不会混入隔离期样本**；但若 ring 残留旧速率样本，仍会出现"新旧速率混合" | 部分 | 静态推断 |
| R5 | 离线 harness 是否证明了真实 ADC 采样率 | **没有**。harness 的生产速率是场景函数给定值，`_statSamples` 由 harness 注入 —— 属于"用假设速率验证算法"，不是"测量真实速率" | 不适用 | **必须真机验证** |

**明确区分**：R1/R4 的窗口切分语义（不跨隔离期、快照基线）已由代码正确实现，可离线确证；R2/R3（积压尾部、排空速率误判、无水位读数）与 R5（真实采样率）**只能真机验证**，任何"离线 harness 已证明采样率正确"的表述都不成立。4B.4 报告未作此越界声称，本审查予以确认。

---

## 9. 问题清单与严重度

| 编号 | 严重度 | 问题 | 位置 | 影响 | 建议 |
|---|---|---|---|---|---|
| Q1 | **P2** | 场景总数口径错误：正文称"20 个场景"，实际 22 个（表格 16 行） | `OP-4D.4B.4_report.md` 第 15、342、412 行 | 削弱报告可信度，可能在后续审计中造成统计追溯困难 | 统一改为"22 个场景（S1–S16，S13/S14 各 4 相位）" |
| Q2 | **P2** | 快速跟随次数笔误：正文称"12 次"，表格逐项与原始 CSV 均为 15 次 | 同上，第 15、342 行 | 与自身表格自相矛盾；核心结论（死代码已修）不受影响 | 改为 15 次，并附场景分布 |
| Q3 | **P2** | 测试覆盖缺口：`overflow`（DMA 溢出）隔离分支与 `_winMaxGapUs>80ms` 判据在离线 harness 中零覆盖 | `temp/host_sim/harness.cpp:131` 等 | D1 结论不受影响，但 3 条异常分支中 1 条未被任何场景验证 | 补 `_statOverflow` 与 gap 注入场景，或在报告中显式声明未覆盖 |
| Q4 | P3 | harness S4 场景注释仍写"关注 trendCnt 1→2→3"，实测 `maxTrendCnt=1`（无 ≥2% 偏离，不入链） | harness 场景定义注释；报告已如实说明 | 注释与技术事实不一致，易误引 | 修正注释或改场景速率使其真正跨 3 窗 |
| Q5 | P3 | S14 加速比口径"3.4–3.9×"，实测下限 3.30×（S14p250） | 报告 §6 | 轻微夸大，不影响结论 | 改为"3.3–3.9×" |
| Q6 | P3 | 白盒侵入手段（`#define private public`）+ 直注入私有字段，未在报告"尚存风险"章节列为限定条件 | 报告 §10 与 harness 头部注释 | 评审者可能误判"完全黑盒同源" | 在报告中补充"白盒注入"限定声明 |
| Q7 | 观察 | 快速跟随仅对持续 >2% 的大阶跃生效；2%~3% 中等阶跃仍由 EMA 收敛，链会因 `significant` 转假而清零 | 源码 891 行 | 设计特性，非缺陷；需真机确认中等阶跃收敛时间可接受 | 真机验证时专门覆盖 2%~5% 阶跃 |

**P0：0 项。P1：0 项。**

---

## 10. 最终结论

**`LIMITED`（有条件通过）**

- **技术层面通过**：D1 死代码确已消除，状态机在 15 个环节上逐条核验无错误、无悬挂状态；D2 的同源性声称经编译命令与二进制符号双向证实（AFTER 含 `resetRateTrend`、BEFORE 不含），BEFORE 确为 4B.2 原始备份；D3 仅动注释、未触碰逻辑，无残留转义。
- **限制条件**：报告的场景数（20）与快速跟随次数（12）与实际（22 / 15）不一致，属文档层面 P2 缺陷；`overflow` 与 `_winMaxGapUs` 两条隔离分支未被离线覆盖。
- **放行建议**：修正 Q1/Q2 后即可进入真机验证；真机验证须重点覆盖 R2/R3/R5（积压尾部与真实采样率）与 Q7（2%~5% 中等阶跃）。

**本审查未执行任何编译、烧录、复位、串口、NVS 或 Git 写操作；未修改任何源码/脚本/配置/报告；未清理任何临时文件或备份。审查全程只读，工作区状态未改变。**

---

## 11. 证据等级索引

| 结论 | 证据等级 |
|---|---|
| 文件哈希、基线一致性 | 编译/运行证据（磁盘实读） |
| `_trendCount` 写入点枚举、状态转换表、`fsClamp` 联判逻辑 | 源码事实 |
| 15 次快速跟随、22 场景、BEFORE 全 0、收敛时间、计数器一致性 | 运行证据（CSV 逐行重算） |
| AFTER/BEFORE 二进制符号差异 | 编译证据（`nm`） |
| D3 转义还原一一对应、无逻辑误改 | 源码事实（diff 逐行） |
| R2/R3/R5 残余风险 | 静态推断 + **待真机验证** |

## 12. 复现命令（只读）

```bash
sha256sum firmware/esp32/src/audio/mic_adc.cpp firmware/esp32/src/audio/mic_adc.h
nm -C /tmp/sim4b4_AFTER  | grep -c resetRateTrend   # 1
nm -C /tmp/sim4b4_BEFORE | grep -c resetRateTrend   # 0
grep -n '_trendCount\|resetRateTrend\|_trendDir\|_trendRefFs' firmware/esp32/src/audio/mic_adc.cpp
python3 <temp>/reason_stat2.py      # 清零原因精确计数
python3 <temp>/before_conv.py       # BEFORE/AFTER 收敛时间重算
python3 <temp>/counter_stat*.py     # 隔离/钳制/丢弃计数器核对
```
