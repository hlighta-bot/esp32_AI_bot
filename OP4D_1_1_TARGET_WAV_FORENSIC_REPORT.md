# OP-4D.1.1 指定 WAV 案例定点审计报告

- 任务：OP-4D.1.1 定点审计（只读）
- 目标样本：`/home/hqb/projects/esp32-voice-ai/data/esp32_recordings/2026-11-23/20261123_170842_286_esp32.wav`
- 执行时间：2026-11-23
- 操作边界：未修改任何源码、配置、WAV；未编译、未烧录、未复位；未启停 PC 服务；未读写 NVS；未删除/移动/覆盖任何录音；未执行任何 Git 写操作。本阶段**未进行任何硬件操作**。

---

## 0. 一句话结论

该 WAV 只包含 **0.626812 秒**（10029 样本 @16kHz）音频，PC 实际收到的 PCM 字节数与 ESP32 上报的 `RPTF total` 完全一致（均为 20058 B），WAV 封装、PC 接收、WAV 转写、Whisper 输入四个环节均**未丢字节**；录音在语音结束后**无任何尾部静音**即截止，这与固件"只上传 VAD_SPEAK 段样本"的实现一致。因此本次样本的"只剩今天"不是传输/封装故障，而是 **ESP32 侧该会话本身只产生了约 0.38 秒（pre-roll 之后）的有效语音样本**，其成因（VAD 提前 END，或 ADC 供样速率/时基偏差）在缺少本次会话 ESP32 串口时间戳的条件下**无法定量确认**。

---

## 1. T1：指定 WAV 文件分析

### 1.1 存在性与指纹

| 项目 | 值 |
|---|---|
| 路径 | `/home/hqb/projects/esp32-voice-ai/data/esp32_recordings/2026-11-23/20261123_170842_286_esp32.wav` |
| 文件总字节 | 20102 B |
| SHA256 | `d66185c34834a3af2e3079d0932da18f591b9a4755d47758ca26467f55b882ff` |
| 修改时间 | 2026-11-23 17:08 会话（由文件名与同名 JSON `saved_at` 印证） |

### 1.2 WAV 头（逐块解析，非推测）

| 字段 | 值 |
|---|---|
| RIFF 块 | `RIFF`，size 字段 20094（= 文件大小 − 8，正确） |
| 容器 | `WAVE` |
| 块列表 | `fmt `（offset 12，size 16）、`data`（offset 36，size 20058） |
| audio_format | 1（PCM） |
| channels | 1 |
| sample_rate | 16000 |
| bits_per_sample | 16 |
| block_align | 2 |
| byte_rate | 32000 |
| data chunk 声明大小 | 20058 B |
| data 实际字节 | 20058 B（文件尾即 data 尾，无多余字节） |
| 总 PCM 样本数 | 10029（20058 / 2，余数 0） |
| 播放时长（声明） | 0.626812 s |
| 播放时长（实际） | 0.626812 s |

### 1.3 能量统计

| 指标 | 值 |
|---|---|
| 整体 RMS | 1124.2（−29.29 dBFS） |
| 整体峰值 | 3596（−19.19 dBFS） |
| 峰值削波样本（|x|≥32700） | 0 |
| 相邻样本跳变 > 20000 | 0 |
| 最大连续 0 样本 | 1 个（0.06 ms） |
| 非零样本断裂段（≥8 连续 0） | 0 |

→ 不存在数据突然归零、块状断裂或 PCM 写入错位。

### 1.4 每 50 ms 分段 RMS

| 段起(s) | RMS | dBFS | 峰值 |
|---|---|---|---|
| 0.000 | 318.6 | −40.2 | 778 |
| 0.050 | 369.9 | −38.9 | 878 |
| 0.100 | 425.4 | −37.7 | 1444 |
| 0.150 | 1282.1 | −28.2 | 3502 |
| 0.200 | 1780.6 | −25.3 | 3506 |
| 0.250 | 1747.0 | −25.5 | 2780 |
| 0.300 | 1009.7 | −30.2 | 2560 |
| 0.350 | 1621.7 | −26.1 | 3596 |
| 0.400 | 1664.5 | −25.9 | 3458 |
| 0.450 | 846.6 | −31.8 | 3156 |
| 0.500 | 555.1 | −35.4 | 2668 |
| 0.550 | 259.7 | −42.0 | 470 |
| 0.600 | 289.2 | −41.1 | 508 |

