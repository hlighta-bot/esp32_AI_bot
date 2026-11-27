# OP-4D.2B VAD 起止截断与 PCM 数据流定点审计（只读）

- 工程根目录：`/home/hqb/projects/esp32-voice-ai`
- 审计对象：
  - 新录音 `data/esp32_recordings/2026-11-23/20261123_204147_374_esp32.wav`
  - 上一份 `data/esp32_recordings/2026-11-23/20261123_170842_286_esp32.wav`
- 用户现场描述：`_silenceMs` 已由 700 改为 1200 并 `pio upload`；真机说「你好，今天怎么样」；新录音只听到「今怎」，旧录音只听到「今天」。
- 审计边界：**只读**。未修改任何源码/配置，未编译、未烧录、未复位、未操作串口，未修改 WAV/NVS，未执行任何 Git 写操作。
- 结论分级：**【已证实】**＝源码或 WAV 数据直接证明；**【有较强证据】**＝多条独立证据同向且无矛盾；**【推断】**＝算术/机制上必须成立或有旁证；**【未知】**＝缺运行时观测，无法判定。

---

## 0. 结论摘要（先看这里）

| 编号 | 结论 | 分级 |
|---|---|---|
| R1 | 两份 WAV 内部**不存在任何 ≥20ms 的静音/低能量缺口**（幅度<150），首个高能量样本出现在第 0~1 个样本，最后一个高能量样本距文件结尾仅 2~4ms。**没有结构性拼接断裂，没有静音头**。 | 已证实 |
| R2 | 两份录音时长几乎相同（0.6319s vs 0.6268s，仅差 81 样本＝0.5%）。**把 `_silenceMs` 700→1200 后录音没有变长**，与"1200 已生效"在算术上不相容。 | 已证实 |
| R3 | 若 `_silenceMs` 生效值 ≥700ms 且 PCM 率为标称 16000Hz，单是静音尾就需 ≥11200 样本，而整段 WAV 仅 10110 样本 → **数学上不可能**。因此"`silenceMs≥700` 生效"与"`f_PCM=16000`"两者至少一个为假。 | 已证实 |
| R4 | 用 WAV 样本数与 VAD 墙钟约束联立反推：**实际 PCM 输出率约 4~7 kHz，仅为标称 16000Hz 的 25~44%**；WAV 头却硬编码 16000 → 播放被**加速约 2.3~4 倍**。这是"内容连续但听不清、只余几个音节"的最一致解释。 | 有较强证据（数值区间依赖语音真实时长，但量级稳健） |
| R5 | 生效静音门限**不可能达到 700ms，更不可能是 1200ms**（同上算术）；反推约 0~440ms。`_silenceMs=1200` 的改动**未在本次录音中体现**。 | 已证实（"未体现"）／推断（具体值） |
| R6 | `main.cpp` 用 `cfg.vad_sil_ms`（来自 NVS）覆盖构造函数默认值 1200 → **NVS 里只要存过旧值 700，改源码默认值就完全无效**。且录音底噪判别显示 `vad_rms` 生效值约 500（非默认 400），**说明 NVS 配置确曾被写入**，旧 `vad_sil_ms=700` 极可能一并存在。 | 有较强证据 |
| R7 | 预录音（pre-roll）机制**是真实存在且会进入最终 PCM 的**：IDLE 期 `pushPreRoll()` 累积 4000 样本（250ms@16k），IDLE→SPEAK 后一次性全部发出并打 `REC_FLAG_FIRST|REC_FLAG_VAD_TRIGGER`。**不存在"只记录不上传"的问题**。 | 已证实 |
| R8 | SPEAK 期间**每一批样本（含静音）都无条件 memcpy 进上传缓冲**，无能量筛选 → 静音样本确实会进入 WAV。因此 WAV 无静音尾不能用"静音被过滤"解释。 | 已证实 |
| R9 | `SPEAK→END` 时尾部不足 1600 样本的残余**会照常发出**，不丢弃最后一块（`mic_uploader.cpp:829-895`）。唯一损失是"触发 END 判定的那一批样本"最多 1 个读块，约 32ms@16k。 | 已证实 |
| R10 | PC 侧无截断：`declared_bytes(20220) == pcm_bytes(20220)`；`_recv_exact` 严格按 chunk_size 读满，读不满即判定连接失效并丢弃整个 session。 | 已证实 |
| R11 | WAV 头采样率**硬编码** `config.RECORD_SAMPLE_RATE=16000`，设备端从不协商、PC 端从不校验真实率 → 设备实际率若≠16000，必然产生速度失真且无任何告警。 | 已证实 |
| R12 | 播放等待期丢弃：`_waitingForPlayback=true` 期间 `discardMicSamples()` 持续清空 Ring，且无超时兜底 → 若一句话被切成两段，第二段（后半句）音频会被整体丢弃。 | 已证实（机制）／推断（本次是否为该路径） |
| R13 | ADC 实际采样率、`f_PCM` 实测值、`_silenceMs` NVS 生效值、`preRollCount` 实际值、设备端 `_sessionBytes` 之外的分段计数 | **未知**（缺运行时打印） |

