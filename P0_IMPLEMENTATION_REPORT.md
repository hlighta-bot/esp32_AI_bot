# ESP32 Voice AI — P0 PC 端永久失聪修复 实施报告

- 阶段：P0（PC 端修复）
- 工程目录：`/home/hqb/projects/esp32-voice-ai`
- Git HEAD：`25afd3bbb942ddd789426796e1544b5219ac7897`
- 修改文件：`pc/wifi_server.py`（唯一被修改的源文件）
- 本阶段未连接任何真实硬件，未烧录、未复位、未操作串口与 GPIO

---

## 1. 修改文件与 SHA256

| 项目 | 值 |
|---|---|
| 文件 | `pc/wifi_server.py` |
| 修改前 SHA256 | `58f49e2741ef7f72d93f78809ea10a8ded8621493f2f59c7e5601b5f6e5b8c68` |
| 修改后 SHA256 | `f741e9ebc285beba30812a6f178d1c17ae7ece8348c5c4c0c65b3f73b6fc094b` |
| 行数 | 2128 → 2446 |
| 本次净差异 | `+345 / -27`（相对修改前文件） |
| 备份 | `/tmp/wifi_server.before.py`（仓库外，SHA256 与修改前一致） |

说明：`git diff --stat` 显示 `pc/wifi_server.py` 相对 HEAD 为 `+819/-34`，其中包含本阶段之前既有的用户未提交修改（如中文注释、PLAY 分块与 ACK、TTS 接入等）。本节给出的 `+345/-27` 是**相对修改前文件快照**的本阶段净差异。

---

## 2. 修改前后差异摘要

新增实例状态（`ClientSession.__init__`，行 229 起）：

- `self._play_started = False` —— 本回合是否已开始发送 PLAY 头或 PCM
- `self._empty_play_sent = False` —— 本回合是否已发送过空 PLAY
- `self._session_overflow = False` —— 本次会话 PCM 是否因 4MB 上限被丢弃

新增辅助函数（行 1811 起）：

- `_safe_empty_play(reason)` —— 当前连接、当前回合的一次性空 PLAY 发送与保护
- `_clear_session()` —— 重置 `_session_pcm / _session_bytes / _session_t0`

修改点：

| 位置 | 修改 |
|---|---|
| `_handle_rec`（行 714、766） | 新会话开始时复位 `_session_overflow`；PCM 超 4MB 被丢弃时置 `_session_overflow = True` |
| `_handle_rptf` 头部（行 782） | 每回合复位 `_play_started / _empty_play_sent`，初始化 `reply_reason` |
| `_handle_rptf` 无 PCM 分支（行 806） | 区分「4MB 丢弃」与「无会话」：前者补发空 PLAY，后者不发 |
| `_handle_rptf` WAV/ASR/分类/LLM/TTS 各段（行 882–1135） | 分别 `try/except`，记录日志、清理会话、调用 `_safe_empty_play()` 后 return |
| `_handle_rptf` 尾部（行 1212–1228） | 原先直接 `_send_empty_play()` 改为 `_safe_empty_play(reply_reason)`；PLAY 发送失败时按是否已发出 PLAY 头决定是否补发 |
| `_send_play_header`（行 1603） | 发送前将 `_play_started = True`（半截 PLAY 标记） |
| `_send_reply`（行 1477/1484/1492） | 返回 `True/False` 表示播放是否真正完成 |
| `run()`（行 494 起） | 增加 socket 异常与兜底 `except`，记录日志并置位 `stop_event`，异常不再无控制穿透到线程外 |

协议层：空 PLAY 帧格式未变，仍为 `PROTOCOL_PLAY + struct.pack("<I", 0)`（8 字节），无新增控制帧、无序号、无 ACK 变化。

---

## 3. 每个 RPTF 退出路径的处理结果