解读：0.000–0.150 s 为低能量（318–425，接近底噪量级）；0.150–0.470 s 为语音主体（1009–1780）；0.470 s 之后能量单调下降，0.550 s 起回落到 250–290 的底噪水平。整段中不存在第二个独立高能簇。

### 1.5 首尾 500 ms 与最后 200 ms

| 区间 | RMS | dBFS |
|---|---|---|
| 首 500 ms | 1241.9 | −28.43 |
| 尾 500 ms | 1246.5 | −28.40 |

最后 200 ms 逐 20 ms 块（从 −200 ms 起算）：

| 块起(ms) | RMS | 峰值 | 零样本数 |
|---|---|---|---|
| 0 | 1430.5 | 3174 | 0 |
| 20 | 709.3 | 1994 | 0 |
| 40 | 820.0 | 3156 | 0 |
| 60 | 1161.3 | 3060 | 0 |
| 80 | 449.2 | 2016 | 1 |
| 100 | 275.2 | 380 | 0 |
| 120 | 249.6 | 454 | 0 |
| 140 | 290.3 | 470 | 0 |
| 160 | 241.9 | 392 | 0 |
| 180 | 298.5 | 508 | 0 |

最后 10 个样本：`62, 58, 70, 54, 60, 78, 48, 60, 96, 58`（底噪量级，无突变归零、无削波）。

→ 文件末尾**没有** 700 ms（或任何接近 700 ms）的静音尾巴；末尾是约 100 ms 的低能量底噪段后直接结束。这与"WAV 直接结束、没有后续静音"的用户听感事实一致。

### 1.6 语音内容与"只有今天"

- 有效语音仅约 0.15–0.55 s（约 0.40 s 高能段），按常速汉语（4–5 字/秒）只能容纳 **2–3 个音节**。
- 该会话的 ASR 结果为 `金居`（同名 JSON `asr_text`），同样是 **2 个音节**。
- 因此"只听到今天"与音频内实际只存在约 2 个音节这一事实**相互印证**；本报告不依据波形推断具体汉字，仅依据用户听感与音节数量。

---

## 2. T2：WAV 是否完整保存 PC 收到的 PCM

同名元数据 `20261123_170842_286_esp32.json`（由 `recording_store.save_recording` 写入，字段取自 PC 运行时实际值）：

```json
{
 "saved_at": "2026-11-23T17:08:42.286",
 "source": "esp32",
 "client_ip": "172.25.208.1",
 "client_port": 51450,
 "wav_bytes": 20102,
 "sample_rate": 16000,
 "channels": 1,
 "duration_s": 0.63,
 "pcm_bytes": 20058,
 "declared_bytes": 20058,
 "asr_text": "金居"
}
```

三方对齐：

| 口径 | 字节数 | 来源 |
|---|---|---|
| WAV `data` 声明 | 20058 | WAV 头 |
| WAV `data` 实际 | 20058 | 文件长度计算 |
| PC 累计接收并合并的 PCM | 20058 | `pcm_bytes`（`len(b"".join(_session_pcm))`） |
| ESP32 `RPTF` 上报总字节 | 20058 | `declared_bytes`（固件 `_sessionBytes`） |

结论（已证实）：

- WAV **完整保存了 PC 实际收到的全部 PCM 数据**，封装无截断、无补齐、无多余填充。
- 更关键：**ESP32 自己上报的累计字节数就等于 20058**。即 ESP32 认为本次会话只产生了 20058 字节（10029 样本 @16k 名义 = 0.627 s）音频，PC 未丢弃任何已到达的字节。
- 因此"数据在 TCP 上丢了"这一假设**被排除**（对本次样本而言）；只能证明封装与传输字节一致，不能证明 ESP32 发送的内容在时间轴上是完整的——后者见 T5。

---

## 3. T3：PC 接收与 WAV 关闭路径（代码追踪）

调用链（`pc/wifi_server.py` → `pc/voice_pipeline.py` → `pc/recording_store.py`）：