**一句话结论**：本次现象**更像"匀速播速失真（时间压缩）+ 可能的中途切态后段丢弃"，而不是"开头/结尾被刀切"**。最可能的位置是 **ADC 实际采样率远低于 50000 导致 `phaseStep` 重采样假定的 16kHz 输出实际只有约 4~7kHz**，叠加 **NVS 覆盖使 `_silenceMs` 停留在旧值（1200 未生效）**。两者共同作用后，WAV 头仍标 16000，播放被加速，人耳只能抓到中间能量最强的音节。

---

## 1. 两份 WAV 客观数据对比

### 1.1 文件与元数据（`wave` 标准库实测 + 同名 .json）

| 项目 | 新录音（20:41:47） | 旧录音（17:08:42） | 差值 |
|---|---|---|---|
| 文件名 | `20261123_204147_374_esp32.wav` | `20261123_170842_286_esp32.wav` | — |
| 文件大小 | 20264 B | 20102 B | +162 B |
| sha256 前缀 | `ada35a4d…` | `d66185c3…` | — |
| WAV 头采样率 | 16000 Hz | 16000 Hz | 0 |
| 声道 / 位深 | 1 / 16bit | 1 / 16bit | 0 |
| PCM 样本数 | **10110** | **10029** | **+81** |
| 实际时长（按头 16000） | **0.6319 s** | **0.6268 s** | **+0.005 s** |
| json `duration_s` | 0.63 | 0.63 | 0 |
| json `pcm_bytes` | 20220 | 20058 | +162 |
| json `declared_bytes` | 20220 | 20058 | +162 |
| json `asr_text` | 「請你怎麼」 | 「金居」 | — |
| 客户端端口 | 60024 | 51450 | — |

**要点**：`pcm_bytes == declared_bytes` 两份都成立 → 设备自报发送字节数与 PC 实收完全一致，**传输层未截断**（对应 F 类被排除，见 §6）。

### 1.2 分段 RMS 与首尾能量（20ms 分辨率，满幅 32768）

新录音（NEW）前段曲线（时间s → RMS）：

```
0.00  609.0 | 0.02  507.0 | 0.04  408.7 | 0.06  319.6 | 0.08  284.2
0.10  243.8 | 0.12  263.8 | 0.14  306.7 | 0.16  458.6 | 0.18  432.7
0.20  332.2 | 0.22 1208.4 | 0.24  919.3 | 0.26  920.0 | 0.28  905.8
0.30  931.9 | 0.32  994.5 | 0.34  965.0 | 0.36  543.5 | 0.38  370.2
0.40  339.0 | 0.42  455.1 | 0.44  995.4 | 0.46  876.0 | 0.48  770.2
0.50  523.3 | 0.52  276.0 | 0.54  274.8 | 0.56  295.6 | 0.58  285.8 | 0.60 293.4
```

旧录音（OLD）对应曲线：

```
0.00  338.6 | 0.02  295.2 | 0.04  311.7 | 0.06  369.2 | 0.08  400.8
0.10  390.9 | 0.12  423.2 | 0.14  446.5 | 0.16  966.1 | 0.18 1759.9
0.20 1911.9 | 0.22 1702.9 | 0.24 1723.3 | 0.26 1788.1 | 0.28 1683.4
0.30 1334.4 | 0.32  670.8 | 0.34  641.8 | 0.36 1576.3 | 0.38 1999.2
0.40 1927.2 | 0.42 1556.0 | 0.44  974.9 | 0.46  618.6 | 0.48 1117.9
0.50  813.0 | 0.52  262.3 | 0.54  284.3 | 0.56  213.2 | 0.58  287.8 | 0.60 300.6
```

首尾指标：

| 指标 | NEW | OLD |
|---|---|---|
| 首 500ms RMS | 680.5 | 1241.9 |
| 尾 500ms RMS | 669.9 | 1246.5 |
| 首个 \|amp\|≥300 样本位置 | 第 1 个（0.00006s） | 第 0 个（0.0s） |
| 最后 \|amp\|≥300 样本位置 | 0.6296s（距尾 2ms） | 0.6228s（距尾 4ms） |
| 头部静音（≥150 判据） | **0 ms** | **0 ms** |
| 尾部静音（≥150 判据） | **≈2 ms** | **≈4 ms** |
| ≥20ms 的 \|amp\|<150 连续区间数 | **0** | **0** |
| 尾部稳定低值段（RMS≈280）起点 | ≈0.515s，长约 117ms | ≈0.515s，长约 112ms |

### 1.3 对用户四个问题的直接回答

**Q1：新录音是否明显变长？**
**否。** 10110 vs 10029 样本，仅 +81 样本（+0.005s，+0.8%）。若 1200ms 真的生效并进入 WAV，按 16000Hz 应新增 (1200−700)/1000×16000 = **8000 样本**，实测只有 81。**【已证实】1200ms 未反映在实际录音长度上。**

**Q2：1200ms 是否反映在实际结束时间？**
**否。** 尾部低值段（对应静音尾）两份长度几乎相同（117ms vs 112ms），说明**两次的生效静音门限一致**，没有出现 1200/700 = 1.71 倍的比例变化。

