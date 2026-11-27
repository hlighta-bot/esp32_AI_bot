"""
TTS 语音合成模块
==================

将文字转换为 WAV 音频数据。默认使用本地 Audio8 0.1B ONNX TTS（离线），
同时保留微软 Edge TTS 在线引擎，可按场景切换或在本地服务不可用时自动回退。

引擎:
  - audio8: 本地 Audio8-TTS-Preview-0.1B-ONNX-INT8，走 HTTP 服务 :8024
            （OpenAI 兼容 POST /v1/audio/speech，返回 WAV）
  - edge:   微软 Edge TTS 在线合成（需联网，依赖 edge-tts + pydub/ffmpeg）

依赖:
  - audio8: 标准库 urllib + wave（无需第三方包），需先启动本地服务
            bash /home/hqb/ai-apps/audio8-tts-onnx-0.1b/serve_8024.sh
  - edge:   edge-tts、pydub、系统 ffmpeg

接口（保持与原版一致，上层无需改动）:
  TTSEngine.synthesize(text)                - 文字 → WAV bytes
  TTSEngine.synthesize_to_file(text, path)  - 文字 → WAV 文件

使用示例:
  from tts import TTSEngine

  tts = TTSEngine()                  # 引擎取 config.TTS_ENGINE（默认 edge）
  wav_bytes = tts.synthesize("你好世界")
  tts.synthesize_to_file("你好世界", "out.wav")

  TTSEngine(engine="edge")           # 显式用在线 Edge TTS
  TTSEngine(engine="audio8", fallback="edge")  # 本地优先，失败回退在线
"""

import asyncio
import io
import json
import os
import tempfile
import urllib.request
import wave
from pathlib import Path

try:
    import edge_tts
except ImportError:  # 只用 audio8 时不强依赖
    edge_tts = None

try:
    from pydub import AudioSegment
except ImportError:
    AudioSegment = None

from config import TTS_VOICE, TTS_RATE, TTS_PITCH

try:
    from config import (
        TTS_ENGINE,
        TTS_FALLBACK_ENGINE,
        AUDIO8_SERVICE_URL,
        AUDIO8_MODEL,
        AUDIO8_VOICE,
        AUDIO8_TIMEOUT_S,
        AUDIO8_MAX_CHARS,
    )
except ImportError:  # 兼容尚未补充配置项的旧 config
    TTS_ENGINE = os.getenv("TTS_ENGINE", "edge")
    TTS_FALLBACK_ENGINE = os.getenv("TTS_FALLBACK_ENGINE", "edge")
    AUDIO8_SERVICE_URL = os.getenv("AUDIO8_SERVICE_URL", "http://127.0.0.1:8024")
    AUDIO8_MODEL = os.getenv("AUDIO8_MODEL", "arktts-0.1b")
    AUDIO8_VOICE = os.getenv("AUDIO8_VOICE", "en-us-andrew")
    AUDIO8_TIMEOUT_S = float(os.getenv("AUDIO8_TIMEOUT_S", "300"))
    AUDIO8_MAX_CHARS = int(os.getenv("AUDIO8_MAX_CHARS", "60"))


# 本地 HTTP 请求不经过系统代理
_OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def _split_text(text, max_chars):
    """按句读切分文本并合并到不超过 max_chars 的片段。

    Audio8 单次推理过长会占用过大内存，分段后拼接可稳定长时间合成。
    """
    import re

    limit = max(20, int(max_chars or 0))
    text = (text or "").strip()
    if not text:
        return []
    if len(text) <= limit:
        return [text]

    parts = [s for s in re.split(r"(?<=[。！？!?；;\n])", text) if s and s.strip()]
    chunks = []
    buf = ""
    for part in parts:
        while len(part) > limit:
            if buf:
                chunks.append(buf)
                buf = ""
            chunks.append(part[:limit])
            part = part[limit:]
        if len(buf) + len(part) <= limit:
            buf += part
        else:
            if buf:
                chunks.append(buf)
            buf = part
    if buf:
        chunks.append(buf)
    return chunks


def _wav_params(wav_bytes):
    """返回 (采样率, 声道数, 采样位宽, 帧数)，解析失败返回 None。"""
    try:
        with wave.open(io.BytesIO(wav_bytes), "rb") as w:
            return (w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes())
    except Exception:
        return None


