# TTS 引擎切换说明（Audio8 本地 / Edge 在线）

改造日期：2026-11-17
改动文件：`pc/tts.py`（重写，原版备份 `pc/tts.py.bak_edge`）、`pc/config.py`（新增 TTS 引擎配置块）

## 1. 现在的行为

`TTSEngine()` 默认走 **audio8**（本地 Audio8-TTS-Preview-0.1B-ONNX-INT8），接口与原来完全一致，
`text_to_speak.py`、`voice_pipeline.py`、`wifi_server.py`、`pc_chat.py` 均无需改动。

```python
TTSEngine()                      # 默认引擎（config.TTS_ENGINE，默认 audio8）
TTSEngine(engine="edge")         # 强制走在线 Edge TTS
TTSEngine(engine="audio8", fallback="")   # 关闭自动回退
tts.last_engine                  # 最近一次实际生效的引擎，便于日志排查
tts.available()                  # 探测 audio8 服务是否在线
```

主引擎合成失败（服务未启动、超时、返回异常）时，自动回退到 `TTS_FALLBACK_ENGINE`（默认 edge），
保证 ESP32 那边不会因为本地服务挂掉而全程哑巴。

## 2. 前置条件：先启动本地服务

```bash
bash /home/hqb/ai-apps/audio8-tts-onnx-0.1b/serve_8024.sh
```

服务为 OpenAI 兼容 HTTP：`GET /api/health`、`POST /v1/audio/speech`，默认 `127.0.0.1:8024`。
模型加载约 20 秒，健康检查通过后再启动 `wifi_server.py`。

## 3. 配置项（pc/config.py）

| 配置 | 默认值 | 说明 |
|---|---|---|
| `TTS_ENGINE` | `audio8` | 主引擎：audio8 / edge |
| `TTS_FALLBACK_ENGINE` | `edge` | 回退引擎，空串关闭回退 |
| `AUDIO8_SERVICE_URL` | `http://127.0.0.1:8024` | 也可指向 tts-hub 网关 `:18084` |
| `AUDIO8_MODEL` | `arktts-0.1b` | 请求体 model 字段 |
| `AUDIO8_VOICE` | `default` | audio8 服务音色（支持克隆音色名） |
| `AUDIO8_TIMEOUT_S` | `300` | 单段合成超时 |
| `AUDIO8_MAX_CHARS` | `60` | 单段最大字数，超出按句切分后拼接 |

以上均可用同名环境变量覆盖，便于临时切换而不改代码（例：`TTS_ENGINE=edge python pc_chat.py`）。

## 4. 实测数据（本机 i5-13500H，ARKTTS_THREADS=5）

| 引擎 | 输出格式 | 文本 | 音频时长 | 合成耗时 | RTF |
|---|---|---|---|---|---|
| audio8 | 44100Hz/1ch/16bit | 3 字 | 0.74s | 4.59s | 6.18 |
| audio8 | 44100Hz/1ch/16bit | 22 字 | 5.34s | 13.72s | 2.57 |
| audio8 | 44100Hz/1ch/16bit | 44 字 | 9.75s | 22.77s | 2.33 |
| audio8（分段拼接 3 段） | 44100Hz/1ch/16bit | 62 字 | 13.33s | 47.54s | 3.57 |
| edge | 24000Hz/1ch/16bit | 22 字 | 4.51s | 3.61s | 0.80 |

结论：audio8 稳定在 **RTF 2.3~3.6**，即一句话要等 10~20 秒才出声；edge 为 RTF 0.8。
若用于实时语音对话，体验差距明显；audio8 更适合长文本配音、离线场景、音色克隆。

## 5. 与 ESP32 播放链路的格式兼容

audio8 输出 44100Hz 单声道 16bit WAV。`wifi_server._send_play_header()` 已做下混 + `resample_poly`
重采样到 16000Hz + clip + int16，实测 44.1k → 16k 转换正常（13.33s → 213253 帧 → 426506 字节 PCM16，
按 4096 字节分块共 105 块），ESP32 侧 I2S 无需改动。

固件在 `_waitingForPlayback` 期间只丢弃麦克风数据、无总超时判定，因此合成慢不会导致链路断开，
但会有长时间静默。

## 6. 后续可选的体验优化（尚未实施）

1. 合成前先推一个极短提示音，缓解 10~20 秒静默焦虑。
2. 用 audio8 流式能力改协议为「未知总长边合成边推」，需要改 `PLAY|size` 头协议与固件状态机。
3. 按场景路由：日常短对话走 edge（低延迟），长文本/克隆走 audio8。

---

## 变更记录 2026-11-20：默认引擎切回 edge，音色与 audio8 对齐

- `config.py::TTS_ENGINE` 默认值：`audio8` → `edge`
- `config.py::TTS_FALLBACK_ENGINE` 默认值：`edge` → `audio8`（主引擎 edge 失败时回退本地）
- `config.py::TTS_VOICE`：`zh-CN-XiaoxiaoNeural` → 英文男声 Andrew（en-US，采于 audio8 同名音色）
- `pc/esp32_voice_ai_env` 中 `edge-tts` 7.2.8 → 7.3.1（7.2.8 连接微软服务返回 403）
- 保留 audio8 代码与手动切换：`TTS_ENGINE=audio8 python wifi_server.py`（需先起 8024 服务）
- 注意：`TTSEngine(engine="audio8", voice=...)` 会覆盖 audio8 音色，手切 audio8 时请勿传 edge 音色名
- 备份文件：`config.py.bak_20261120_1935`、`tts.py.bak_20261120_1935`、`TTS_AUDIO8.md.bak_20261120_1935`

## 变更记录 2026-11-20：edge 默认音色改为中文男声 Yunxia

- `config.py::TTS_VOICE`：英文男声 → `zh-CN-YunxiaNeural`（zh-CN 中文男声，英文单词混读清晰，中位音高约 293Hz 偏年轻/童声）
- 同步位置：`pc/config.py`、`pc/tts.py`（VOICE 与 docstring 示例）、`pc/__init__.py` 使用示例、`docs/architecture.md`、`docs/modules.md`
- audio8 侧 `AUDIO8_VOICE=en-us-andrew` 保持不变；手切 audio8 时请显式传 audio8 音色，勿传 edge 音色名
- 备份文件：`*.bak_20261120_2116`（同样式后缀，见各目录）