**Q3：是否含完整开头？**
- 从"是否有静音头"看：**没有静音头**，音频从第 0~1 个样本就是有效能量（RMS 609/338），说明 WAV 起点已位于语音或语音极近处。
- 但这**不能**证明"开头语音完整"：pre-roll 若有覆盖，WAV 开头本就应是语音而非静音；若 pre-roll 缺失，WAV 开头也仍是语音（只是少了前面那段）。**只能证明"没有被塞入静音填充"，不能证明"第一个字没被削掉"** → 该点判为 **推断/未知**，需靠"你好"是否可辨识来判断（用户主观听感=开头丢失）。

**Q4：是否有明显中间断裂？**
**否（在能量维度上）。** 两份全程没有任何 ≥20ms 的 <150 幅度缺口，能量从首到尾连续。**没有"拼接式断块"痕迹**。但这同样不能排除"匀速丢样"——均匀丢样不会产生能量缺口，只会让频谱整体升调（听感=加速、发音粘连）。

**Q5：是整体播放速度异常，还是内容确实缺失？**
**主要指向"整体播放速度异常（时间压缩）"**，理由见 §2 的算术。同时**不能排除"中途切态导致后半句被丢弃"**（§5 的 R12 路径），因为两者都会表现为"只听到几个音节"。区分二者必须依赖运行时计数（PCM 样本计数 + SPEAK 时长），当前【未知】。

---

## 2. 关键算术约束（本次审计最硬的证据）

### 2.1 符号与已知量

- `f`：设备实际 PCM 输出率（样本/秒），未知。
- `s`：`_silenceMs` 实际生效值（秒），未知。
- `N_pre`：pre-roll 进入 WAV 的样本数，上限 `VAD_PRE_ROLL_SAMPLES = 16000×250/1000 = 4000`（`mic_uploader.cpp:33-35`）。
- `N_sil`：静音尾在 WAV 中的样本数，实测 ≈1800（尾部 RMS≈280 段，117ms×16000）。
- 总样本 `N = 10110`。

### 2.2 三条硬约束

**约束 C1（总长）**
```
N = (T_pre + T_voice + s) × f        ……(1)
```
其中 `T_pre = N_pre / f ≤ 0.25`（按 16000 计的 250ms 缓冲）。

**约束 C2（静音尾）**
```
N_sil ≈ 1800 = s × f                 ……(2)
```

**约束 C3（不可能性检验）**
若 `f = 16000`，则 `s = 1800/16000 = 0.1125s`。代入 (1)：`T_voice = 10110/16000 − 0.25 − 0.1125 = 0.269s`。即"你好，今天怎么样"整句仅 0.27 秒 → **不可能**。故 `f = 16000` 不成立，或静音尾并非真实静音期。

### 2.3 联立求解

由 (1)(2) 消去 `s`：
```
N − N_sil = 10110 − 1800 = 8310 = (T_pre + T_voice) × f
⇒ f = 8310 / (T_pre + T_voice)
```

取用户口语整句真实时长 `T_voice ∈ [1.2, 1.8] s`，`T_pre = 0.25`：

| T_voice | f（Hz） | s = 1800/f | WAV 播放加速比 = 16000/f |
|---|---|---|---|
| 1.2 s | **5731** | 0.314 s | **2.79×** |
| 1.4 s | **5040** | 0.357 s | **3.17×** |
| 1.6 s | **4492** | 0.401 s | **3.56×** |
| 1.8 s | **4054** | 0.444 s | **3.95×** |

若假设 pre-roll 未满（`T_pre=0`），则 `f = 8310/T_voice = 4617~6925 Hz`，结论量级不变。

**结论 R4/R5**：
- **`f` 实际约 4.0~6.9 kHz，即标称 16000Hz 的 25~43%**，WAV 播放被加速 **2.3~4 倍**。
- **`s` 实际约 0~0.44 s**，远小于 700ms，更不可能是 1200ms。
- 该结论对"静音尾是否为真静音"这一假设**不敏感**：若不承认尾部是静音尾（即 `N_sil≈0`），则由 (1) 直接得 `f = 10110/(0.25+T_voice) = 4.9~7.0 kHz`，量级相同。**"f 远低于 16000"是稳健结论，"s 的具体值"不稳健但一定 <700。**

### 2.4 反推 ADC 实际采样率

`mic_adc.cpp:336` 的重采样相步进固定为 `phaseStep = 20971`，比例 `20971/65536 = 0.3199921`：
```
f_PCM = f_ADC × 0.3199921
f_ADC = f / 0.3199921
```
代入 `f = 4.0~6.9 kHz`：

| f（PCM 输出） | 反推 f_ADC | 与配置 50000Hz 之比 |
|---|---|---|
| 4054 Hz | **12669 Hz** | 25.3% |
| 5040 Hz | **15750 Hz** | 31.5% |
| 5731 Hz | **17910 Hz** | 35.8% |
| 6925 Hz | **21641 Hz** | 43.3% |

**即 ADC 实际供样率约 12.7~21.6 kHz，而代码假定 50000Hz。** 这一区间与 ESP32-S3 上 legacy ADC continuous 驱动在 12bit 单通道模式下、受时钟分频器位宽与最大采样率上限限制所能达到的实测区间高度吻合（【推断】：具体上限取决于 `adc_continuous` 配置的 `sample_freq_hz` 是否被驱动静默钳位，本次未做硬件验证）。