| # | 退出路径 | 位置（修改后行号） | 是否发空 PLAY | 说明 |
|---|---|---|---|---|
| 1 | 4MB 上限导致 PCM 被丢弃 | 806 起 | 是，一次 | `_session_overflow` 触发，`reason=overflow-drop` |
| 2 | 无 RECM 会话（历史遗留 RPTF） | 806 起 | 否 | 对应 `reason=no-session`，无等待中的播放状态可解锁 |
| 3 | WAV 处理异常 | 882 起 | 是，一次 | `reason=wav-failed`，清理会话后 return |
| 4 | ASR 异常 | 938 起 | 是，一次 | `reason=asr-failed` |
| 5 | 分类异常 | 977 起 | 是，一次 | `reason=route-failed` |
| 6 | TTS 异常（唤醒确认语） | 1023 起 | 是，一次 | `reason=tts-failed`，`reply_wav=None` 后落尾部处理 |
| 7 | TTS 异常（再次唤醒确认语） | 1102 起 | 是，一次 | 同上 |
| 8 | LLM / TTS 管线异常 | 1135 起 | 是，一次 | `reason=llm-or-tts-failed` |
| 9 | 正常处理完成、无 TTS 回复 | 1212 起 | 是，一次 | `reason=no-tts`（睡眠态丢弃、打断词、ASR 空结果） |
| 10 | PLAY 发送失败且一个字节都没发出 | 1214 起 | 是，一次 | `reason=play-send-failed`（如 WAV 解析失败） |
| 11 | PLAY 头发送失败（半截 PLAY） | 1214 起 | **否** | `_play_started=True`，`_safe_empty_play` 拒绝，关闭连接等待重连 |
| 12 | PCM 发送中途失败（半截 PLAY） | 1214 起 | **否** | 同上 |
| 13 | 正常播放成功 | 1214 起 | 否 | `_send_reply` 返回 True，不进入解锁分支 |
| 14 | 连接级 socket 异常 / 未预期异常 | 494 起 | 否 | 记录 `[conn] socket closed` / `[conn] unexpected error, session aborted`，置位 `stop_event`，由 `finally` 关闭连接 |

设计约束落实：

- 正常播放成功后不额外发送空 PLAY（路径 13）。
- 同一回合内空 PLAY 至多一次（`_empty_play_sent` 先置位后发送）。
- 所有异常路径均有独立日志前缀：`[wav] / [asr] / [route] / [llm] / [tts] / [play] / [conn]`，异常不被伪装成成功。

---

## 4. C3（新连接补偿）实施状态：**未实施（BLOCKED）**

### 4.1 已核实的协议顺序

- 固件 `firmware/esp32/src/main.cpp:1203`：下行处理以 `if (g_wifi.available() < 4) return;` 为门控，缓冲区凑满 4 字节即进入 `receiveBytes(cmd, 4)`。
- `main.cpp:1237-1240`：仅在 4 字节为 `PROTO_PLAY` 时进入播放分支；`main.cpp:1259` 调 `playPCM()`；`main.cpp:1289` 调 `g_uploader.notifyPlaybackDone()`。
- `firmware/esp32/src/audio/mic_uploader.cpp:164`：`notifyPlaybackDone()` 执行
  `_waitingForPlayback = false; _sessionBytes = 0; _sessionActive = false; _firstInSession = true; _cooldownUntilMs = millis() + MIC_PLAYBACK_COOLDOWN_MS;`

### 4.2 为什么不能确认安全

门控只看「是否有 ≥4 字节可读」，**不判断 MicUploader 是否处于 WAIT_PLAY**。若在设备正录音/上传（RECORD/UPLOAD）期间发送空 PLAY：

1. 4 字节 `PLAY` 会被下行分支立即消费并进入播放流程；
2. `playPCM(0)` → `notifyPlaybackDone()` → 直接把 `_sessionActive = false`、`_sessionBytes = 0`、`_firstInSession = true`，并触发 `MIC_PLAYBACK_COOLDOWN_MS` 冷却；
3. 结果是**正在进行的录音会话被重置/丢弃**，并额外引入一段冷却静音。

TCP 连接重建与设备状态机所处相位之间没有可观测的握手同步点（固件无连接建立通知，PC 也无从得知设备当前是 WAIT_PLAY 还是 RECORD）。因此无法满足「不影响正常录音和后续播放」这一前置条件。

### 4.3 处置

按阶段指令「如果无法从现有代码确认发送时机安全，停止实施并报告，不得自行猜测」，本阶段**不实施 C3**，`run()` 未插入任何新连接空 PLAY 发送逻辑。测试项 12 标记为 BLOCKED，不计入 PASS。

建议下一阶段（需设备在线）再实施，可选前提之一：

- 固件在 WAIT_PLAY 时回一个状态通告（需改固件，超出本阶段权限）；或
- 由 PC 侧在“发送 RPTF 后的等待窗口内”判定连接重建（本轮已确认 RPTF 后必然进入 WAIT_PLAY），仅在满足该判定时补发一次空 PLAY。

---

## 5. 半截 PLAY 保护机制

1. `_send_play_header()` 在构造完帧头、调用 `sendall()` **之前**将 `self._play_started = True` 置位；此后无论失败点在头部还是 PCM 分块，状态都已被标记。
2. `_safe_empty_play()` 首先检查 `_play_started`，为真则打印
   `[play] empty PLAY refused: PLAY already started (...), close connection and wait for reconnect` 并返回 `False`，不写 socket。
3. 发送失败时 `stop_event` 已被 `_send_empty_play()` / 发送链路置位，`run()` 的循环条件随之退出，`finally` 关闭 socket；同一连接上不做任何补发或恢复尝试。
4. `sendall()` 部分成功的情况按“可能已到达接收端”处理：不假设零字节发送，一律走关闭重连路径。
5. `_safe_empty_play()` 的调用顺序保证不引入状态机：只读三个布尔量（`_play_started / _empty_play_sent / stop_event`），不新增中间态。