1. **帧解析**：`ClientSession._read_one_frame` / `_read_one_frame_inner` 按 `magic(4) + ...` 解析 `RECM`、`RPTF` 等帧。
2. **PCM 累计**：`_handle_rec(payload)`（第 693 行起）
   - 首次收到 `RECM` 时建会话：`_session_pcm = []`、`_session_bytes = 0`、`_session_overflow = False`；
   - 之后**每帧 PCM 原样 `append`**，`_session_bytes += len(pcm)`；
   - 唯一的丢弃分支：`if self._session_bytes > MAX_SESSION_BYTES`（`MAX_SESSION_BYTES = 4*1024*1024`，第 136 行）时置 `_session_overflow=True` 并丢弃整场。本次 20058 B 远低于 4 MB，**该分支未触发**；
   - 除 4 MB 上限外，**无录音时长上限、无静音截断、无按 flags 丢弃 PCM 的逻辑**。
3. **会话收尾**：`_handle_rptf(total_size)`（第 779 行起）
   - `pcm = b"".join(self._session_pcm)`（**不截断、不重采样**）；
   - `duration = len(pcm)/2/config.RECORD_SAMPLE_RATE`，`config.RECORD_SAMPLE_RATE = 16000`（`pc/config.py:235`）；
   - `wav_bytes = pcm_to_wav(pcm)`：`voice_pipeline.pcm_to_wav(pcm_bytes, sample_rate=16000, channels=1, sample_width=2)`，**采样率写死 16000**，与 ESP32 实际上行速率无关；
   - `recording_store.save_recording(wav_bytes, source="esp32", extra={pcm_bytes, declared_bytes, duration_s, asr_text})`；
   - 异常分支（`pcm_to_wav` 失败等）才会走空 PLAY 解锁，本次样本 WAV 正常生成。
4. **落盘**：`recording_store.save_recording` 用 `day_dir/{stamp}_esp32.wav` 一次性写入完整 `wav_bytes`（**不是边收边写**），随后写 `.json` 元数据。因此**不存在"边接收边 close 导致半截文件"的情形**。
5. **END 消息**：PC 侧没有独立 "END" 帧语义；会话结束的判据就是收到 `RPTF`。收到 `RPTF` 即在同一函数内完成"合并 → 封装 → 落盘 → ASR"，**不存在收到 END 后关闭 WAV 的中间环节**。
6. **TCP 断开**：`RECM` 发送失败的分支（第 617 行附近 `chunk_size > MAX_SESSION_BYTES` 校验、以及固件侧 SEND 失败）只影响会话是否被放弃；本次会话已有完整 `RPTF`，故未走放弃路径。

结论（已证实）：

- 关闭 WAV 的唯一触发事件是 `RPTF`；**无录音时长上限、无静音截断、无提前结束/丢弃 PCM 的分支在本样本上被触发**。
- PC **未主动截断、未提前关闭**文件。

---

## 4. T4：Whisper 输入核实

调用链：`sound`/`RPTF` → `transcribe(wav_bytes)`（`voice_pipeline.py`）→ `_trim_wav_for_asr` → `WhisperASR.transcribe_wav`（`asr.py`）→ `whisper-cli -m ... -f <tmp.wav> -l zh -nt`。

1. **是否直接读该 WAV 文件**：否。`transcribe_wav` 把 **WAV bytes 原样写入 `tempfile.NamedTemporaryFile(suffix=".wav")`**，再交给 `whisper-cli`。即"另存临时文件"，但内容与字节一致。
2. **是否重采样/音量处理**：`asr.py` **无任何重采样、无增益、无音量归一化**；`whisper-cli` 直接按 WAV 头（16000 Hz）读取，不做外部重采样。
3. **是否裁剪**：唯一的预处理是 `_trim_wav_for_asr`（`voice_pipeline.py`）：
   - 参数：`floor_rms = 260`（`config.ASR_PRETRIM_MIN_RMS`）、段长 50 ms、`max_duration_sec = 6.0`（`config.ASR_PRETRIM_MAX_DURATION_SEC`）；
   - 逻辑：按 50 ms 段算 RMS，首段 ≥260 的位置为 `keep_start`，末段 ≥260 的位置（+1 段）为 `keep_end`，超 6 s 才硬截。
   - **对本样本复算**：13 个 50 ms 段的 RMS 全部 ≥259.7，首段 318.6 ≥260 → `keep_start = 0`；末个达标段为 0.600 s 段（289.2）→ `keep_end = min(10029, 10400) = 10029`。结果为 `trimmed = 原始全部 10029 样本`，且 **0.627 s < 6 s 上限**，无硬截。
4. **输入采样率与样本数**：16000 Hz、10029 样本、0.626812 s、单声道 16 bit（`_write_wav` 重打包后头字段与原 WAV 相同）。