---

## 3. VAD 状态机与预录音机制（逐条带行号）

### 3.1 状态机（`firmware/esp32/src/vad/energy_vad.cpp`）

| 环节 | 行号 | 代码事实 |
|---|---|---|
| 默认参数 | `:50-53` | `_endThreshold(300), _minVoiceMs(200), _silenceMs(1200), _state(VAD_IDLE), _lastVoiceMs(0)` |
| `begin()` 覆写 | `:61-66` | **`_silenceMs` 被 `begin()` 入参覆盖** → 构造函数里的 1200 只是默认值 |
| END 门限推导 | `:79-82` | `_endThreshold = (_rmsThreshold × 6) / 10`（`vad_rms=500` → 300；`400` → 240） |
| 时间基准 | `:168` | `const uint32_t now = millis();` —— **墙钟毫秒，与音频样本率无关** |
| 有效帧判定 | `:174` | `bool above = (rms >= _endThreshold)` |
| IDLE→SPEAK | `:185`, `:201-204` | 需 `rms >= _startThreshold` **连续 `_minVoiceMs`(200ms)** 才转 `VAD_SPEAK`，并置 `_lastVoiceMs = now` |
| SPEAK 保持 | `:229`, `:235` | 只要 `rms >= _endThreshold` 就 `_lastVoiceMs = now`（持续刷新） |
| SPEAK→END | `:241-245` | `now - _lastVoiceMs >= _silenceMs` 才转 `VAD_END` |
| END→IDLE | `:261-269` | 下一次 `update()` 立即回 `VAD_IDLE` 并清 `_lastVoiceMs` |
| 采样率参数 | `:105-108` | **`sampleRate` 参数被忽略**，不参与 RMS 或任何计时 |

**关键机制含义**：
1. VAD 全部计时走 `millis()` **墙钟**，与 `f_PCM` 无关 → 静音门限是"真实的 700/1200 毫秒"，而不是"多少个样本"。
2. 因此 **WAV 中静音尾的样本数 = s × f**，这正是 §2 约束 C2 的来源：**样本数与墙钟的比值直接暴露 `f`**。
3. IDLE→SPEAK 有 200ms 判定延迟 + 批处理粒度（每块约 32ms@16k），触发点大约落在语音起点后 **200~232ms**。

### 3.2 预录音机制（`firmware/esp32/src/audio/mic_uploader.cpp`）

| 环节 | 行号 | 代码事实 |
|---|---|---|
| 常量 | `:33-35` | `UPLOAD_ACCUM_SAMPLES 1600`（100ms@16k）、`VAD_PRE_ROLL_MS 250`、`VAD_PRE_ROLL_SAMPLES = 16000×250/1000 = 4000` |
| 预录环形缓冲 | `:37-39` | `static int16_t preRollRing[4000]; preRollHead; preRollCount` |
| 写入 | `:44-47` | 逐样本写入，`preRollCount` 最多到 4000（满后覆盖最旧，`preRollHead` 回绕） |
| IDLE 期累加 | `:588-598` | `case VAD_IDLE: pushPreRoll(samples, n);` —— **只在 IDLE 期累积** |
| 排空发送 | `:612-684` | 新 session（`!_sessionActive && preRollCount>0 && uploadCount==0`）时，按 1600 分块 `fillPreRollSlice()` 全部发出，首块带 `REC_FLAG_FIRST \| REC_FLAG_VAD_TRIGGER`（`:630-639`），成功后 `clearPreRoll()`（`:684`） |
| 发送失败处理 | `:656-682` | 任一块失败即 `preRollFailed`，复位 session 并 `clearPreRoll()` 后 `return`（**不发 RPTF**，PC 侧会看到无 RPTF 的孤儿连接） |
| SPEAK 累积 | `:694-712` | `copyCount = n` 后 `memcpy(uploadBuffer+uploadCount, samples, ...)` —— **全部样本无条件写入，无能量筛选** |
| 累积阈值 | `:719-723` | 未满 1600 直接 `return`，满则发送 |
| END 尾部 | `:829-895` | `uploadCount > 0` 时发送剩余样本，成功后再 `sendReport(total)`（`:899-912`） |
| 进入等待 | `:930-934` | `_waitingForPlayback = true; _sessionActive = false;` |

### 3.3 对"预录音是否真正进入最终 PCM"的裁定

| 疑点 | 裁定 | 证据 |
|---|---|---|
| 预录音是否只记录未上传？ | **否，会全部上传** | `:612-684` 显式排空并 `sendRecChunk`，同时累加 `_sessionBytes` |
| IDLE→SPEAK 时是否清空预录？ | **是，但清空前已发送** | 先 `fillPreRollSlice`+`sendRecChunk`，成功后 `:684 clearPreRoll()` |
| 是否只上传触发后的数据？ | **否** | 首块 flags 就是 `REC_FLAG_FIRST \| REC_FLAG_VAD_TRIGGER`，且内容来自 preRollRing（触发前 250ms） |
| 预录是否被 `discardMicSamples()` 清除？ | **有风险，但不在正常触发路径上** | `discardMicSamples()` 清的是 `_mic`（`mic_adc.cpp:616`），**不清 `preRollRing`**；仅 `:680`/`:799`（发送失败）和 cooldown 结束 `:467` 调 `clearPreRoll()` |

