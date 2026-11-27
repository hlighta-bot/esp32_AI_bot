# OP-4D.0 ADC DMA / PCM / VAD 时间基准交叉验证（只读审计报告）

- 审计对象：`/home/hqb/projects/esp32-voice-ai`
- Git 基线：HEAD `25afd3bb`（工作区存在未提交改动，本审计未触碰任何被跟踪文件）
- 审计性质：**只读**。未改源码/配置/NVS，未编译/烧录，未复位或操作设备，未启停 PC 服务，未删改任何 WAV，未做任何 Git 写操作。
- 证据来源：源码静态阅读（行号锚定）+ 既有 `data/esp32_recordings/2026-11-23/` 下 243 组 WAV/JSON 离线统计（纯标准库 Python，中间脚本写入会话 temp）
- 结论分级：`已证实` / `有较强证据支持` / `合理推断` / `尚未验证` / `当前无法确定`

---

## 0. 结论速览

| 编号 | 结论 | 分级 |
|---|---|---|
| C1 | VAD 静音计时基于 `millis()` 墙钟，**与采样率、样本数无关**；`update()` 的 `sampleRate` 参数被 `(void)` 丢弃 | 已证实 |
| C2 | `phaseStep=20971` 的数学比例 `20971/65536 = 0.319993`，在 ADC=50 kHz 时恰好等于 16 kHz（误差 −0.003%）。**该抽取比本身没有算术错误** | 已证实 |
| C3 | ADC DMA 实际产生率、应用取出率、进入 `processSample` 的样本率：**三项均无运行时测量，当前未知**；`sample_freq_hz=50000` 只是请求值 | 当前无法确定 |
| C4 | WAV 中标注的 16000 Hz **只代表播放解释方式**，不构成 ADC/PCM 实际速率的证据 | 已证实（逻辑层面） |
| C5 | 生效 `silenceMs` **极可能远小于默认 700 ms**（或 PCM 实际率极低），二者必有一项成立；默认 700 ms 与实测长度分布**数学上不能同时成立** | 有较强证据支持 |
| C6 | `0.42×` 是**由 WAV 长度反推的假设**，其推导预设了「700 ms 生效」，与 C5 冲突 → **不能作为根因**；方向（`T_WAV = T_真实 × f_PCM/16000`）本身正确 | 合理推断（假设，非根因） |
| C7 | NVS 中 `vad_sil` 的实际值**未知**；且代码链路对非法值**零校验**，网页端允许填 `0` | 缺陷已证实 / 实际值当前无法确定 |
| C8 | `_waitingForPlayback` 期间麦克风数据被持续读走丢弃，且**无任何超时兜底**：若 PC 不发 `PLAY`，麦克风将永久静默直至重启 | 已证实（代码） |
| C9 | OP-4B.1C 以「170842→170858 之间 16.2 s 空窗」佐证 `_waitingForPlayback`：**不成立**。该日 242 个相邻间隔中位数 15.49 s，10–25 s 区间占 45%，15.0–17.5 s 的间隔有 16 处 | 已证实（统计反证） |
| C10 | 传输层无截断：243 个文件的 `declared_bytes == pcm_bytes` 全部成立，`wav_bytes == pcm_bytes + 44` 全部成立 | 已证实 |

---

## 1. T1 ADC DMA 实际吞吐

### 1.1 配置事实（源码）

| 项 | 值 | 位置 |
|---|---|---|
| 请求采样率 | `MIC_ADC_SAMPLE_HZ = 50000` | `audio/mic_adc.h` |
| DMA 采样率 | `MIC_DMA_SAMPLE_HZ = 50000`（`cfg.sample_freq_hz`） | `audio/mic_adc.h` / `mic_adc.cpp` dmaStart |
| 转换模式 | `ADC_CONV_SINGLE_UNIT_1`，`conv_limit_en=false`，`conv_limit_num=1`，`pattern_num=1`，`format=ADC_DIGI_OUTPUT_FORMAT_TYPE2` | `mic_adc.cpp` dmaStart |
| DMA 缓冲 | store=`MIC_DMA_STORE_BYTES=16384`，intr=`MIC_DMA_INTR_BYTES=1024` | `mic_adc.h` |
| 单次读取 | `MIC_DMA_READ_BYTES=4096`，`MIC_DMA_READ_TIMEOUT_MS=0`（非阻塞） | `mic_adc.h` / readRawBatch |
| poll 节流 | `MIC_POLL_US=2000`，每次 poll 至多 `readRawBatch()` 一块 | `mic_adc.cpp:509-518` |
| 计数位置 | `_statSamples++` 在 TYPE2 解析通过、`processSample()` 调用之前 | `mic_adc.cpp:314-316` |
| 丢弃/异常计数 | `_statInvalidChannel / _statInvalidSample / _statOverflow / _statNonMult4 / _statInvalidState / _statOtherErr` | `mic_adc.cpp` |
| 统计日志周期 | `MIC_DMA_STAT_LOG_MS=30000`（30 s 打一次累计 `samples=%u`） | `mic_adc.h:109` / `mic_adc.cpp:463-484` |