结论（已证实）：**Whisper 实际输入与该 WAV 的 PCM 数据逐样本相同**（仅重新封装 WAV 头，无重采样、无裁剪、无音量处理）。因此"Whisper 拿到的音频比磁盘文件更短"这一假设被排除。

---

## 5. T5：与 ESP32 端录音结束机制的关联

### 5.1 固件侧事实（只读源码，`firmware/esp32/src/audio/mic_uploader.cpp`）

| 环节 | 实现事实 |
|---|---|
| 上传累加 | 仅 `VAD_SPEAK` 分支做 `memcpy(uploadBuffer + uploadCount, samples, ...)`；**`VAD_IDLE` 与 `VAD_END` 不累积新样本** |
| chunk 粒度 | `UPLOAD_ACCUM_SAMPLES = 1600`（100 ms @16k）满即发 `RECM` |
| pre-roll | `VAD_PRE_ROLL_MS = 250`（4000 样本 @16k），触发瞬间一次性排空并带 `REC_FLAG_FIRST | REC_FLAG_VAD_TRIGGER` |
| END 顺序 | `VAD_END` 分支：**先发不足一个 chunk 的 tail（`SEND tail`）**，再 `total = _sessionBytes`，再 `sendReport(total)` 发 `RPTF` |
| END 后是否继续上传 | 发送 `RPTF` 后 `_waitingForPlayback = true`，下一轮 `run()` 直接 `discardMicSamples(); return;`——**END 后的静音样本被丢弃，不进入会话数据** |
| VAD END 判据 | `energy_vad.cpp:243` `if (now - _lastVoiceMs >= _silenceMs)`，`now` 来自 `millis()`（墙钟），默认 `_silenceMs = 700`（`device_config.h` `DEFAULT_VAD_SIL_MS 700`） |
| SEND 失败语义 | tail 或 chunk 发送失败 → 打印 `SEND tail FAILED, abandoning session` 并**放弃整个会话、不发送 RPTF** |

### 5.2 与本样本的对应关系

- 存在完整 `RPTF` 且 `declared_bytes = 20058 = pcm_bytes`，说明**本次会话走了正常的 END 收尾路径**，未落到"SEND FAILED, abandoning session"分支，也未被 4 MB 上限丢弃。
- 会话总样本 10029 = pre-roll 4000 + SPEAK 段 6029（0.377 s）。即**除 250 ms 预录外，本次 SPEAK 段只有 0.377 s 的样本**。
- 由于 `VAD_END` 期间（即构成 700 ms 静音判据的那段）样本不上传，**录音必然在最后一段语音后直接结束、结尾没有静音**——本样本末尾 0.55–0.63 s 的低能量段（250–290）属于最后 100 ms 底噪，符合该实现；不应解读为"被切断"。

### 5.3 与其他网络错误的区分

OP-4D.1 串口复采阶段记录的 `SEND tail` 发送被 RST、网络反复断连，属于**另一次（19:59 阶段）会话**的观测；本次样本（17:08:42）已有完整 `RPTF` 且字节自洽，故**不将其他会话的网络错误认定为本案例根因**。

### 5.4 因果边界

本次会话**没有**对应的 ESP32 串口日志（`[mic] SEND chunk/SENT total/session end total`、`[vad] END rms=... silence=700ms`、`[mic_diag]`）与 PC 服务端日志（`session end, pcm=... B, ~...s (declared ... B)`）留存。项目内现有 `OP4D_1_SERIAL_CAPTURE.log` 为 19:59 之后采集，不含 17:08 会话。

→ **无法建立"END 触发时刻 ↔ 真实墙钟说话时长"的因果定量关系**，此项标记为"未知"。

---

## 6. 报告必答项逐条