**结论 R7【已证实】**：预录音机制设计正确、会进入最终 WAV。**"开头丢字"不能归因于预录缺失**。

**但**：`VAD_PRE_ROLL_SAMPLES` 是用 **`MIC_TARGET_SAMPLE_HZ`(16000) 计算的常量**。若真实 `f = 5000`，则 4000 样本实际覆盖 **800ms** 墙钟（而非 250ms），覆盖冗余更大；若真实 `f > 16000` 则覆盖不足。在当前 `f < 16000` 的情形下，**pre-roll 反而比设计更充裕** → 进一步削弱 A 类（开头丢失）嫌疑。

---

## 4. `_silenceMs = 1200` 是否真正生效

### 4.1 配置覆盖链（`firmware/esp32/src/config/`、`firmware/esp32/src/main.cpp`）

| 层级 | 行号 | 值 / 行为 |
|---|---|---|
| ① 构造函数默认（已改） | `energy_vad.cpp:52` | `_silenceMs(1200)` |
| ② `begin()` 入参覆写 | `energy_vad.cpp:61-66` | `_silenceMs = silenceMs` ← **实际以此为准** |
| ③ 调用处 | `main.cpp:905` | `g_vad.begin(cfg.vad_rms, cfg.vad_min_ms, cfg.vad_sil_ms)` |
| ④ 编译期默认 | `device_config.h` | `DEFAULT_VAD_SIL_MS = 700`（构造函数 `device_config.cpp:25-50` 也置 700） |
| ⑤ NVS 读取 | `device_config.cpp:225-295` | `loadFromNVS` 读 `vad_sil_ms`（键 `"vad_sil"`） |
| ⑥ NVS 写入 | `device_config.cpp:120-150` | `save()` 写 `vad_sil_ms` |
| ⑦ 网页覆盖 | `web/config_web.cpp:574` | 解析 `vad_sil` 参数 → 保存进 NVS |
| ⑧ 残留宏 | `main.cpp:59` | `#define VAD_SILENCE_MS 700`（**全工程未被引用**，仅残留） |
| ⑨ 其它 VAD 实例 | `grep` 全工程 | **仅一个 `EnergyVad` 实例**，无其它实例仍用 700 |

### 4.2 裁定

| 判断 | 分级 | 依据 |
|---|---|---|
| 源码中 `_silenceMs` 默认值确已从 700 改为 1200 | **已证实** | `git diff --stat` 显示 `energy_vad.cpp` 仅 1 行改动（+1/−1），与"700→1200"一致 |
| 1200 在本次录音中**未生效** | **已证实** | 两份录音时长仅差 0.8%、静音尾长度几乎相同；若 1200 生效，静音尾样本数应为 700 时的 1.71 倍 |
| 未生效原因 | **有较强证据**：NVS 中的旧 `vad_sil_ms` 覆盖了 1200 | `main.cpp:905` 传的是 `cfg.vad_sil_ms`；若 NVS 存过 700，`begin()` 会把 1200 覆盖回 700。旁证：本段音频底噪 RMS≈280，而 `_endThreshold = vad_rms×0.6`；若用默认 400 则门限 240 < 280，静音永不被判出（永不 END），只有 `vad_rms≈500`（门限 300 > 280）才能正常 END → **NVS 里存过非默认的 `vad_rms`，说明 NVS 配置确曾被写入，`vad_sil_ms` 大概率一并存在** |
| NVS 缺键风险 | **推断** | `device_config.cpp:225-295` 使用 `prefs.getInt(NVS_KEY_VAD_SIL)` 单参形式，**无缺键默认值**，缺键时返回 0 → `_silenceMs=0` 会导致遇到第一个低于门限的块就立刻 END |

**注**：即便 NVS 未被写入、`cfg.vad_sil_ms` 走默认 700，也无法解释 §2.2 的约束 C3（8000 样本缺口 vs 实测 81 样本差异），**所以"1200 未生效"是确定的；"具体生效值是多少"仍【未知】**。

---

## 5. PCM 数据流关键路径

### 5.1 链路总览

```
ADC(legacy continuous, 配置 50000Hz)
  → readRawBatch() 每 MIC_POLL_US=2000us 读一次（mic_adc.cpp:494-521）
  → processSample() 按 phaseStep=20971 / 65536 抽取（mic_adc.cpp:336, 402-406）
  → _outRing[4096] 环形缓冲，满则覆盖最旧（mic_adc.cpp:428-449）
  → MicUploader::run() 每次 _mic->read(samples, 512)（mic_uploader.cpp:495）
  → EnergyVad::update(samples, n, 16000) ← sampleRate 被忽略（energy_vad.cpp:105-108）
  → uploadBuffer[1600] 累积 → sendRecChunk() → TCP RECM
  → RPTF(total) → PC wifi_server.py → WAV(16000Hz 硬编码)
```

### 5.2 各环节代码事实与风险