### 1.2 四项采样率必须分开看

| 指标 | 定义 | 当前值 | 依据 |
|---|---|---|---|
| ① 配置请求采样率 | 写进 `adc_continuous_config_t` 的目标值 | **50000 Hz（仅请求）** | 源码常量 |
| ② DMA 实际产生率 | ADC 在 `dig` 模式下真实产出的 TYPE2 帧率 | **未知** | 无速率测量，仅配置 |
| ③ 应用取出率 | `adc_digi_read_bytes` 每 2 ms 至多取 4096 B（≈2048 帧） | 理论上限 ≈1.024 M 帧/s，**实际未知** | `poll()` 节流 |
| ④ 进入 `processSample` 的样本率 | TYPE2 解析通过并送入抽取的样本/秒 | **未知**（`_statSamples` 有累计，但本轮禁止读设备） | `mic_adc.cpp:314` |

> **明确结论**：不得把 `requested 50 kHz` 当作实测 ADC 率。②③④ 三项均缺运行时时间戳/计数证据，本报告一律标记为「当前无法确定」。

### 1.3 溢出与丢弃路径

1. `adc_digi_read_bytes` 取块而非全量 → 若 DMA 填充快于应用读取，硬件环形缓冲溢出，`_statOverflow` 增长，样本在**进入 `processSample` 之前**就已丢失。
2. `_outRing`（`MIC_OUT_RING_SAMPLES=4096`）满时执行 `_outTail++`（**覆盖最旧**），即覆盖式丢样，`mic_adc.cpp:436-439`。
3. 上传侧 `samples[512]` 每轮至多取 512 样本（`mic_uploader.cpp`），若主循环被 WiFi/串口阻塞，第 2 条的覆盖丢样会被放大。

> 这三条是「时间轴被压缩」的**真实候选机制**（丢样 → WAV 播放时长 < 真实经历时长），与「采样率错配」是两件事，必须分开验证。

---

## 2. T2 phaseStep 数学验证

### 2.1 推导

`mic_adc.cpp:336` 写死 `const uint32_t phaseStep = 20971;`，抽取逻辑（`mic_adc.cpp:398-412`）：

```
_phaseAcc += phaseStep;
if (_phaseAcc >= 0x10000) { _phaseAcc -= 0x10000; 输出 1 个 PCM 样本 }
```

即**每 `65536/20971` 个 ADC 输入样本产生 1 个 PCM 输出样本**：

```
f_PCM = f_ADC × 20971 / 65536 = f_ADC × 0.3199926
```

相位累加器为 16 位无符号语义（`_phaseAcc -= 0x10000`），溢出后相位连续，**不存在每周期清零或边界重置**；初始化后仅影响首个输出样本的偏移（约 4 个输入样本），对速率无影响。抽取点只做「限幅 + DC 跟踪 + 一阶低通 + 软件增益 + 就近取值」，无插值，所以 `f_PCM` 严格由上式决定。

折算到 16 kHz 标注的压缩比：

```
r = f_PCM / 16000
T_WAV   = T_真实 × f_PCM / 16000      （播放按 16 kHz 解释）
T_真实  = T_WAV  × 16000 / f_PCM
```

### 2.2 五档 ADC 输入率对照表

| ADC 输入率 f_ADC | PCM 输出率 f_PCM = f_ADC×0.319993 | 相对 16 kHz 比例 r | 标注 1.000 s 对应的真实时间 | 真实 1.000 s 的标注时长 |
|---|---|---|---|---|
| 50000 Hz | 15999.6 Hz | 1.0000（−0.003%） | 1.000 s | 1.000 s |
| 40000 Hz | 12799.7 Hz | 0.8000 | 1.250 s | 0.800 s |
| 30000 Hz | 9599.8 Hz | 0.6000 | 1.667 s | 0.600 s |
| 25000 Hz | 7999.8 Hz | 0.5000 | 2.000 s | 0.500 s |
| 21000 Hz | 6719.8 Hz | **0.4200** | 2.381 s | 0.420 s |
| （参考）12000 Hz | 3839.9 Hz | 0.2400 | 4.167 s | 0.240 s |

> 反解：`r = 0.42` 精确对应 `f_ADC ≈ 20 963 Hz`。**0.42 与「ADC 实采约 12 kHz」（OP-4B.1B 观测，对应 r=0.24）互相冲突**——两者不可能同时为真。
>
> 另需强调：`phaseStep=20971` 在 ADC=50 kHz 时**完全正确**。也就是说「写死 20971」只有在「ADC 真实率 ≠ 50 kHz」时才成为错误；它本身不是算术 bug。

### 2.3 三种「比例」不可混同