| # | 问题 | 回答 | 分级 |
|---|---|---|---|
| 1 | 这份 WAV 实际有多长？ | **0.626812 s**（10029 样本 @16 kHz，20058 B PCM）；其中含 250 ms pre-roll，pre-roll 之后的有效上传语音段仅 **0.377 s** | 已证实 |
| 2 | PCM 是否在文件末尾突然终止？ | **是，但是"语音结束后立即截止"，不是数据损坏**：末尾无 700 ms 静音尾巴（仅约 100 ms 底噪），最后样本 58–96 连续自然衰减，最大连续零样本 1 个、无跳变、无削波 | 已证实 |
| 3 | WAV 是否完整保存 PC 收到的数据？ | **是**：`data` 声明 20058 = 实际 20058 = PC `pcm_bytes` 20058 = ESP32 `declared_bytes` 20058，四方一致 | 已证实 |
| 4 | Whisper 是否使用相同 PCM？ | **是**：`_trim_wav_for_asr` 复算结果为全段保留（keep_start=0、keep_end=10029），无重采样、无增益、无 6 s 硬截；`asr.py` 原样写临时 WAV | 已证实 |
| 5 | PC 是否主动截断或提前关闭文件？ | **否**：无时长上限、无静音截断分支；WAV 由 `RPTF` 触发的 `pcm_to_wav` 一次性写盘；4 MB 丢弃分支未触发 | 已证实 |
| 6 | ESP32 是否通过 VAD END 主动结束上传？ | **是**：`RPTF` 仅在 `VAD_END` 分支、tail 发送成功后发出；`total = _sessionBytes` 与实际累计一致；否则会走"abandoning session"而不发 `RPTF` | 有较强证据 |
| 7 | 目前证据能否确认故障发生在 ESP32、TCP 还是 PC？ | **可确认不在 TCP、不在 PC、不在 WAV 封装、不在 Whisper 前处理**；已收窄到 **ESP32 侧"该会话只产生 0.377 s SPEAK 样本"**。但"是 VAD 提前 END，还是 ADC 供样速率/时基偏差导致样本数不足"**无法在本样本内区分**（缺该次会话时间戳） | 前半：已证实；后半：未知 |
| 8 | 下一步最小验证？ | 见 §8 | — |

---

## 7. 判定分级汇总

### 已证实（可直接证明的事实）

1. 文件 20102 B，SHA256 `d66185c3…82ff`；16 kHz / 单声道 / 16 bit；PCM 20058 B / 10029 样本 / 0.626812 s。
2. RIFF 与 `data` 长度自洽（20094 = 文件 − 8；20058 = 文件 − 44），data 块后无多余字节。
3. PC 收到 PCM 字节数 = ESP32 `RPTF` 上报值 = WAV 实际 PCM 字节数（均 20058）。
4. PC 代码路径无录音时长上限、无静音截断、无按 flags 丢弃 PCM；唯一丢弃判据为 4 MB，未触发。
5. WAV 由完整 `wav_bytes` 一次性写盘，不存在半截写入。
6. Whisper 输入 PCM 与本 WAV PCM 逐样本一致（无重采样/裁剪/增益）。
7. 录音末尾无静音段；末尾 100 ms 为底噪（RMS 242–299），无突变归零、无断裂、无削波。
8. 有效高能语音仅约 0.40 s（0.15–0.55 s），音节数 2–3，与该会话 ASR 结果"金居"的 2 音节、与用户"只听清今天"的听感一致。

### 有较强证据（支持但非完全证明）

1. 本次会话由 ESP32 `VAD_END` 正常收尾：`RPTF` 只在 END 分支发出，且 `total` 等于实际累计字节。
2. 会话数据显示 pre-roll 4000 样本 + SPEAK 6029 样本的结构，说明该会话的语音采集段在样本计数上就非常短。
3. 末尾无静音是固件设计行为（END 期间样本不上传），而非压缩/截断造成的文件损坏。

### 推断（合理但未经直接证实）

1. 若用户当时说的是长于 2–3 个音节的完整句子，则该句的后续部分在 ESP32 侧未被采集/未进入会话，成因优先级：VAD 因句中短停顿被 `silenceMs=700 ms` 判定提前 END > ADC 供样速率低于标称 16 kHz（OP-4D.1 复采实测约 13.1 k/s，约名义值 26%–82% 区间）造成的样本数不足。
2. 若采样率实际低于 16 kHz，则真实墙钟时长 > 0.627 s（按 13.1 k/s 折算约 0.766 s），即"时长偏短"可能被低估了约 22%；但这不改变"内容只有 2–3 音节"的事实。
3. F0 自相关估计在语音主体为 148–178 Hz（约 165 Hz）。若本样本存在 4×（`phaseStep=20971` 抽取 + 16 kHz 错标）加速，则原始基频将低至约 41 Hz，不符合人声下限；因此**本样本不支持"整段被 4× 加速"的推断**，更可能是样本数不足（时长短），而非时基被压短。