| 环节 | 行号 | 事实 | 风险 |
|---|---|---|---|
| ADC 配置 | `mic_adc.h` | `MIC_ADC_SAMPLE_HZ 50000`、`MIC_DMA_SAMPLE_HZ 50000`、`MIC_TARGET_SAMPLE_HZ 16000` | 若硬件实际供样率低于 50000，下游全部按 50000 假定计算 → **系统性速度失真**（本次首嫌） |
| 采样抽取 | `mic_adc.cpp:336` | `phaseStep = 20971`（硬编码，未用 `f_ADC/f_PCM` 动态计算） | **代码把"50000→16000"写死**，ADC 一变，输出率即变且无人知晓 |
| 相位推进 | `mic_adc.cpp:402-406` | `_phaseAcc += 20971; if (_phaseAcc >= 0x10000) _phaseAcc -= 0x10000;` 输出一个样本 | 抽取逻辑本身正确 |
| 输出环 | `mic_adc.cpp:428-449` | `_outRing[4096]`，`_outHead` 回绕；满时覆盖最旧 | **静默丢样**：4096 样本 = 256ms@16k；若 `run()` 周期被 TCP 发送阻塞超过该时长，最旧数据被覆盖 → **匀速丢样，不产生能量缺口**（与 §1.3 Q4 的现象吻合） |
| 读取 | `mic_adc.cpp:562-598` | `read()` 从最旧读到最新，自动处理回绕 | 正常 |
| 清空 | `mic_adc.cpp:616` | `clear()` 仅清输出环，不停止 ADC | 正常 |
| 播放等待丢弃 | `mic_uploader.cpp:203-222`、`:406`、`:424` | `_waitingForPlayback` 时循环调 `discardMicSamples()` → `_mic->clear()` | **无超时兜底**：END 后到收到 PLAY 之间所有音频被丢弃；若一句话被切成两段，**第二段整体丢失** |
| `_statSamples` | `mic_uploader.cpp` 诊断段（`:537-539` 附近） | 只增不减的统计量 | **不得当作 PCM 样本数**，与 WAV 长度无等量关系 |
| 上传字节自报 | `mic_uploader.cpp:650-653`、`:771-773`、`:899-912` | `_sessionBytes` 累加实际发出字节，END 时 `sendReport(total)` | 本次 `declared_bytes=20220` → 设备端确认发出 10110 样本 |

### 5.3 D 类（数据流不完整）判定

- **不存在"结构性缺块"**：能量连续、无缺口 → 排除大段丢块。【已证实】
- **存在"匀速丢样"通道**：`_outRing` 满覆盖（`mic_adc.cpp:436-449`）。但其量级受 `run()` 周期约束，本次无法量化。【推断】
- **存在"播放等待期全丢"通道**：`discardMicSamples()` 无超时（`mic_uploader.cpp:406-424`）。若进入该路径，会表现为"后半句整段消失"。【已证实机制】

---

## 6. PC 侧接收与 RPTF（`pc/wifi_server.py`）

| 环节 | 行号 | 事实 |
|---|---|---|
| 读 magic | `:582` | `_recv_exact(4)`，失败返回 `None` → 断连 |
| RECM 解析 | `:593-643` | `_recv_exact(6)` 取 `flags(2)+size(4)`；`chunk_size==0 或 > MAX_SESSION_BYTES` 直接判非法返回 `None`；**`_recv_exact(chunk_size)` 严格读满，读不满即 `None`** |
| PCM 累积 | `:700-729` | `self._session_pcm.append(pcm)` |
| RPTF 解析 | `:650-668` | `_recv_exact(4)` → `total` |
| RPTF 处理入口 | `:779-875` | 先复位 `_play_started/_empty_play_sent`；无 session 时按 `_session_overflow` 分支处理（`:814-836` 发空 PLAY 解锁，或 `:844-850` 直接跳过） |
| 合并与时长 | `:857-866` | `pcm = b"".join(_session_pcm)`；`duration = len(pcm)/2/config.RECORD_SAMPLE_RATE` |
| 一致性 | json | `declared_bytes == pcm_bytes == 20220`（两份均成立）→ **PC 实收字节 = 设备自报字节** |
| 采样率 | `config.py` | `RECORD_SAMPLE_RATE = 16000`（**硬编码**，WAV 头固定按此写） |
| 重采样（下行 TTS 侧） | `:1547-1558` | 仅对 TTS 音频按需 `resample_poly`，**对上行录音没有任何真实率校验** |

### 6.1 F 类（PC 截断）裁定

**【已证实】PC 侧未截断**：
1. `declared_bytes == pcm_bytes`（20220 / 20058），无差额。
2. `_recv_exact` 语义是"读不满就返回 None"，随后 `_read_one_frame_inner` 返回 `None` → 连接终止，**不会把半包当成完整 PCM 落盘**。
3. 落盘走 `recording_store.save_recording(wav_bytes, ...)`，`wav_bytes` 由完整 `pcm` 生成。
4. 若发生 `_session_overflow`（超 4MB 丢弃），会走 `:814-836` 分支且**不落盘录音**；本次有录音文件 → 未走进该分支。

### 6.2 E 类（采样率不一致）裁定

**【已证实】机制存在且无任何防护**：WAV 头固定 16000（`config.RECORD_SAMPLE_RATE`），设备端从不发送真实 `f_PCM`，PC 端从不校验（对比 `:1547-1558` 对 TTS 做了重采样，上行则完全没有）。设备实际率若为 4~7kHz，WAV 播放即被加速 2.3~4 倍。