| 名称 | 含义 | 数值关系 |
|---|---|---|
| PCM 样本数量比例 | 每 ADC 样本产出多少 PCM 样本 | 恒为 0.319993，与速率的**设计比例** |
| WAV 播放时长比例 `r` | 标注时长 / 真实时长 | `f_PCM/16000`，取决于 `f_ADC` 实际值 |
| VAD 内部计时比例 | 墙钟毫秒 → 判定 | **恒为 1**（`millis()`，见 §3），与上述两者**无关** |

VAD 不因 `r ≠ 1` 而「提前或推迟」，因为它的尺子是墙钟而不是样本。任何「VAD 门限被时基压缩」的说法都需要额外机制（例如 SPEAK 期样本不足），不能直接由 `phaseStep` 推出。

---

## 3. T3 VAD 计时机制

### 3.1 事实

| 项 | 结论 | 位置 |
|---|---|---|
| 计时基准 | `const uint32_t now = millis();`，判定为 `now - _lastVoiceMs >= _silenceMs` | `energy_vad.cpp:168`, `:243` |
| 是否按样本数 | **否** | 同上 |
| 采样率换算 | **不发生**：`update(samples, n, MIC_TARGET_SAMPLE_HZ)` 的第三个参数在函数体内被 `(void)` 忽略 | `energy_vad.cpp:108`, `mic_uploader.cpp:554-558` |
| VAD 输入信号 | 重采样后的 PCM（`f_PCM`），即 `_mic->read()` 的输出，**不是原始 ADC 样本** | `mic_uploader.cpp` |
| 默认门限 | 构造函数 `_silenceMs = 700`；`begin()` 可由参数覆盖 | `energy_vad.cpp:52`, `:66` |
| 运行时生效值来源 | `g_vad.begin(cfg.vad_rms, cfg.vad_min_ms, cfg.vad_sil_ms)` | `main.cpp:902-906` |
| 启动条件 | IDLE：`rms >= _rmsThreshold` 且持续 `now-_triggerMs >= _minVoiceMs`（默认 200 ms） | `energy_vad.cpp:187-214` |
| 结束条件 | SPEAK：`rms >= _endThreshold` 时刷新 `_lastVoiceMs`；否则 `now-_lastVoiceMs >= _silenceMs` → END | `energy_vad.cpp:231-252` |
| END 驻留 | END 只维持一次 `update()`，下一帧自动回 IDLE | `energy_vad.cpp:266` |
| 其他终止路径 | 无独立的「最短录音」「最大时长」强制终止；END 唯一入口即上式 | 全文件确认 |

### 3.2 由此得到一条硬约束

进入 SPEAK 时 `_lastVoiceMs = now`（`energy_vad.cpp:206`）。此后只有 `aboveEnd` 为真才刷新它。因此：

```
SPEAK 期墙钟时长 ≥ _silenceMs（生效值），恒成立
```

再结合上传侧：一个 session = 一次 IDLE→SPEAK→END，样本内容 = pre-roll（≤4000 样本）+ SPEAK 期 PCM 样本，**不含 END 之后的任何静音**。于是：

```
WAV 标注时长 ≈ (preRoll样本 + SPEAK样本) / 16000
            ≥ SPEAK墙钟时长 × f_PCM / 16000
            = SPEAK墙钟时长 × r
            ≥ silenceMs_生效 × r
```

**这条不等式是本报告全部定量推断的地基。**

---

## 4. T4 NVS 只读分析

| 项 | 结论 | 位置 |
|---|---|---|
| namespace | `voice_ai` | `config/device_config.cpp` |
| key | `vad_sil`（另有 `vad_rms`、`vad_min`） | 同上 |
| 缺 key 默认值 | 仅在**整体**走 `loadDefaults()` 时生效（`cfg_ver` 不匹配）；`loadFromNVS()` 内**无逐键缺失兜底** | `device_config.cpp:240-242` vs `:278-280` |
| 非法值处理 | **无任何 clamp/范围校验**，`(uint32_t)prefs.getInt(...)` 直接赋用；负值会转成极大无符号 | 同上 |
| 加载日志 | 只打印 `vad_rms`，**不打印 `vad_sil` / `vad_min`** | `device_config.cpp:252-256`、`:287-291` |
| 网页写入 | `input id="vad_sil" min="0" max="4294967295"`，服务端仅 `parseU32` 成功即接受 → **允许写入 0** | `web/config_web.cpp:445`、`:574` |
| 其他覆盖路径 | RuntimeConfig 启动时从 `DeviceConfig` 组装后传入 `g_vad.begin()`；未见第二处写 `vad_sil` | `main.cpp:902-906` |

**结论**：`vad_sil` 实际生效值 **当前无法确定**（读取 NVS 需操作设备，超出只读边界）。但代码可确认一条**已证实缺陷**：`vad_sil = 0` 或异常小值是**可写入、可加载、无告警**的。