---

## 6. 13 项测试逐项结果

测试文件：`test_p0_wifi_server.py`（离线，mock socket，不连接 ESP32）
执行：`.venv/bin/python test_p0_wifi_server.py`（工作目录为工程根）

| # | 测试项 | 结果 | 观测 |
|---|---|---|---|
| 1 | 正常 PLAY 成功，不额外发送空 PLAY | PASS | reply_calls=1，empty=0，会话已清理 |
| 2 | PCM 为空，发送一次空 PLAY | PASS | empty=1（真实 `pcm_to_wav` 抛异常走 wav-failed 出口） |
| 3 | 4MB 超限，发送一次空 PLAY | PASS | empty=1，`_session_overflow` 复位为 False |
| 4 | ASR 异常，发送一次空 PLAY | PASS | empty=1 |
| 5 | 分类异常，发送一次空 PLAY | PASS | empty=1 |
| 6 | LLM 异常，发送一次空 PLAY | PASS | empty=1 |
| 7 | TTS 异常，发送一次空 PLAY | PASS | empty=1（唤醒确认语路径） |
| 8 | WAV 处理异常，发送一次空 PLAY | PASS | empty=1 |
| 9 | 空 PLAY 发送失败，正确记录错误 | PASS | 返回 False，`stop_event` 置位，未记录为成功 |
| 10 | PLAY 头发送失败，不补发空 PLAY | PASS | 返回 False，`_play_started=True`，empty=0 |
| 11 | PCM 中途失败，不补发空 PLAY | PASS | 返回 False，`_play_started=True`，empty=0 |
| 12 | 新连接建立后 C3 只发送一次 | **BLOCKED** | 见第 4 节，本阶段未实施 C3；未标记为 PASS |
| 13 | 重复进入结束处理，不重复发送空 PLAY | PASS | 同回合两次调用 `_safe_empty_play` 仅 1 帧；无会话 RPTF 不发 |

合计：12 PASS / 0 FAIL / 1 BLOCKED。

静态检查：`.venv/bin/python -m py_compile pc/wifi_server.py` → 通过（`COMPILE_OK`）。

说明：仓库内原本不存在 pytest 测试设施（无 `tests/`、`pytest.ini`），本轮新增的测试脚本为独立可执行文件，放在工程目录之外的临时目录中运行，未向仓库新增测试文件。

---

## 7. 未完成事项与风险

未完成：

1. **C3 新连接补偿**未实施（BLOCKED，理由见第 4 节）。
2. 未做真实设备验证：本轮按权限禁止连接 ESP32，所有结论基于 mock socket 与静态阅读。

风险与已知限制：

1. **`sendall()` 部分成功不可判定**：半截 PLAY 后设备可能阻塞在 `receiveBytes()` 等剩余字节，已按设计选择关闭连接并等待重连，未做应用层超时/重试。
2. **空 PLAY 与设备状态相位仍不完全同步**：路径 1/3–10 的空 PLAY 依赖“设备此刻处于 WAIT_PLAY”这一既有假设；若设备因其他原因已脱离该相位，空 PLAY 会被当作一次零长度播放（`playPCM(0)` + `notifyPlaybackDone()`），副作用为一次冷却，不会造成新的死锁。
3. **`_session_overflow` 只是本轮信号**：若设备在 4MB 丢弃后未发 RPTF，PC 侧不会主动解锁（本阶段未引入定时兜底）。
4. `_safe_empty_play()` 的 `reason` 仅用于日志，未进入任何协议字段。
5. `_send_reply()` 返回值语义新增（`True/False`），当前仅被 `_handle_rptf` 使用；未发现其他调用方依赖其原先的 `None` 返回值。

---

## 8. Git 与工作区保护情况

- HEAD 复核：`25afd3bbb942ddd789426796e1544b5219ac7897`（修改前后一致，未变更）。
- 本阶段未执行任何 Git 写操作（无 `reset / clean / checkout / stash / add / commit`）。
- 工作区原有未提交修改全部保留：`docs/architecture.md`、`docs/modules.md`、`firmware/esp32-mic-test/*`、`pc/__init__.py`、`pc/config.py`、`pc/tts.py`、`scripts/gen_hi_hello_pcm.py` 及若干 `.bak_*` 未跟踪文件，均未被触碰。
- 改前快照备份：`/tmp/wifi_server.before.py`（SHA256 `58f49e27…8c68`，与修改前仓库文件逐字节一致）。
- 本次只改动 `pc/wifi_server.py` 一个文件；固件、音频采集、VAD、Whisper、TTS 参数、独立 ADC DMA 探针均未改动。

---

## 9. 状态

按阶段指令，**在此停止**，不进入真实设备验证。等待审核意见后再决定是否进行硬件验证或推进 C3。