### 6.3 本次录音是否有专属 PC 日志

`data/esp32_recordings/2026-11-23/` 下两个 `.json` 的 `saved_at` 分别为 `20:41:47.374` 与 `17:08:42.286`。**本次（20:41:47）的服务端控制台日志未采集**（用户未提供、本次审计亦未启动/读取服务进程日志）。因此 §6 均为**代码路径判定**，未套用上一份录音的日志结论。

---

## 7. 故障位置可能性排序（A~F 六类）

| 排序 | 类别 | 判定 | 分级 | 依据 |
|---|---|---|---|---|
| **1** | **E：PCM 实际率 ≠ WAV 头 16000（播放加速）** | **高度可能（首要）** | 有较强证据 | §2 联立解得 `f≈4~7kHz`，加速 2.3~4×；能量连续无缺口、无静音头尾、时长被压到 0.63s，全部吻合；`phaseStep=20971` 把 ADC 率写死假定 50000（`mic_adc.cpp:336`），WAV 头写死 16000（`config.py`） |
| **2** | **B：SPEAK 中途错误切态（叠加播放等待期丢样）** | **可能** | 有较强证据（机制已证实）／推断（本次是否触发） | 生效静音门限推算 ≤0.44s，远小于 700；「你好，」后若有 >0.3s 停顿即被 END 切开；切开后 `_waitingForPlayback=true` 期间 `discardMicSamples()` 把后半句全部丢掉（`mic_uploader.cpp:406-424`），且**无超时兜底** → 表现正是"只听到前半句" |
| **3** | **D：ADC/RingBuffer 数据流不完整（匀速丢样）** | **次可能** | 推断 | `_outRing[4096]` 满则覆盖最旧（`mic_adc.cpp:436-449`）；本现象"无能量缺口"恰好符合均匀丢样特征，而非缺块 |
| **4** | **C：结束过早丢结尾** | **较低** | 已证实"不丢尾块" | `mic_uploader.cpp:829-895` 尾部残余照常发出；唯一损失是 END 判定块（≤1 块 ≈32ms@16k），量级不足以解释"只听到两个字" |
| **5** | **A：VAD 开始太晚丢开头** | **低** | 已证实预录会进入 PCM | pre-roll 4000 样本全量发送（`mic_uploader.cpp:612-684`）；且当 `f<16000` 时 4000 样本覆盖的墙钟**大于** 250ms，冗余更足 |
| **6** | **F：PC 接收或保存截断** | **已排除** | 已证实 | `declared_bytes == pcm_bytes`；`_recv_exact` 严格读满；无 overflow 分支落盘 |

---

## 8. 修改建议（含预期效果与副作用）

> 以下仅为建议，本次审计**未实施任何修改**。

### 建议 1（优先级最高）：让 PCM 率与 WAV 头一致，消除速度失真

- **改哪里**：`firmware/esp32/src/audio/mic_adc.cpp`
  - `:336` `phaseStep = 20971` 改为**由实测 ADC 率动态计算**：`phaseStep = (uint32_t)((uint64_t)MIC_TARGET_SAMPLE_HZ * 65536 / f_adc_actual)`；
  - 或在 `poll()` 内统计"每秒实际读到多少 ADC 样本"，用滑动平均得到 `f_adc_actual`。
- **配套（关键）**：把实测 `f_PCM` 通过协议上报给 PC（新增一个字段或复用 RPTF 的 4 字节），`pc/wifi_server.py` 与 `recording_store` 按该值写 WAV 头的 `framerate`，而不是固定 `config.RECORD_SAMPLE_RATE`。
- **预期效果**：播放速度恢复正常，语音可辨识；这是解决"只听到几个音节"的**必要条件**（否则任何 VAD 参数调整都会被速度失真掩盖）。
- **副作用**：需重新标定 `phaseStep`；若 `f_adc_actual` 估计抖动，输出样本率会轻微波动（可能引入极小的时长误差）；协议新增字段需 PC/固件同步升级，**不同步会导致老 PC 端解析失败**。

### 建议 2：让 `_silenceMs=1200` 真正生效（消除 NVS 覆盖）

- **改哪里**（三选一或组合）：
  1. `firmware/esp32/src/main.cpp:905`：把 `cfg.vad_sil_ms` 换成受版本控制的生效值，例如新增 `cfg_ver` 迁移（`device_config.cpp:120-150` 的 `save()` 里把 `cfg_ver` 提到 2，`loadFromNVS` 见到旧版本即强制写 1200）。
  2. `device_config.cpp:225-295`：把 `prefs.getInt(NVS_KEY_VAD_SIL)` 改为 `prefs.getInt(NVS_KEY_VAD_SIL, DEFAULT_VAD_SIL_MS)`，**消除缺键返回 0 的隐患**（0 会导致"遇第一个低能量块就 END"）。
  3. 把 `DEFAULT_VAD_SIL_MS`（`device_config.h`）同步改为 1200，避免默认路径仍回落到 700。