> 若 `_silenceMs = 0`，SPEAK 会在**第一个** `rms < endThreshold` 的窗口立刻 END（`now - _lastVoiceMs >= 0` 恒真）。这会精确产生 §6 观测到的全部形态：录音极短、末尾停在语音内部、长会话永不收尾。

**后续最小只读验证方法**：
1. `energy_vad.cpp:247-251` 的 END 日志**已经打印生效 `silence=%ums`**。只要有一份历史串口日志，该字段即为**直接证据**。
2. 网页端仅浏览（GET）不提交，读取 `vad_sil` 输入框回显值。

---

## 5. T5 `_waitingForPlayback` 丢弃路径

### 5.1 状态机（源码拼合）

```
VAD_END (mic_uploader.cpp:811-935)
  ├─ 若 uploadCount>0 → 发尾块
  ├─ sendReport(total)            :912
  ├─ _waitingForPlayback = true   :930
  └─ _sessionActive = false       :932

run() 每轮 (mic_uploader.cpp:406-411)
  if (_waitingForPlayback) { discardMicSamples(); return; }   ← 不更新 VAD、不写 pre-roll

discardMicSamples() = _mic->poll();  _mic->clear();   ← Ring 被读走并清空（真丢，不保留）

解除点唯一：notifyPlaybackDone()  (:164-183)
  → _waitingForPlayback = false;  _cooldownUntilMs = millis() + 500
调用方：main.cpp:1149、main.cpp:1289（PLAY 流程结束）
```

### 5.2 逐项回答

| 问题 | 结论 |
|---|---|
| VAD END 后状态流转 | END → 发尾块 → `sendReport` → `_waitingForPlayback=true`、`_sessionActive=false` → END 下一帧回 IDLE，但上传器已不再调 `update()` |
| 何时置位 | 仅 `mic_uploader.cpp:930`（另有 `:817-822` 空会话路径） |
| 持续条件 | 直到 `notifyPlaybackDone()` 被调用；**无超时、无兜底** |
| 期间 `discardMicSamples()` 是否持续 | 是，每一轮 `run()` 都执行，Ring 被读空丢弃 |
| Ring 数据是读走丢弃还是保留 | **读走丢弃**（`_mic->clear()`） |
| 是否有其他路径继续接收 ADC | 有：`discardMicSamples()` 内部仍调 `MicAdc::poll()`，ADC/DMA **仍在运行**，只是数据被丢；VAD 得不到任何样本 |
| 播放结束后下一次会话如何开启 | `notifyPlaybackDone()` → 清标志 + 500 ms cooldown（期间继续 discard，结束再清一次 Ring）→ 恢复监听 |
| 是否存在用户继续说话被整个状态机忽略 | **存在，且是必然**。END 之后到 PLAY 播完的整段时间内，用户语音 100% 被丢弃 |
| 若 PC 永不发 PLAY 会怎样 | **永久静默**，直到设备重启。这是独立于主线的**高危缺陷**（已证实于代码） |

### 5.3 对 OP-4B.1C「16.2 s 空窗」论断的核对

- 该日 243 个文件、242 个相邻间隔：**min 4.29 / p25 9.47 / 中位 15.49 / p75 27.66 / p90 80.28 / max 17217 s**
- 落在 10–25 s 的间隔：**108 / 242（45%）**
- 落在 15.0–17.5 s 的间隔：**16 处**（含 15.27 / 15.54 / 15.96 / 16.20 / 16.31 / 16.55 / 16.77 s 各一例）
- 170842→170858 的间隔落在该分布的**峰区，不是异常**

> **判定**：以「16.2 s 空窗」作为 `_waitingForPlayback` 的证据**不成立**。该机制确实会造成丢音，但**不能**用这个空窗佐证；因果链在本轮被切断。若需取证，须在串口日志上对齐 `[mic] session end ... waiting for PLAY` 与 `[mic] cooldown done, listening again` 的时间戳。

---

## 6. T6 WAV 交叉分析（只读离线统计）

样本集：`data/esp32_recordings/2026-11-23/`，243 个 `.wav` + 243 个同名 `.json`。

### 6.1 格式与元数据一致性

| 项 | 结果 |
|---|---|
| WAV 头采样率 / 声道 / 位宽 | 全部 `16000 Hz / 1 ch / 16 bit` |
| `declared_bytes == pcm_bytes` | **243/243 成立** → 传输层如实声明，无 RPTF 截断 |
| `wav_bytes == pcm_bytes + 44` | **243/243 成立** → 标准 44 B 头，无附加块 |
| 末帧幅值 | peak 最小值 1250，**无全零/空文件**，无饱和伪影 |

### 6.2 长度分布

| 指标 | 值 |
|---|---|
| 样本数 n | min 2432 / 中位 8928 / max 627441 |
| 标注时长 `duration_s` | min **0.150** / p25 0.340 / 中位 **0.560** / p75 1.210 / max **39.220** |
| `dur ≤ 0.35 s` | **62 / 243（26%）** |
| `dur ≥ 5 s` | 11 / 243 |
| 5152 样本簇 | 28 次（含 5088 共 33 次） |
| 10028 / 10029 | 各 2 次 |