### 未知（本方案无法证明）

1. 该次会话 ESP32 侧的墙钟起止时刻、`[vad] END` 的 `rms` 与 `silence=` 实际值、`[mic] SEND chunk/SENT total` 逐条日志（无留存）。
2. PC 服务端当次 stdout 日志（`session end, pcm=20058 B, ~0.6s (declared 20058 B)`）未落盘，无法取得。
3. VAD 是否在句中停顿处提前触发 END。
4. 该会话是否发生在固件 `phaseStep` 生效状态下的确定采样时基（本样本 F0 与 4× 加速不一致，但不足以下否定结论）。

---

## 8. 下一步最小验证（单一变量、最短路径）

建议按以下顺序，每次只改一个变量，全部为"同固件、只加观测"：

1. **同固件复录固定文本 + 拍手节拍**：口述"今天天气怎么样"并同时拍手 1 次（拍手为可定位瞬态），时长约 2 s；同步抓串口 `[mic_diag] rms/thresh/endThresh/state` 与 `[mic] SEND chunk / SENT total / SEND tail / session end total`。
   - 判据 A：`session end total / 2 / 16000` 与真实秒数之比 → 直接给出时基压缩系数；
   - 判据 B：`[vad] END ... silence=__ms` 的触发时刻与说话结束时刻差 → 直接给出 VAD 是否提前。
2. **读拍手瞬态定位**：在 WAV 中定位拍手冲击（包络突变）与语音起点的相对位置，与串口时间戳对齐，即可区分"漏采（样本缺失/跳变）"与"时基压缩（连续但被压短）"。
3. **若判据 A 得到的系数显著 <1**：问题在采集/时基（`mic_adc` 实际供样率、`phaseStep`），与 VAD 无关；
   **若系数 ≈1 而时长本就短**：问题在 VAD 提前 END，应针对 `silenceMs=700`、`endThreshold` 与底噪关系复测（`OP-4D.0` 报告中的 R1/R2 项）。
4. **零硬件成本的复核**：用 `pc/support/batch_wave_stats.py` 或 `analyze_wav.py` 对同目录其他样本批量输出 `样本数/字节/时长/末段RMS`，确认"0.6 s 级短录音"是否普遍——若普遍，则本次不是孤例。

> 上述验证需要开串口/录音，属硬件操作，须单独批准。本阶段未执行。

---

## 9. 附：本次审计使用的只读证据清单

| 证据 | 路径/来源 |
|---|---|
| 目标 WAV | `data/esp32_recordings/2026-11-23/20261123_170842_286_esp32.wav`（20102 B，SHA256 `d66185c3…`） |
| 同名元数据 | `data/esp32_recordings/2026-11-23/20261123_170842_286_esp32.json`（`pcm_bytes=20058`、`declared_bytes=20058`、`asr_text="金居"`） |
| PC 会话实现 | `pc/wifi_server.py`（`_handle_rec` L693、`_handle_rptf` L779、`MAX_SESSION_BYTES` L136） |
| PC WAV 封装 | `pc/voice_pipeline.py`（`pcm_to_wav` L33、`_trim_wav_for_asr` L101、`transcribe` L175） |
| PC 落盘 | `pc/recording_store.py`（`save_recording`） |
| 采样率/裁剪参数 | `pc/config.py`（`RECORD_SAMPLE_RATE=16000` L235、`ASR_PRETRIM_MIN_RMS=260` L407、`ASR_PRETRIM_MAX_DURATION_SEC=6.0` L409） |
| ASR 实现 | `pc/asr.py`（`transcribe_wav`、`_run_whisper`，无重采样） |
| 固件上传 | `firmware/esp32/src/audio/mic_uploader.cpp`（L33–35 常量、SPEAK 累积、END tail→RPTF、`_waitingForPlayback` 丢弃） |
| 固件 VAD | `firmware/esp32/src/vad/energy_vad.cpp`（L52 默认 700 ms、L243 `millis()` 判据）；`config/device_config.h`（`DEFAULT_VAD_SIL_MS 700`、`DEFAULT_VAD_RMS 400`） |

---

**阶段声明**：本阶段仅执行只读审计与报告生成，未修改任何源码/配置/WAV，未编译、未烧录、未复位，未启停服务，未读写 NVS，未删除/移动/覆盖录音，未执行 Git 写操作。**任务到此停止，未进入下一阶段。**