- **预期效果**：静音门限真实变为 1200ms，句子中的短停顿不再切断会话；配合建议 3 可解决"后半句丢失"。
- **副作用**：**用户响应延迟明显增加**（每句话说完需多等 0.5s 才结束）；`_waitingForPlayback` 停留时间变长，播放等待期丢样窗口同步拉长；网页配置项会被固件默认值覆盖一次（用户自定义值丢失）。

### 建议 3：给播放等待期加超时，并在等待期保留 pre-roll

- **改哪里**：`firmware/esp32/src/audio/mic_uploader.cpp`
  - `:203-222` `discardMicSamples()` 保留（必须丢弃，否则会污染下一轮）；
  - 但在 `:406-424` 的 `_waitingForPlayback` 分支增加**超时兜底**（如 `WAIT_PLAY_TIMEOUT_MS = 3000`），超时强制 `_waitingForPlayback=false` 并回到正常采集；
  - 等待期内**仍执行 `pushPreRoll()`**，使下一段语音的 pre-roll 不被清空。
- **预期效果**：避免"一句话被切成两段后，第二段整体消失"；PC 端异常时设备不会永久卡在等待态。
- **副作用**：若 PC 正在播放 TTS，设备提前恢复采集可能把**扬声器回采**（TTS 声音）当成新语音触发一次空会话，产生垃圾录音；需同步考虑 AEC 或提高 `vad_rms`。

### 建议 4：END 判定块不丢弃

- **改哪里**：`mic_uploader.cpp:811-895`，在 `case VAD_END` 里**先把本批 `samples/n` memcpy 进 `uploadBuffer`**（或直接单独发送），再发尾部。
- **预期效果**：避免每轮丢失 END 判定批（约 32ms@16k，若 `f` 更低则对应更长墙钟）。
- **副作用**：几乎无；仅 WAV 尾部会多出 32ms 低能量，ASR 可能把它当作尾随噪声（影响极小）。

### 建议 5：给 WAV 头写真实率 + 落盘前做一致性告警

- **改哪里**：`pc/wifi_server.py:862-866`（`duration` 计算）与 `:1547-1558` 附近，增加"设备上报率 vs `config.RECORD_SAMPLE_RATE`"校验，不一致时在 json 元数据里记录 `actual_sample_rate` 并打印警告。
- **预期效果**：后续所有录音都能一眼看出是否发生速度失真，不再需要靠事后算术反推。
- **副作用**：仅增加日志字段，无功能影响；但**需要固件先上报真实率**（依赖建议 1）。

### 建议 6：增加运行时观测（补齐全部未知量）

- **改哪里**：`mic_uploader.cpp:899-912` 的 `sendReport` 前，通过 `Serial.printf` 输出：`adc_samples_total`、`pcm_samples_out`、`speak_wall_ms`、`preRollCount`、`silenceMs_effective`、`sessionBytes`。
- **预期效果**：一次性补齐 `f_ADC`/`f_PCM`/`s` 三个未知量，把本报告的所有【推断】升级为【已证实】。
- **副作用**：串口打印量增加，`printf` 本身会拖慢 `run()` 周期（在 `f` 已经不达标的情况下可能**进一步恶化丢样**），建议只在 END 时打印一次汇总而非每块打印。

---

## 9. 未知量清单（需下一阶段运行时观测才能定论）

| 未知量 | 为何关键 | 建议观测点 |
|---|---|---|
| `f_ADC` 实际供样率 | 决定 `phaseStep` 是否正确，是 E 类的根 | ADC 每秒样本计数（建议 6） |
| `f_PCM` 实际输出率 | 决定 WAV 播放加速比 | `_outRing` 每秒产出计数 |
| `_silenceMs` NVS 生效值 | 决定 1200 是否生效 | 启动时打印 `cfg.vad_sil_ms` 与 `_silenceMs` |
| `preRollCount` 触发时的实际值 | 决定开头覆盖是否充足 | 转 SPEAK 瞬间打印 |
| `_outRing` 溢出计数 | 判定 D 类量级 | 覆盖发生时累加计数 |
| `_waitingForPlayback` 停留时长 | 判定 B 类是否触发 | 进入/退出各打印一次时间戳 |
| 本次 PC 服务端日志 | 判定是否有重复 RECM/RPTF 或空 PLAY | `wifi_server.py` stdout（本次未采集） |

---

## 10. 审计过程与边界声明

- 执行方式：WSL(Ubuntu) 侧只读访问 `/home/hqb/projects/esp32-voice-ai`，临时脚本与中间产物全部落在会话 `temp` 目录；WAV 分析使用 Python 标准库 `wave` + `array` 离线统计。
- 已读源码：`vad/energy_vad.cpp`、`vad/energy_vad.h`、`audio/mic_uploader.cpp`、`audio/mic_adc.cpp`、`audio/mic_adc.h`、`config/device_config.cpp`、`config/device_config.h`、`web/config_web.cpp`、`main.cpp`、`pc/wifi_server.py`、`pc/config.py`。
- **本阶段未进行任何硬件操作**：未修改源码、未编译、未烧录、未复位设备、未打开串口、未修改 WAV 与 NVS、未执行任何 Git 写操作（仅执行 `git log` / `git diff --stat` / `git status` 只读查询）。
- 唯一新增文件：本报告 `OP4D_2B_VAD_PCM_TRUNCATION_AUDIT.md`。