分桶（样本数）：`≤5152: 51`，`5153–10029: 87`，`10030–20000: 45`，`20001–50000: 38`，`50001–100000: 13`，`>100000: 9`。

### 6.3 结构分析

- 5152 = 4000（满 pre-roll）+ 1152 尾部；5088 = 4000 + 1088。二者与「pre-roll 一次性排空 + 尾块发送」的代码路径**完全吻合**。
- 段内能量（阈值 `|x|≤200` 的静音占比）：`0–352` 段 0.20–0.40、`352–4000` 段 0.26–0.38、`4000–end` 段 0.18–0.58；对应 RMS 分别为 247–532、289–477、247–343。
  → **整段都处于「有信号」区间，底噪量级 250–530 RMS，与 VAD 的 `endThreshold≈300`（默认 `vad_rms=500` 的 60%）同量级。** 这解释了为何短文件在语音间隙就被收尾、而长文件（39 s，块 RMS 中位 459 > 300）**永不满足静音条件所以永不 END**。
- 块边界连续性（相邻 32/512/1600 网格的边界步长 ÷ 块内平均步长）：`1600 网格 0.45–1.70`、`512 网格 0.84–1.08`、`32 网格 1.03–2.18`
  → **512/1600 边界上波形基本连续，未见大段样本跳变**，不支持「Ring 溢出造成大规模丢样」。

### 6.4 必须写明的边界

1. WAV 头标注 `16000` 是**播放端解释参数**，由 PC 落盘时写入，**不证明 ADC 或 PCM 的实际速率**。
2. 缺运行时计数与墙钟时间戳，**不得由文件长度反推真实 ADC 率**；任何此类反推只能作为「假设下的期望值」。
3. 末尾静音：本轮以 `|x| ≤ 200` 逐样本口径统计，`trail_ms` 中位数 **0.0 ms**；OP-4B.1C 采用「末尾 116.8 ms 底噪」的表述。两者**阈值口径不同**（§6.3 已显示底噪普遍 >200），因此**既不互相否定，也不互相支持**，需统一到 `endThreshold`（≈300 RMS）口径后重测。
4. F0 估计（前序轮次）：中位 120–214 Hz，落在人类语音典型区间；若存在 4.2× 时基压缩，F0 会被系统性抬到 500 Hz 附近并大量触顶——实测未见该形态。**可作为「不存在 4.2× 压缩」的旁证，但不能单独排除 1.5–2×**。

---

## 7. T7 统一时间模型与 0.42× 严格审核

### 7.1 四时基换算总表

| 时基 | 尺度（单位） | 与真实时间的换算 | 与标注 16 kHz 的关系 | 可观测性 |
|---|---|---|---|---|
| **ADC 时间** | ADC 样本（DMA 帧） | `T_真实 = N_ADC / f_ADC` | 经 0.319993 抽取后映射为 PCM | `f_ADC` 未知（仅请求 50 kHz） |
| **PCM 时间** | PCM 样本（`_outRing`） | `T_真实 = N_PCM / f_PCM`，`f_PCM = f_ADC × 0.319993` | 写入 WAV 头 16 kHz → `T_WAV = N_PCM/16000` | `f_PCM` 未知 |
| **VAD 时间** | 墙钟毫秒（`millis()`） | 恒等：1 ms = 1 ms 真实时间 | **完全独立**，与 `r` 无关 | 串口 `[vad] END ... silence=%ums` 可直接读 |
| **WAV 时间** | 标注秒（`n/16000`） | `T_WAV = T_真实 × r`，`r = f_PCM/16000` | 即标注时长本身 | 可直接统计（已做） |

### 7.2 对 0.42× 的逐项审核

| 审核项 | 结论 |
|---|---|
| 分子/分母各是什么 | 分子 = `f_PCM`（PCM 实际输出率），分母 = `16000`（WAV 标注率）；`r = f_PCM/16000` |
| 是样本数量比例还是时间压缩比例 | **是时间压缩比例**（标注时长 / 真实时长）。注意它**不等于** phaseStep 的 0.319993 设计比 |
| `T_WAV = T_真实 × r` 方向 | **正确**；反向 `T_真实 = T_WAV / r` 亦正确。OP-4B.1C 的方向表述无误 |
| `700 ms` 门限应乘还是除 | 静音门限本身是**墙钟毫秒，无需换算**；只有折算成「标注样本数 / 标注时长」时才乘 `r`：`N_标注样本 = silenceMs × r × 16` |
| 真实静音 = 294 ms 的前提 | 前提是 `silenceMs_生效 = 700 ms` 且 `r = 0.42`：`700 × 0.42 = 294 ms` 标注时长。**该前提未获独立证据** |
| 真实静音 = 1667 ms 的前提 | 前提是把标注时长 ÷ `r=0.42` 当作「真实→标注」的换算方向**用反**，属用法错误 |
| 0.42 能否证明来自真实运行数据 | **不能**。它是「先假定 700 ms 生效，再用 WAV 总长 0.627 s 解出 r」的**反解值**，属循环论证：用 700 ms 推出 r，再用 r 解释 700 ms |
| 与 OP-4B.1B 的 12 kHz 观测是否自洽 | **不自洽**：ADC=12 kHz → `r=0.24`；ADC=21 kHz → `r=0.42`。两者相差 1.75 倍 |