def _concat_wav(blobs):
    """拼接同格式 PCM WAV；格式不一致时返回 None。"""
    if not blobs:
        return None
    if len(blobs) == 1:
        return blobs[0]

    frames = []
    params = None
    for blob in blobs:
        try:
            with wave.open(io.BytesIO(blob), "rb") as w:
                cur = (w.getframerate(), w.getnchannels(), w.getsampwidth())
                if params is None:
                    params = cur
                elif cur != params:
                    return None
                frames.append(w.readframes(w.getnframes()))
        except Exception:
            return None
    if params is None:
        return None

    out = io.BytesIO()
    with wave.open(out, "wb") as w:
        w.setnchannels(params[1])
        w.setsampwidth(params[2])
        w.setframerate(params[0])
        for data in frames:
            w.writeframes(data)
    return out.getvalue()


class TTSEngine:
    """TTS 语音合成引擎 - 文字转语音

    支持 audio8（本地离线，默认）与 edge（在线）两种引擎，接口保持一致。
    """

    # 默认引擎与回退引擎（来自 config）
    ENGINE = TTS_ENGINE
    FALLBACK = TTS_FALLBACK_ENGINE

    # 预设音色 (微软 Edge TTS 中文男声 Yunxia)，默认从 config 读取
    VOICE = TTS_VOICE
    RATE = TTS_RATE
    PITCH = TTS_PITCH

    def __init__(self, voice=None, rate=None, pitch=None, engine=None, fallback=None):
        """初始化 TTS 引擎

        Args:
            voice: 音色名。audio8 用其服务音色（默认 default / en-us-andrew），edge 用如 zh-CN-YunxiaNeural；
                   None 时按引擎各取配置默认值
            rate: edge 语速，如 "-10%" 慢 10%（audio8 忽略）
            pitch: edge 音调，如 "-1Hz"（audio8 忽略）
            engine: "audio8" 或 "edge"，None 时取 config.TTS_ENGINE
            fallback: 回退引擎，None 时取 config.TTS_FALLBACK_ENGINE；空串表示不回退
        """
        self.engine = (engine or self.ENGINE or "audio8").strip().lower()
        self.fallback = (self.FALLBACK if fallback is None else fallback) or ""
        self.fallback = self.fallback.strip().lower()

        # edge 参数
        self._voice = voice or self.VOICE
        self._rate = rate or self.RATE
        self._pitch = pitch or self.PITCH

        # audio8 参数
        self._a8_url = str(AUDIO8_SERVICE_URL).rstrip("/")
        self._a8_model = AUDIO8_MODEL
        self._a8_timeout = float(AUDIO8_TIMEOUT_S)
        self._a8_max_chars = int(AUDIO8_MAX_CHARS)
        self._a8_voice = AUDIO8_VOICE
        if voice and self.engine == "audio8":
            # 显式指定音色时按 audio8 服务音色处理（如 default / zh_female / 克隆音色）
            self._a8_voice = voice

        # 最近一次实际使用的引擎（供日志排查）
        self.last_engine = None

    # --------------------------------------------------------
    # 公共接口
    # --------------------------------------------------------

    def synthesize(self, text):
        """将文字合成为 WAV 音频

        流程: 按主引擎合成；主引擎失败且配置了回退引擎时自动回退。

        Args:
            text: 要合成的文字

        Returns:
            bytes 或 None: WAV 格式的音频数据，失败返回 None
        """
        text = (text or "").strip()
        if not text:
            return None

        order = [self.engine]
        if self.fallback and self.fallback != self.engine:
            order.append(self.fallback)

        for name in order:
            if name == "audio8":
                wav_bytes = self._synthesize_audio8(text)
            elif name == "edge":
                wav_bytes = self._synthesize_edge(text)
            else:
                wav_bytes = None
            if wav_bytes:
                self.last_engine = name
                return wav_bytes

        self.last_engine = None
        return None

    def synthesize_to_file(self, text, output_path):
        """将文字合成为 WAV 并保存到文件

        Args:
            text: 要合成的文字
            output_path: 输出 WAV 文件路径

        Returns:
            bool: 成功返回 True
        """
        wav_bytes = self.synthesize(text)
        if wav_bytes is None:
            return False

        Path(output_path).write_bytes(wav_bytes)
        return True

    def available(self):
        """检查主引擎当前是否可用（audio8 会探测本地服务健康状态）。"""
        if self.engine == "audio8":
            return self._audio8_health() is not None
        return True

    # --------------------------------------------------------
    # Audio8 本地引擎
    # --------------------------------------------------------

    def _audio8_health(self):
        """探测 Audio8 服务健康状态，返回 dict 或 None。"""
        try:
            req = urllib.request.Request(f"{self._a8_url}/api/health", method="GET")
            with _OPENER.open(req, timeout=3.0) as resp:
                if int(resp.status) != 200:
                    return None
                return json.loads(resp.read().decode("utf-8"))
        except Exception:
            return None

    def _audio8_request(self, chunk):
        """单段文本 → WAV bytes，失败返回 None。"""
        payload = {
            "model": self._a8_model,
            "input": chunk,
            "voice": self._a8_voice,
            "response_format": "wav",
        }
        data = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        req = urllib.request.Request(
            f"{self._a8_url}/v1/audio/speech",
            data=data,
            headers={"Content-Type": "application/json", "Accept": "audio/wav"},
            method="POST",
        )
        try:
            with _OPENER.open(req, timeout=self._a8_timeout) as resp:
                if int(resp.status) != 200:
                    return None
                body = resp.read()
                return body or None
        except Exception:
            return None

    def _synthesize_audio8(self, text):
        """文字 → Audio8 本地服务 → WAV bytes

        长文本按句切分为不超过 60 字的片段，逐段合成后拼接为完整 WAV。

        Args:
            text: 要合成的文字

        Returns:
            bytes 或 None: WAV 音频数据
        """
        chunks = _split_text(text, self._a8_max_chars) or [text]
        blobs = []
        for chunk in chunks:
            blob = self._audio8_request(chunk)
            if not blob:
                return None
            blobs.append(blob)

        if len(blobs) == 1:
            return blobs[0]

        merged = _concat_wav(blobs)
        if merged is not None:
            return merged

        # 采样格式不一致时用 pydub 兜底拼接
        if AudioSegment is None:
            return blobs[0]
        try:
            combined = None
            for blob in blobs:
                seg = AudioSegment.from_wav(io.BytesIO(blob))
                combined = seg if combined is None else combined + seg
            out = io.BytesIO()
            combined.export(out, format="wav")
            return out.getvalue()
        except Exception:
            return blobs[0]

    # --------------------------------------------------------
    # Edge 在线引擎
    # --------------------------------------------------------

    def _synthesize_edge(self, text):
        """文字 → Edge TTS → WAV bytes（原有在线链路）。"""
        mp3_bytes = self._text_to_mp3(text)
        if mp3_bytes is None:
            return None
        return self._mp3_to_wav(mp3_bytes)

    def _text_to_mp3(self, text):
        """文字 → MP3 字节 (使用 Edge TTS WebSocket 流式获取)

        Args:
            text: 要合成的文字

        Returns:
            bytes 或 None: MP3 音频数据
        """
        if edge_tts is None:
            return None

        try:
            async def _run():
                communicate = edge_tts.Communicate(
                    text=text,
                    voice=self._voice,
                    rate=self._rate,
                    pitch=self._pitch,
                )
                mp3_buffer = io.BytesIO()
                async for chunk in communicate.stream():
                    if chunk["type"] == "audio":
                        mp3_buffer.write(chunk["data"])
                return mp3_buffer.getvalue()

            return asyncio.run(_run())
        except Exception:
            return None

    def _mp3_to_wav(self, mp3_bytes):
        """MP3 字节 → WAV 字节 (使用 pydub + ffmpeg)

        Args:
            mp3_bytes: MP3 音频数据

        Returns:
            bytes 或 None: WAV 音频数据
        """
        if AudioSegment is None:
            return None

        tmp_path = None
        try:
            # pydub 需要从文件读取，写入临时文件
            with tempfile.NamedTemporaryFile(suffix=".mp3", delete=False) as tmp:
                tmp.write(mp3_bytes)
                tmp_path = tmp.name

            audio = AudioSegment.from_mp3(tmp_path)
            wav_buffer = io.BytesIO()
            audio.export(wav_buffer, format="wav")
            return wav_buffer.getvalue()

        except Exception:
            return None

        finally:
            if tmp_path and os.path.exists(tmp_path):
                os.unlink(tmp_path)


# ============================================================
# __main__ 入口 - 独立测试 (python tts.py "你好")
# ============================================================

if __name__ == "__main__":
    import sys
    import time

    text = " ".join(sys.argv[1:]) if len(sys.argv) > 1 else "你好，世界"
    output = "tts_test.wav"

    tts = TTSEngine()
    print(f"引擎: {tts.engine}（回退: {tts.fallback or '无'}）")
    if tts.engine == "audio8":
        print(f"Audio8 服务: {tts._a8_url} 健康: {bool(tts._audio8_health())}")

    started = time.perf_counter()
    ok = tts.synthesize_to_file(text, output)
    elapsed = time.perf_counter() - started

    if not ok:
        print("合成失败")
        sys.exit(1)

    info = _wav_params(Path(output).read_bytes())
    if info:
        rate, channels, width, frames = info
        duration = frames / rate if rate else 0
        print(
            f"已保存 {output}: {rate}Hz/{channels}ch/{width*8}bit "
            f"时长 {duration:.2f}s 耗时 {elapsed:.2f}s"
            + (f" RTF {elapsed/duration:.2f}" if duration else "")
        )
    print(f"实际使用引擎: {tts.last_engine}")