**判定：0.42× 标为「假设」，不得作为根因。**

### 7.3 数据对「700 ms 生效」的直接挑战（本报告最强定量结论）

由 §3.2 不等式，对 `r` 的两种取值讨论：

- **情形 A：`f_PCM ≈ 16000`（`r≈1`，PCM 时基正常）**
  则 `T_WAV ≥ silenceMs_生效`。实测 `dur` 最小 **0.150 s**、`dur ≤ 0.35 s` 有 **62 个（26%）**、中位 **0.560 s**。
  → 必须有 `silenceMs_生效 ≤ ~150 ms`（甚至更小）。**默认 700 ms 绝未生效。**

- **情形 B：`silenceMs_生效 = 700 ms`（NVS 默认/未被覆盖）**
  最短文件要求 `T_WAV ≥ 0.700 × r` → `r ≤ 0.150/0.700 = 0.214` → `f_PCM ≤ 3 429 Hz` → `f_ADC ≤ 10 717 Hz`。
  而 `phaseStep=20971` + ADC≈12 kHz 应得 3 840 Hz（尚在边界），ADC=50 kHz 应得 16 kHz（完全不满足）。**62 个极短文件把 `f_PCM` 压到 ≈3.4 kHz 以下，与任何已知 ADC 观测都不能干净地同时满足。**

**由此得出互斥结论（必居其一）**：

1. `silenceMs_生效` 远小于 700 ms（NVS 被改小 / 传参错 / 写 0），PCM 时基基本正常；或
2. `silenceMs = 700 ms` 生效，而 `f_PCM` 极低（≈1.6–3.4 kHz），即 ADC 实采远低于 12 kHz。

情形 1 与「F0 落在人声区间、512/1600 边界连续、传输无截断」相容；情形 2 与 OP-4B.1B 的 12 kHz 观测、以及 0.42 的推导均不相容。**故情形 1 可能性显著更高，但因缺串口日志，仍归为「有较强证据支持」而非「已证实」。**

> 情形 1 的一个更具体子假设（与全部观测最吻合）：`silenceMs_生效 = 0`。
> 此时 SPEAK 在第一个 `rms < endThreshold` 的窗口立即 END，录音长度 = 触发点到该窗口的样本，因而极短且**末尾停在语音内部**；而底噪长期 >300 的长会话永不 END，产生 39 s 长文件。这两类形态在数据中同时存在，正是该假设的指纹。

---

## 8. 根因分级

| 级别 | 根因 | 证据强度 | 说明 |
|---|---|---|---|
| **R1（主因，高置信）** | VAD 静音门限的**生效值**与默认 700 ms 严重不符（极可能为 0 或极小），导致会话在语音间隙被截断 | 有较强证据支持（长度分布 + §3.2 不等式 + 底噪/阈值同量级） | 待串口 `[vad] END ... silence=Nms` 一行日志即可升级为已证实 |
| **R2（主因，高置信）** | 底噪（RMS 250–530）与 `endThreshold`（默认 300）同量级，VAD 在无语音时也反复进入/退出 SPEAK，产生大量伪触发与超长会话 | 有较强证据支持（同一批文件同时存在 0.15 s 与 39 s 两极） | 需与 R1 同修，否则单改门限仍会误触发 |
| **R3（结构缺陷，已证实）** | `_waitingForPlayback` 无超时兜底，期间所有麦克风数据被丢弃；PC 不发 PLAY 则永久静默 | 已证实（代码） | 与「截断」不同性质：造成**漏拍**而非截断 |
| **R4（配置链缺陷，已证实）** | `vad_sil` 无范围校验、网页允许写 0、加载日志不打印生效值 | 已证实（代码） | 使 R1 成为「可发生且不可观测」的缺陷 |
| **R5（潜在，未验证）** | ADC 真实率 ≠ 50 kHz 时，写死 `phaseStep=20971` 会引入 `r ≠ 1` 的时基压缩 | 尚未验证（无运行时计数） | 需 `_statSamples` 速率 + 墙钟窗口才能定量 |
| **R6（潜在，未验证）** | `_outRing` 覆盖式丢样 + 主循环阻塞，可能造成样本丢失式压缩 | 尚未验证（边界连续性检测**未发现**大段跳变，倾向不支持） | 需 `_statOverflow` 增长情况 |
| **R7（不成立）** | OP-4B.1C 的 `r≈0.42` 作为根因 | 已驳回（循环论证，且与 12 kHz 观测冲突） | 降级为假设 |
| **R8（不成立）** | 以 16.2 s 空窗佐证 `_waitingForPlayback` | 已驳回（统计常态） | 该机制仍存在，但证据链须重做 |

---

## 9. 最小修复方案与实施顺序

> 原则：先「可观测」再「改行为」，每阶段可独立回滚，绝不一次改多处。

**P0-1 加观测（不改行为）**
- `logDmaStats()` 增加 `Δsamples/Δms` 打印（`_statSamples` 差分 ÷ 墙钟），得到 ②DMA 产生率与 ④`processSample` 率；
- `MicAdc` 增加 `ΔoutCount` 计数，得到 `f_PCM` 实测值 → 直接定量 `r`；
- `energy_vad.cpp:247` 的 END 日志已含 `silence=%ums`，**保留并补打印 SPEAK 墙钟时长与样本数**；
- `device_config.cpp` 在 `[config] loaded from NVS` 中补打印 `vad_min`、`vad_sil`。
- **验收**：一次 60 s 会话即可同时得到 `f_ADC`、`f_PCM`、`r`、`silenceMs_生效`、SPEAK 时长 → R1/R5/R6 全部定量。

**P0-2 消除永久静默（独立缺陷，可并行）**
- 给 `_waitingForPlayback` 加超时（建议 `MIC_PLAYBACK_WAIT_TIMEOUT_MS = 15000`）：超时后清标志、`sendReport` 标记异常、恢复监听并清 Ring，同时串口告警。
- **验收**：故意不发送 PLAY，15 s 后应看到恢复监听日志且下一次录音正常。

**P1-1 修正 VAD 与样本率的耦合**
- 二选一：①让 `update()` 的 `sampleRate` 参数真正参与（把样本数换算为毫秒后与 `_silenceMs` 比较）；②保持墙钟，但把「最小语音段」改为按样本数判定，消除「样本率变化 → 判定漂移」。
- 同时把 `endThreshold` 从固定 `rms×0.6` 改为可配，或引入噪声底自适应（`end = max(rms×0.6, 底噪×1.5)`），解决 R2。
- **验收**：安静房间与风扇噪声下，同一段说话产生相同的会话数与时长。

**P1-2 配置合法性**
- `loadFromNVS()` 对 `vad_sil` 钳制（建议 50–3000 ms）、`vad_min` 20–2000 ms、`vad_rms` 50–4000；越界回落默认并打印告警。
- `config_web.cpp:445` 的 `min="0"` 改为 `min="50"`，`max` 收窄到合理值。

**P2 消除写死采样比**
- `phaseStep` 由运行时实测 `f_ADC` 与目标 16 kHz 计算（或做成可配置），并在启动日志打印实际比例，规避 R5。

**实施顺序**：P0-1 → P0-2 →（拿到数据后）P1-1/P1-2 → P2。**P0-1 未完成前不建议改动 VAD 行为参数**，否则仍属盲修。

---

## 10. 下阶段建议

1. **OP-4D.1（取证）**：落地 P0-1 的纯观测改动，跑 3 段场景（静音 30 s / 正常说话 / 带风扇噪声），回收 `f_ADC / f_PCM / r / silence生效值 / SPEAK 时长` 五个数，并落盘串口原始日志。这是唯一能把 R1/R5/R6 从「推断」变「证实」的动作。
2. **OP-4D.2（验证 0.42 的去留）**：用实测 `r` 重算「700 ms 折算后的标注时长」，与 5152/10029 簇对照；如仍不能解释，则 `0.42` 正式废弃，并在 `OP4B_1C_TRUNCATION_ROOTCAUSE_REPORT.md` 追加勘误，注明该结论为假设且已被数据否证。
3. **OP-4D.3（修复）**：按 P1 顺序改 VAD 判定与配置校验；每次只改一处并复采同一批场景做回归。
4. **OP-4D.4（回填 ASR）**：时基问题解决后重跑 Whisper，验证 OP-4B.1B 的「识别全错」是否随之解除；若未解除，才把方向转回频带/增益/麦克风前端（`MAX9814` 增益、DC 偏置、`MIC_GAIN_SHIFT`）。
5. **文档勘误**：`OP4B_1C` 报告中「16.2 s 空窗印证 `_waitingForPlayback`」与「r≈0.42」两项需按本报告 §5.3 / §7.2 修订。

---

## 11. 验收必答（八问）

| # | 问题 | 答复 |
|---|---|---|
| 1 | 实际 ADC 采样率是否已知 | **未知**。只有请求值 50 kHz（`MIC_DMA_SAMPLE_HZ`）。`_statSamples` 已有累计计数、`MIC_DMA_STAT_LOG_MS=30 s` 已有日志通道，但本轮禁止读设备，故无实测值 |
| 2 | PCM 输出率是否已知 | **未知**。设计值 `f_ADC × 0.319993`：若 ADC=50 kHz 则为 15 999.6 Hz；实际取决于真实 `f_ADC`，未测 |
| 3 | 700 ms 门限按何等时间基准计算 | **墙钟毫秒**（`millis()`），与采样率、样本数完全无关；`update()` 的 `sampleRate` 参数被忽略 |
| 4 | NVS 是否覆盖默认 VAD 门限 | **当前无法确定**（禁读设备）。代码上完全可能：无逐键兜底、无范围校验、网页可写 0、日志不打印生效值 |
| 5 | VAD 是否提前结束 | **有较强证据支持「会」**：62 个 `dur ≤ 0.35 s` 文件与「SPEAK ≥ silenceMs」的硬约束冲突，除非 `silenceMs_生效 ≤ 150 ms` 或 `f_PCM ≤ 3.4 kHz` |
| 6 | `_waitingForPlayback` 是否致后续语音被丢弃 | **是**（代码已证实）：期间 `discardMicSamples()` 持续把 Ring 读空丢弃，且无超时兜底。但**不能用 16.2 s 空窗佐证**（该间隔为当日统计常态） |
| 7 | 0.42× 换算方向是否正确 | **方向正确**（`T_WAV = T_真实 × f_PCM/16000`），但**数值不能采信**：由「假定 700 ms 生效」反解而来，属循环论证，且与 ADC≈12 kHz 观测（应得 0.24）冲突 |
| 8 | 下一步最小修复应针对哪里 | **先加观测**（`f_ADC`/`f_PCM`/`silence生效值` 三项日志，零行为变更）；**并行**给 `_waitingForPlayback` 加 15 s 超时兜底。拿到数据后，再改 VAD 门限判定与 `vad_sil` 校验 |

---

## 附录 A：关键源码锚点

| 主题 | 位置 |
|---|---|
| DMA 配置（请求 50 kHz / TYPE2 / store / intr） | `audio/mic_adc.cpp` dmaStart |
| 单块读取（4096 B，timeout=0） | `audio/mic_adc.cpp` readRawBatch |
| `_statSamples++` 与 TYPE2 校验 | `audio/mic_adc.cpp:300-317` |
| `phaseStep = 20971` | `audio/mic_adc.cpp:336` |
| 相位累加与抽取 | `audio/mic_adc.cpp:398-412` |
| `_outRing` 覆盖式溢出 | `audio/mic_adc.cpp:436-439` |
| `poll()` 2 ms 节流，每次一块 | `audio/mic_adc.cpp:494-521` |
| `logDmaStats` 30 s 周期 | `audio/mic_adc.cpp:463-484`、`mic_adc.h:109` |
| `MIC_ADC_MAX_VALUE=4095`、`MIC_LP_ALPHA_FIXED=6554` | `mic_adc.h:43`, `:67` |
| VAD 墙钟计时 | `energy_vad.cpp:168`、`:243` |
| VAD 忽略 sampleRate | `energy_vad.cpp:108` |
| VAD 默认 `_silenceMs=700` / `begin` 覆盖 | `energy_vad.cpp:52`、`:66` |
| VAD END 日志（含 `silence=%ums`） | `energy_vad.cpp:247-251` |
| `g_vad.begin(cfg...)` 传参 | `main.cpp:902-906` |
| `notifyPlaybackDone` 调用点 | `main.cpp:1149`、`main.cpp:1289` |
| `_waitingForPlayback` 丢弃分支 | `mic_uploader.cpp:406-411` |
| cooldown 丢弃分支 | `mic_uploader.cpp:418-444` |
| VAD_END 置位 | `mic_uploader.cpp:930` |
| `discardMicSamples` 实现 | `mic_uploader.cpp`（`poll()` + `clear()`） |
| `UPLOAD_ACCUM_SAMPLES=1600` / `VAD_PRE_ROLL_MS=250` | `mic_uploader.cpp:33-35` |
| `MIC_PLAYBACK_COOLDOWN_MS=500` | `mic_uploader.h:67` |
| `_vad->update(samples, n, 16000)` | `mic_uploader.cpp:554-558` |
| 上传读取 `samples[512]` | `mic_uploader.cpp` run() |
| NVS 加载（无校验、日志缺项） | `config/device_config.cpp:240-256` |
| 默认值回落 | `config/device_config.cpp:278-291` |
| 网页 `vad_sil` 允许 0 | `web/config_web.cpp:445`、`:574` |

## 附录 B：本轮执行边界声明

- 未修改任何源码 / 配置 / NVS / 固件分区；未执行编译、烧录、复位或任何设备操作。
- 未读写设备运行状态，未启动或停止 PC 端服务。
- `data/esp32_recordings/2026-11-23/` 下 243 组文件全程只读（仅 `wave` 打开与 `json.load`）。
- 未做任何 Git 写操作，未改动独立探针工程。
- 全部统计脚本与中间输出仅写入会话 temp 目录。
- 本报告为新增独立文件，未触碰任何既有报告。
