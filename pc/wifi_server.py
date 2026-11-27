"""
wifi_server.py - ESP32 上行录音接收 + 下行 TTS 发送
====================================================

Phase 1 主链路的服务端：

  ESP32 (MAX9814 → VAD → RECM 流 → RPTF)
        │
        │ TCP 长连接
        ▼
  本服务
        │
        ▼
  voice_pipeline
        │
        ▼
  PLAY + chunks + ACK

重要：

本版本使用 TCP 长连接。

一次 TCP 连接可以处理多轮：

    RECM
      ↓
    RPTF
      ↓
    Whisper / LLM / TTS
      ↓
    PLAY + chunks + ACK
      ↓
    等待下一轮 RECM
      ↓
    RPTF
      ↓
    ...

socket.timeout 不代表 TCP 断开。
只有：

    recv() == b""
    ConnectionResetError
    其他真正的 socket 错误

才会结束 ClientSession。

aidlux 兼容性：
  - 仅使用 Python 标准库（socket / threading / struct）
  - 单进程多线程（非 asyncio）
  - 无第三方网络依赖，可原样搬入 aidlux slim Python
  - voice_pipeline 内使用的 asr/llm/tts 依赖保持外部注入

协议（与 firmware/esp32/src/protocol/frame.h 一致）：

上行：

    RECM | u16 flags | u32 chunk_size | pcm (<=4096)
    RPTF | u32 total_size

下行：

    PLAY | u32 size
    chunk + ACK ×N

运行：

    python wifi_server.py

默认：

    0.0.0.0:8888

也可以：

    python wifi_server.py --port 9000
    python wifi_server.py --host 127.0.0.1
"""

import argparse
import io
import os
import socket
import struct
import sys
import threading
import time
from pathlib import Path


# ============================================================
# 项目内模块
# ============================================================

sys.path.insert(
    0,
    str(Path(__file__).resolve().parent)
)

import config

import recording_store

from send_wav import ESP32Player

from voice_pipeline import (
    pipeline_text,
    pcm_to_wav,
    transcribe,
    synthesize,
    wav_duration_seconds,
)

from command_router import (
    CommandRouter,
    CommandType,
)


# ============================================================
# 协议常量
# ============================================================

PROTOCOL_REC = config.PROTOCOL_REC
PROTOCOL_RPTF = config.PROTOCOL_RPTF
PROTOCOL_PLAY = config.PROTOCOL_PLAY
PROTOCOL_ACK = config.PROTOCOL_ACK

CHUNK_SIZE = config.CHUNK_SIZE


# ============================================================
# 单段录音最大长度
# ============================================================

MAX_SESSION_BYTES = 4 * 1024 * 1024


# ============================================================
# socket 轮询间隔
#
# PC 侧主动推流时，需要让 run() 线程尽快让出 socket。
#
# 采用短超时轮询：
#   _recv_exact() 遇到 socket.timeout 本来就 continue 重试，
#   语义不变，只是把检查粒度从 TCP_IO_TIMEOUT 收紧到 200ms。
# ============================================================

SOCK_POLL_TIMEOUT = 0.2


# ============================================================
# PC 侧主动推流中断信号
#
# 改造背景：
#
#   MAX9814 模拟麦克风不可用，
#   链路改为：
#
#       PC 端输入 → LLM → TTS → PLAY → ESP32 播放
#
# 推流必须独占 socket（要逐块收 ACK），
# 因此需要把 run() 线程从 recv() 中叫出来。
# ============================================================

class _RecvInterrupted(Exception):
    """run() 阻塞等待上行帧时，被 PC 侧推流请求中断。"""
    pass


# ============================================================
# ClientSession
# ============================================================

class ClientSession(threading.Thread):
    """
    处理一个 ESP32 TCP 长连接。

    生命周期：

        accept
          ↓
        connected
          ↓
        等待 RECM
          ↓
        RECM × N
          ↓
        RPTF
          ↓
        Whisper / LLM / TTS
          ↓
        PLAY + chunks + ACK
          ↓
        继续等待 RECM
          ↓
        ...

    只在真正 TCP 断开时退出。
    """

    def __init__(
        self,
        sock,
        addr,
        llm_engine=None,
    ):
        super().__init__(daemon=True)

        self.sock = sock
        self.addr = addr
        self.llm_engine = llm_engine

        self.stop_event = threading.Event()

        self.log_prefix = (
            f"[sess {addr[0]}:{addr[1]}]"
        )

        # 当前录音 PCM
        self._session_pcm = None
        self._session_bytes = 0
        self._session_t0 = None

        # 当前待发送 PCM
        self._pending_pcm = b""

        # ========================================================
        # P0 播放解锁状态（PC 端永久失聪修复）
        #
        # _play_started     ：本回合是否已经开始发送 PLAY 头/PCM
        #                     （半截 PLAY 后禁止任何补发）
        # _empty_play_sent  ：本回合是否已经发送过空 PLAY（防重复）
        # _session_overflow ：本回合 PCM 是否因 4MB 上限被丢弃
        # ========================================================
        self._play_started = False

        self._empty_play_sent = False

        self._session_overflow = False

        # ========================================================
        # 会话控制层 (P1 + P2)
        #
        # CommandRouter 负责 ASR 文本分类：
        #   WAKE_WORD / INTERRUPT / USER_TEXT
        #
        # _wake_activated:
        #   False = SLEEPING（待唤醒）
        #   True  = ACTIVE（可对话）
        #
        # 本层不依赖任何 LLM。
        # 切换 LLM Provider 不影响此逻辑。
        # ========================================================

        self._command_router = CommandRouter()
        self._wake_activated = False

        # ========================================================
        # PC 侧主动推流控制
        #
        # _recv_interrupt:
        #   置位后 _recv_exact() 在轮询点抛 _RecvInterrupted，
        #   让 run() 立刻交出 socket。
        #
        # _reading:
        #   run() 是否正处于「读 socket」窗口内。
        #
        # _speaking:
        #   推流进行中，run() 不得进入读取。
        #
        # _speak_lock:
        #   同一时刻只允许一路推流。
        # ========================================================

        self._recv_interrupt = threading.Event()
        self._reading = threading.Event()
        self._speaking = threading.Event()
        self._speak_lock = threading.Lock()


    # ========================================================
    # 底层：读取指定数量
    # ========================================================

    def _recv_exact(self, n):
        """
        读取恰好 n 字节。

        返回：

            bytes
                成功读取

            None
                TCP 真正断开或发生不可恢复错误

        特别注意：

            socket.timeout

        不代表连接断开。

        它只表示：

            在当前 timeout 时间内暂时没有收到数据。

        因此 timeout 后继续等待。
        """

        if n <= 0:
            return b""

        chunks = []

        remaining = n

        while remaining > 0:

            if self.stop_event.is_set():
                return None

            try:

                buf = self.sock.recv(
                    remaining
                )

            except socket.timeout:

                # =================================================
                # PC 侧要求推流：立刻让出 socket
                #
                # 只在「等 run() 线程退出读取」阶段置位，
                # 推流开始后标志即清零，
                # 不影响 _send_play_chunks() 读 ACK。
                # =================================================

                if self._recv_interrupt.is_set():

                    raise _RecvInterrupted()

                # =================================================
                # 关键修改：
                #
                # timeout != TCP disconnect
                #
                # ESP32 可能只是暂时没有说话。
                # 保持 TCP 长连接，继续等待。
                # =================================================

                continue

            except ConnectionResetError:

                print(
                    f"{self.log_prefix} "
                    f"connection reset by peer"
                )

                return None

            except OSError as e:

                print(
                    f"{self.log_prefix} "
                    f"socket recv error: {e}"
                )

                return None

            except Exception as e:

                print(
                    f"{self.log_prefix} "
                    f"unexpected recv error: {e}"
                )

                return None


            # =====================================================
            # recv() 返回 b""：
            #
            # 这是 TCP FIN。
            #
            # 此时才是真正的“对端关闭连接”。
            # =====================================================

            if not buf:

                print(
                    f"{self.log_prefix} "
                    f"peer closed TCP connection"
                )

                return None


            chunks.append(buf)

            remaining -= len(buf)


        return b"".join(chunks)


    # ========================================================
    # 主线程
    # ========================================================

    def run(self):

        print(
            f"{self.log_prefix} connected"
        )

        try:

            while not self.stop_event.is_set():

                # ================================================
                # 等待下一帧
                #
                # 如果 ESP32 暂时没有说话：
                #
                #     socket.timeout
                #
                # 不退出。
                # ================================================

                # ================================================
                # PC 侧推流进行中：不碰 socket
                # ================================================

                if self._speaking.is_set():

                    time.sleep(0.01)

                    continue


                frame = self._read_one_frame()


                if frame is None:

                    # 真正 TCP 断开
                    break


                kind, payload = frame


                if kind == "PAUSED":

                    # PC 侧正在准备推流，本轮让出 socket
                    continue


                if kind == "RECM":

                    self._handle_rec(
                        payload
                    )


                elif kind == "RPTF":

                    self._handle_rptf(
                        payload
                    )


                elif kind == "SKIP":

                    # 未知 magic。
                    #
                    # _read_one_frame() 已经处理了
                    # 一个 4-byte magic。
                    #
                    # 这里继续等待下一帧。
                    continue


                else:

                    print(
                        f"{self.log_prefix} "
                        f"unknown frame: {kind!r}"
                    )


        except (
            BrokenPipeError,
            ConnectionResetError,
            ConnectionAbortedError,
        ) as e:

            print(
                f"{self.log_prefix} "
                f"[conn] socket closed: {e!r}"
            )

            self.stop_event.set()


        except Exception as e:

            # P0-A：异常不允许无控制地穿透 run()。
            # 记录日志、置位停止信号，由 finally 统一关闭连接。
            print(
                f"{self.log_prefix} "
                f"[conn] unexpected error, "
                f"session aborted: {e!r}"
            )

            self.stop_event.set()


        finally:

            try:

                self.sock.close()

            except Exception:
                pass


            print(
                f"{self.log_prefix} exited"
            )


    # ========================================================
    # 读取一帧
    # ========================================================

    def _read_one_frame(self):

        self._reading.set()

        try:

            return self._read_one_frame_inner()

        except _RecvInterrupted:

            return (
                "PAUSED",
                None
            )

        finally:

            self._reading.clear()


    def _read_one_frame_inner(self):
        """
        读取：

            RECM
            RPTF

        返回：

            ("RECM", payload)
            ("RPTF", total)
            ("SKIP", magic)

        TCP 真正断开：

            None
        """

        # ========================================================
        # 读取 4-byte magic
        # ========================================================

        magic = self._recv_exact(4)


        if magic is None:
            return None


        # ========================================================
        # RECM
        # ========================================================

        if magic == PROTOCOL_REC:

            # flags(2) + size(4)
            header = self._recv_exact(6)


            if header is None:
                return None


            flags = struct.unpack(
                "<H",
                header[0:2]
            )[0]


            chunk_size = struct.unpack(
                "<I",
                header[2:6]
            )[0]


            if (
                chunk_size == 0
                or chunk_size > MAX_SESSION_BYTES
            ):

                print(
                    f"{self.log_prefix} "
                    f"invalid RECM size={chunk_size}"
                )

                return None


            pcm = self._recv_exact(
                chunk_size
            )


            if pcm is None:
                return None


            return (
                "RECM",
                (
                    flags,
                    pcm
                )
            )


        # ========================================================
        # RPTF
        # ========================================================

        elif magic == PROTOCOL_RPTF:

            header = self._recv_exact(4)


            if header is None:
                return None


            total = struct.unpack(
                "<I",
                header
            )[0]


            return (
                "RPTF",
                total
            )


        # ========================================================
        # 未知 magic
        # ========================================================

        else:

            print(
                f"{self.log_prefix} "
                f"bad magic {magic!r}, resyncing"
            )


            return (
                "SKIP",
                magic
            )


    # ========================================================
    # RECM
    # ========================================================

    def _handle_rec(self, payload):

        flags, pcm = payload


        # ========================================================
        # 新建一段录音
        # ========================================================

        if (
            not hasattr(
                self,
                "_session_pcm"
            )
            or self._session_pcm is None
        ):

            self._session_pcm = []

            self._session_bytes = 0

            self._session_overflow = False

            self._session_t0 = time.time()


            print(
                f"{self.log_prefix} "
                f"new recording session"
            )


        # ========================================================
        # 累加 PCM
        # ========================================================

        self._session_pcm.append(
            pcm
        )

        self._session_bytes += len(
            pcm
        )


        # ========================================================
        # VAD trigger
        # ========================================================

        if flags & 0x0002:

            print(
                f"{self.log_prefix} "
                f"VAD trigger, "
                f"first byte={flags & 0x0001}"
            )


        # ========================================================
        # 防止无限增长
        # ========================================================

        if (
            self._session_bytes
            > MAX_SESSION_BYTES
        ):

            print(
                f"{self.log_prefix} "
                f"session too large "
                f"({self._session_bytes}), drop"
            )

            # P0-A：记录"本轮 PCM 被丢弃"，
            # RPTF 时必须仍然发送一次空 PLAY 解锁 ESP32。
            self._session_overflow = True

            self._session_pcm = None

            self._session_bytes = 0


    # ========================================================
    # RPTF
    # ========================================================

    def _handle_rptf(self, total_size):

        t0 = time.time()

        # ========================================================
        # P0：每回合复位播放解锁状态
        # ========================================================
        self._play_started = False

        self._empty_play_sent = False

        # 未产生可播放 PCM 时的解锁原因（日志 / 验收用）
        reply_reason = "no-tts"


        # ========================================================
        # 必须先收到 RECM
        # ========================================================

        if (
            not hasattr(
                self,
                "_session_pcm"
            )
            or self._session_pcm is None
        ):

            # ----------------------------------------------------
            # P0-A 出口 1：
            #
            # PCM 因 4MB 上限被丢弃（_handle_rec 已置位），
            # 此时没有任何可送 ASR 的数据，
            # 但 ESP32 已经发出 RPTF 并进入 WAITING_FOR_PLAYBACK，
            # 必须发送一次空 PLAY 解锁。
            # ----------------------------------------------------
            if self._session_overflow:

                print(
                    f"{self.log_prefix} "
                    f"[rptf] no PCM (dropped by size limit), "
                    f"send empty PLAY to unlock ESP32"
                )

                self._session_overflow = False

                self._clear_session()

                self._safe_empty_play(
                    "overflow-drop"
                )

                print(
                    f"{self.log_prefix} "
                    f"round took "
                    f"{time.time() - t0:.1f}s"
                )

                return

            # ----------------------------------------------------
            # P0-A 出口 2：
            #
            # 真正的"没有录音会话"（重复 RPTF / 协议错乱）。
            # 此时不发送空 PLAY，避免重复解锁。
            # ----------------------------------------------------
            print(
                f"{self.log_prefix} "
                f"RPTF without RECM, skip "
                f"(no session, no PLAY)"
            )

            return


        # ========================================================
        # 合并 PCM
        # ========================================================

        pcm = b"".join(
            self._session_pcm
        )


        duration = (
            len(pcm)
            / 2
            / config.RECORD_SAMPLE_RATE
        )


        print(
            f"{self.log_prefix} "
            f"session end, "
            f"pcm={len(pcm)} B, "
            f"~{duration:.1f}s "
            f"(declared {total_size} B)"
        )


        # ========================================================
        # PCM → WAV
        # ========================================================

        try:

            wav_bytes = pcm_to_wav(
                pcm
            )

        except Exception as e:

            # P0-A 出口 3：WAV 处理失败
            print(
                f"{self.log_prefix} "
                f"[wav] pcm_to_wav failed: {e!r}"
            )

            self._clear_session()

            self._safe_empty_play(
                "wav-failed"
            )

            print(
                f"{self.log_prefix} "
                f"round took "
                f"{time.time() - t0:.1f}s"
            )

            return


        # ========================================================
        # 会话控制层 (P1 + P2)
        #
        # ASR → CommandRouter.classify() → 事件处理
        #
        # ┌─────────────────────────────────────────────────────┐
        # │ SLEEPING 状态：                                    │
        # │   WAKE_WORD → 激活，回复确认语（不经过 LLM）        │
        # │   INTERRUPT → 丢弃（不经过 LLM）                   │
        # │   USER_TEXT → 丢弃（不经过 LLM）                   │
        # │                                                    │
        # │ ACTIVE 状态：                                      │
        # │   WAKE_WORD → 回复确认语（不经过 LLM）              │
        # │   INTERRUPT → 不调用 LLM，不发 TTS                  │
        # │   USER_TEXT → 交给 LLM Router → TTS                 │
        # └─────────────────────────────────────────────────────┘
        #
        # 本层不依赖任何 LLM。
        # 切换 LLM Provider 不影响此逻辑。
        # ========================================================

        reply_wav = None

        # --------------------------------------------------------
        # ASR（Whisper，不依赖 LLM）
        # --------------------------------------------------------

        try:

            user_text = transcribe(wav_bytes)

        except Exception as e:

            # P0-A 出口 4：ASR 失败
            print(
                f"{self.log_prefix} "
                f"[asr] transcribe failed: {e!r}"
            )

            self._clear_session()

            self._safe_empty_play(
                "asr-failed"
            )

            print(
                f"{self.log_prefix} "
                f"round took "
                f"{time.time() - t0:.1f}s"
            )

            return

        if user_text:
            print(
                f"{self.log_prefix} "
                f"[user] {user_text}"
            )

        # --------------------------------------------------------
        # CommandRouter 分类（不依赖 LLM）
        #
        # 使用 classify_with_details() 拿到 CommandType 与
        # SERVO_COMMAND 对应的命令码。
        # --------------------------------------------------------

        try:

            cmd_result = (
                self._command_router
                .classify_with_details(
                    user_text
                )
            )

            cmd_type = cmd_result.cmd_type
            servo_code = cmd_result.servo_command

        except Exception as e:

            # P0-A 出口 5：分类失败
            print(
                f"{self.log_prefix} "
                f"[route] classify failed: {e!r}"
            )

            self._clear_session()

            self._safe_empty_play(
                "route-failed"
            )

            print(
                f"{self.log_prefix} "
                f"round took "
                f"{time.time() - t0:.1f}s"
            )

            return

        # --------------------------------------------------------
        # SLEEPING 状态
        # --------------------------------------------------------

        if not self._wake_activated:

            if cmd_type == CommandType.WAKE_WORD:
                print(
                    f"{self.log_prefix} "
                    f"[wake] activated by '{user_text}'"
                )
                self._wake_activated = True

                try:

                    reply_wav = synthesize(
                        config.WAKE_WORD_REPLY
                    )

                except Exception as e:

                    # P0-A 出口 6：TTS 失败（唤醒确认语）
                    print(
                        f"{self.log_prefix} "
                        f"[tts] synthesize failed: {e!r}"
                    )

                    reply_wav = None

                    reply_reason = "tts-failed"

            else:
                # INTERRUPT / USER_TEXT / SERVO_COMMAND / 空 ASR
                # 全部丢弃，不调用 LLM
                print(
                    f"{self.log_prefix} "
                    f"[wake] sleeping, "
                    f"cmd={cmd_type.value}, "
                    f"ignored"
                )

        # --------------------------------------------------------
        # ACTIVE 状态
        # --------------------------------------------------------

        else:

            if cmd_type == CommandType.INTERRUPT:
                # 打断词：不调用 LLM，不发 TTS
                #
                # ESP32 端的能量检测（INTERRUPT_RMS_THRESHOLD）
                # 已经在播放过程中停止了 TTS。
                # 这里收到的是打断后的新一轮录音，
                # ASR 识别出"停"等词，确认用户意图。
                #
                # 不发 TTS，让 ESP32 直接进入下一轮录音。
                print(
                    f"{self.log_prefix} "
                    f"[interrupt] '{user_text}', "
                    f"no TTS"
                )

            elif cmd_type == CommandType.SERVO_COMMAND:
                # 舵机命令：不经过 LLM，不发 TTS
                # 直接发送 SVCO 独立协议帧
                #
                # 状态机不变：仍在 ACTIVE。
                #
                # 重要：
                #   ESP32 在 RPTF 后进入 WAITING_FOR_PLAYBACK，
                #   必须通过 PLAY 解锁。因此发送 SVCO 后
                #   依然需要空 PLAY 解锁（下方 else 分支处理）。
                #   但 _send_empty_play 是"无 TTS 路径"，
                #   此处让 reply_wav 保持 None 触发该路径。
                print(
                    f"{self.log_prefix} "
                    f"[servo] '{user_text}' "
                    f"cmd=0x{servo_code:02X}"
                )
                if not self._send_servo_command(servo_code):
                    # SVCO 发送失败：仍发送 empty PLAY 解锁
                    pass

            elif cmd_type == CommandType.WAKE_WORD:
                # 已激活状态下再次说唤醒词
                # 回复确认语，不经过 LLM
                print(
                    f"{self.log_prefix} "
                    f"[wake] re-activated by "
                    f"'{user_text}'"
                )

                try:

                    reply_wav = synthesize(
                        config.WAKE_WORD_REPLY
                    )

                except Exception as e:

                    # P0-A 出口 7：TTS 失败（再次唤醒确认语）
                    print(
                        f"{self.log_prefix} "
                        f"[tts] synthesize failed: {e!r}"
                    )

                    reply_wav = None

                    reply_reason = "tts-failed"

            else:
                # USER_TEXT → 交给 LLM Router
                #
                # pipeline_text() 内部：
                #   LLMRouter.chat(user_text) → synthesize(reply)
                #
                # 注意：
                #   ASR 已经在上面执行过一次（transcribe(wav_bytes)），
                #   这里使用 pipeline_text() 跳过第二次 ASR，
                #   实现"一次 ASR → CommandRouter → LLM Router"。
                #
                # LLM Router 可以切换：
                #   Ollama / SenseNova / Gemini / ...
                # 不影响唤醒/打断逻辑。
                try:

                    reply_wav = pipeline_text(
                        user_text,
                        llm_engine=self.llm_engine
                    )

                except Exception as e:

                    # P0-A 出口 8：LLM / TTS 管线失败
                    print(
                        f"{self.log_prefix} "
                        f"[llm] pipeline_text failed: {e!r}"
                    )

                    reply_wav = None

                    reply_reason = "llm-or-tts-failed"


        # ========================================================
        # 上行录音落盘
        #
        # 统一保存到 config.ESP32_RECORDING_DIR/<YYYY-MM-DD>/，
        # 文件名含时间戳与来源标记，并按 KEEP_DAYS 自动清理。
        #
        # 开关：config.ESP32_RECORDING_SAVE（默认开启）
        # 实现：pc/recording_store.py
        # ========================================================

        try:

            rec_path = recording_store.save_recording(
                wav_bytes,
                source="esp32",
                addr=getattr(self, "addr", None),
                extra={
                    "duration_s": round(duration, 2),
                    "pcm_bytes": len(pcm),
                    "declared_bytes": total_size,
                    "asr_text": user_text or "",
                },
            )

            if rec_path:

                print(
                    f"{self.log_prefix} "
                    f"recording saved: {rec_path}"
                )

            # 兼容旧调试开关：默认关闭，设为 DEBUG_WAV_SAVE=1 才写 cwd
            if getattr(config, "DEBUG_WAV_SAVE", False):

                with open(
                    f"debug_{int(time.time())}.wav",
                    "wb"
                ) as f:

                    f.write(
                        wav_bytes
                    )

        except Exception as e:

            print(
                f"{self.log_prefix} "
                f"recording save failed: {e}"
            )


        # ========================================================
        # 发送回复
        # ========================================================

        if reply_wav:

            if not self._send_reply(
                reply_wav
            ):

                # P0-A 出口 9：PLAY 发送失败。
                #
                # - PLAY 头已发出（半截 PLAY）→ _safe_empty_play 拒绝补发
                # - 一个字节都没发出（如 WAV 解析失败）→ 仍解锁 ESP32
                print(
                    f"{self.log_prefix} "
                    f"[play] reply PLAY failed, "
                    f"unlock ESP32 if nothing was sent"
                )

                self._safe_empty_play(
                    "play-send-failed"
                )

        else:

            # ====================================================
            # 无 TTS 回复（睡眠态丢弃 / 打断词 / ASR 空）
            #
            # 关键：
            #
            # ESP32 在发送 RPTF 后进入 WAITING_FOR_PLAYBACK
            # 状态，只有收到 PLAY 才会调用 notifyPlaybackDone()
            # 解锁，进入下一轮录音。
            #
            # 因此这里必须发送一个零长度 PLAY：
            #
            #     PLAY | u32 size = 0
            #
            # ESP32 的 playPCM(0) 不播放任何内容，
            # 直接完成并解锁状态机。
            # ====================================================

            print(
                f"{self.log_prefix} "
                f"no TTS reply, send empty PLAY "
                f"to unlock ESP32"
            )

            self._safe_empty_play(
                reply_reason
            )


        # ========================================================
        # 清理当前录音
        #
        # 注意：
        #
        # 不关闭 TCP。
        #
        # 下一次 RECM 会重新建立 _session_pcm。
        # ========================================================

        self._session_pcm = None

        self._session_bytes = 0

        self._session_t0 = None


        print(
            f"{self.log_prefix} "
            f"round took "
            f"{time.time() - t0:.1f}s"
        )


        print(
            f"{self.log_prefix} "
            f"ready for next recording"
        )


    # ========================================================
    # PC 侧主动推流
    #
    # MAX9814 不可用后的新主链路：
    #
    #   PC 输入（键盘 / PC 麦克风）
    #     ↓
    #   LLM
    #     ↓
    #   TTS（edge-tts → WAV）
    #     ↓
    #   PLAY + chunks + ACK
    #     ↓
    #   ESP32 I2S 播放
    #
    # 与 run() 线程互斥步骤：
    #
    #   1. 置 _speaking，禁止 run() 进入读取
    #   2. 置 _recv_interrupt，把正在 recv 的 run() 叫出来
    #   3. 等 _reading 清零
    #   4. 清 _recv_interrupt，独占 socket 推流
    #   5. 清 _speaking，run() 恢复等待
    # ========================================================

    def speak_wav(self, wav_bytes):

        if not wav_bytes:

            print(
                f"{self.log_prefix} "
                f"speak_wav: empty audio"
            )

            return False


        with self._speak_lock:

            self._speaking.set()

            self._recv_interrupt.set()

            waited = 0.0

            while self._reading.is_set() and waited < 2.0:

                time.sleep(0.005)

                waited += 0.005


            if self._reading.is_set():

                print(
                    f"{self.log_prefix} "
                    f"speak_wav: reader did not yield "
                    f"({waited:.2f}s)"
                )


            self._recv_interrupt.clear()


            try:

                print(
                    f"{self.log_prefix} "
                    f"speak_wav: pushing "
                    f"{len(wav_bytes)} B wav"
                )

                return self._send_reply(
                    wav_bytes
                )


            finally:

                self._pending_pcm = b""

                self._speaking.clear()


    def speak_text(self, text, llm_engine=None):

        if not text:

            return False


        print(
            f"{self.log_prefix} [pc] {text}"
        )


        # 命令路由优先：唤醒词 / 打断词 / 舵机命令不经过 LLM

        if self.route_text_command(text):

            return True


        wav = pipeline_text(
            text,
            llm_engine=(
                llm_engine
                or self.llm_engine
            )
        )


        if not wav:

            print(
                f"{self.log_prefix} "
                f"speak_text: no reply generated"
            )

            return False


        return self.speak_wav(wav)


    def speak_audio(self, wav_bytes, llm_engine=None):
        """PC 麦克风 / 任意 WAV → ASR → LLM → TTS → 播放"""

        if not wav_bytes:

            return False


        from voice_pipeline import transcribe, pipeline_text

        user_text = transcribe(wav_bytes)

        if not user_text:

            print(
                f"{self.log_prefix} "
                f"speak_audio: ASR 无结果"
            )

            return False

        print(
            f"{self.log_prefix} [user] {user_text}"
        )

        # 命令路由优先：唤醒词 / 打断词 / 舵机命令不经过 LLM

        if self.route_text_command(user_text):

            return True

        out = pipeline_text(
            user_text,
            llm_engine=(
                llm_engine
                or self.llm_engine
            )
        )


        if not out:

            print(
                f"{self.log_prefix} "
                f"speak_audio: pipeline returned empty"
            )

            return False


        return self.speak_wav(out)


    # ========================================================
    # 下发 TTS
    # ========================================================

    def _send_reply(self, wav_bytes):

        if not self._send_play_header(
            wav_bytes
        ):

            return False


        if not self._send_play_chunks(
            wav_bytes
        ):

            return False


        print(
            f"{self.log_prefix} "
            f"PLAY completed, "
            f"TCP connection kept alive"
        )

        return True


    # ========================================================
    # PLAY header
    # ========================================================

    def _send_play_header(self, wav_bytes):

        try:

            import io as _io
            import soundfile as sf
            import numpy as np

            from scipy.signal import (
                resample_poly
            )

            from math import gcd


            # ====================================================
            # WAV
            # ====================================================

            audio, sr = sf.read(
                io.BytesIO(wav_bytes),
                always_2d=True
            )


            # ====================================================
            # Stereo → Mono
            # ====================================================

            if audio.shape[1] > 1:

                audio = np.mean(
                    audio,
                    axis=1
                )

            else:

                audio = audio[:, 0]


            # ====================================================
            # 重采样
            # ====================================================

            if (
                sr
                != config.RECORD_SAMPLE_RATE
            ):

                g = gcd(
                    int(sr),
                    config.RECORD_SAMPLE_RATE
                )


                audio = resample_poly(
                    audio,
                    config.RECORD_SAMPLE_RATE // g,
                    int(sr) // g
                )


            # ====================================================
            # float → PCM16
            # ====================================================

            audio = np.clip(
                audio,
                -1.0,
                1.0
            )


            pcm = (
                audio * 32767
            ).astype(
                np.int16
            ).tobytes()


        except Exception as e:

            print(
                f"{self.log_prefix} "
                f"prepare_reply_audio failed: {e}"
            )

            return False


        # ========================================================
        # PLAY header
        # ========================================================

        header = (
            PROTOCOL_PLAY
            + struct.pack(
                "<I",
                len(pcm)
            )
        )


        # P0-B：一旦开始发送 PLAY 头，即视为"已开始 PLAY"。
        # 后续任何发送失败都不得再补发空 PLAY。
        self._play_started = True

        try:

            self.sock.sendall(
                header
            )


            self._pending_pcm = pcm


            print(
                f"{self.log_prefix} "
                f"PLAY header sent, "
                f"pcm={len(pcm)} B"
            )


            return True


        except (
            BrokenPipeError,
            ConnectionResetError
        ) as e:

            print(
                f"{self.log_prefix} "
                f"send PLAY failed: {e}"
            )

            self.stop_event.set()

            return False


        except OSError as e:

            print(
                f"{self.log_prefix} "
                f"send PLAY socket error: {e}"
            )

            self.stop_event.set()

            return False


    # ========================================================
    # 零长度 PLAY
    #
    # 当没有 TTS 回复时（睡眠态丢弃 / 打断词 / ASR 空），
    # 发送 PLAY | u32 size = 0 解锁 ESP32 的
    # WAITING_FOR_PLAYBACK 状态。
    #
    # ESP32 的 playPCM(0) 不播放任何内容，
    # 直接完成并调用 notifyPlaybackDone()。
    # ========================================================

    # ========================================================
    # SVCO - 舵机控制命令
    #
    # 帧格式：
    #   SVCO | u8 command | i16 parameter (little-endian)
    #
    # parameter 当前一律传 0（第一版未使用）。
    #
    # 注意：
    #   发送 SVCO 不解锁 ESP32 的 WAITING_FOR_PLAYBACK
    #   状态；解锁必须由 _send_empty_play 完成。
    #   调用方在 SVCO 之后仍然会走 empty-PLAY 路径。
    # ========================================================

    def _send_servo_command(self, command: int) -> bool:

        try:

            frame = (
                config.PROTOCOL_SERVO
                + struct.pack(
                    "<Bh",
                    command,
                    0
                )
            )

            self.sock.sendall(
                frame
            )

            print(
                f"{self.log_prefix} "
                f"SVCO sent cmd=0x{command:02X}"
            )

            return True

        except (
            BrokenPipeError,
            ConnectionResetError
        ) as e:

            print(
                f"{self.log_prefix} "
                f"send SVCO failed: {e}"
            )

            self.stop_event.set()

            return False

        except OSError as e:

            print(
                f"{self.log_prefix} "
                f"send SVCO socket error: {e}"
            )

            self.stop_event.set()

            return False


    # ========================================================
    # 零长度 PLAY
    #
    # 当没有 TTS 回复时（睡眠态丢弃 / 打断词 / ASR 空 /
    # 舵机命令），发送 PLAY | u32 size = 0 解锁 ESP32 的
    # WAITING_FOR_PLAYBACK 状态。
    #
    # ESP32 的 playPCM(0) 不播放任何内容，
    # 直接完成并调用 notifyPlaybackDone()。
    # ========================================================

    # ========================================================
    # PC 文本命令路由（与 ASR 路径共用同一状态机）
    #
    # 返回 True：命令已在内部处理完毕（唤醒词 / 打断词 /
    #            舵机命令），调用方不得再走 LLM。
    # 返回 False：普通对话文本，调用方按常规 LLM → TTS 处理。
    # ========================================================

    def route_text_command(self, user_text: str) -> bool:

        cmd_result = self._command_router.classify_with_details(
            user_text
        )
        cmd_type = cmd_result.cmd_type
        servo_code = cmd_result.servo_command

        # ---------------- SLEEPING ----------------

        if not self._wake_activated:

            if cmd_type == CommandType.WAKE_WORD:
                print(
                    f"{self.log_prefix} "
                    f"[wake] activated by '{user_text}' (pc)"
                )
                self._wake_activated = True
                wav = synthesize(config.WAKE_WORD_REPLY)
                if wav:
                    self.speak_wav(wav)
                return True

            print(
                f"{self.log_prefix} "
                f"[wake] sleeping, cmd={cmd_type.value}, ignored (pc)"
            )
            return True

        # ---------------- ACTIVE ----------------

        if cmd_type == CommandType.INTERRUPT:
            print(
                f"{self.log_prefix} "
                f"[interrupt] '{user_text}' (pc), no TTS"
            )
            self._send_empty_play()
            return True

        if cmd_type == CommandType.SERVO_COMMAND:
            print(
                f"{self.log_prefix} "
                f"[servo] '{user_text}' (pc) "
                f"cmd=0x{servo_code:02X}"
            )
            self._send_servo_command(servo_code)
            self._send_empty_play()
            return True

        if cmd_type == CommandType.WAKE_WORD:
            print(
                f"{self.log_prefix} "
                f"[wake] re-activated by '{user_text}' (pc)"
            )
            wav = synthesize(config.WAKE_WORD_REPLY)
            if wav:
                self.speak_wav(wav)
            return True

        return False


    # ========================================================
    # P0-D 空 PLAY 安全发送
    #
    # 约束：
    #   - 只负责"当前连接 + 当前回合"的一次空 PLAY
    #   - 已开始发送 PLAY（半截 PLAY）时拒绝发送
    #   - 本回合已发送过则拒绝重复发送
    #   - 连接即将关闭（stop_event 置位）时拒绝发送
    #   - 发送失败只记录错误并返回 False，不假装成功
    # ========================================================

    def _safe_empty_play(self, reason):

        if self._play_started:

            print(
                f"{self.log_prefix} "
                f"[play] empty PLAY refused: "
                f"PLAY already started "
                f"(reason={reason}), "
                f"close connection and wait for reconnect"
            )

            return False

        if self._empty_play_sent:

            print(
                f"{self.log_prefix} "
                f"[play] empty PLAY skipped: "
                f"already sent this round "
                f"(reason={reason})"
            )

            return False

        if self.stop_event.is_set():

            print(
                f"{self.log_prefix} "
                f"[play] empty PLAY skipped: "
                f"connection closing "
                f"(reason={reason})"
            )

            return False

        # 先置位：任何后续异常路径都不可能重复发送
        self._empty_play_sent = True

        ok = self._send_empty_play()

        if ok:

            print(
                f"{self.log_prefix} "
                f"[play] empty PLAY ok "
                f"(reason={reason})"
            )

        else:

            print(
                f"{self.log_prefix} "
                f"[play] empty PLAY FAILED "
                f"(reason={reason})"
            )

        return ok


    def _clear_session(self):

        self._session_pcm = None

        self._session_bytes = 0

        self._session_t0 = None


    def _send_empty_play(self):

        try:

            header = (
                PROTOCOL_PLAY
                + struct.pack(
                    "<I",
                    0
                )
            )

            self.sock.sendall(
                header
            )

            print(
                f"{self.log_prefix} "
                f"empty PLAY sent "
                f"(unlock ESP32)"
            )

            return True

        except (
            BrokenPipeError,
            ConnectionResetError
        ) as e:

            print(
                f"{self.log_prefix} "
                f"send empty PLAY failed: {e}"
            )

            self.stop_event.set()

            return False

        except OSError as e:

            print(
                f"{self.log_prefix} "
                f"send empty PLAY socket error: {e}"
            )

            self.stop_event.set()

            return False


    # ========================================================
    # PLAY chunks + ACK
    # ========================================================

    def _send_play_chunks(
        self,
        wav_bytes
    ):

        pcm = getattr(
            self,
            "_pending_pcm",
            b""
        )


        if not pcm:

            return False


        sent = 0


        while sent < len(pcm):

            end = min(
                sent + CHUNK_SIZE,
                len(pcm)
            )


            chunk = pcm[
                sent:end
            ]


            # ====================================================
            # 发送 PCM
            # ====================================================

            try:

                self.sock.sendall(
                    chunk
                )


            except (
                BrokenPipeError,
                ConnectionResetError
            ) as e:

                print(
                    f"{self.log_prefix} "
                    f"send chunk failed: {e}"
                )

                self.stop_event.set()

                return False


            except OSError as e:

                print(
                    f"{self.log_prefix} "
                    f"send chunk socket error: {e}"
                )

                self.stop_event.set()

                return False


            # ====================================================
            # 等待 ESP32 ACK
            # ====================================================

            ack = self._recv_exact(
                len(PROTOCOL_ACK)
            )


            if ack is None:

                print(
                    f"{self.log_prefix} "
                    f"ACK receive failed"
                )

                self.stop_event.set()

                return False


            if ack != PROTOCOL_ACK:

                print(
                    f"{self.log_prefix} "
                    f"ACK mismatch: {ack!r}"
                )

                self.stop_event.set()

                return False


            sent = end


        # ========================================================
        # 清理
        # ========================================================

        self._pending_pcm = b""


        return True


# ============================================================
# AudioServer
# ============================================================

class AudioServer:
    """
    TCP listener。

    一个 ESP32 对应一个 ClientSession。

    ClientSession 使用长连接。
    """

    def __init__(
        self,
        host="0.0.0.0",
        port=8888,
        llm_engine=None
    ):

        self.host = host

        self.port = int(port)

        self.llm_engine = llm_engine

        self.stop_event = threading.Event()

        self._sessions = set()

        self._lock = threading.Lock()


    # ========================================================
    # start
    # ========================================================

    def start(self):

        self._server = socket.socket(
            socket.AF_INET,
            socket.SOCK_STREAM
        )


        self._server.setsockopt(
            socket.SOL_SOCKET,
            socket.SO_REUSEADDR,
            1
        )


        self._server.bind(
            (
                self.host,
                self.port
            )
        )


        self._server.listen(
            config.SERVER_MAX_CLIENTS
        )


        # ====================================================
        # accept timeout
        #
        # 这里只用于让 server.stop()
        # 可以定期检查。
        #
        # 与客户端 TCP timeout 无关。
        # ====================================================

        self._server.settimeout(
            0.5
        )


        print(
            f"[server] listening on "
            f"{self.host}:{self.port} "
            f"(engine="
            f"{self.llm_engine or config.DEFAULT_LLM_ENGINE}"
            f")"
        )


        return self


    # ========================================================
    # serve_forever
    # ========================================================

    def serve_forever(self):

        try:

            while not self.stop_event.is_set():

                try:

                    sock, addr = (
                        self._server.accept()
                    )


                except socket.timeout:

                    continue


                except OSError:

                    break


                # =================================================
                # TCP_NODELAY
                # =================================================

                sock.setsockopt(
                    socket.IPPROTO_TCP,
                    socket.TCP_NODELAY,
                    1
                )


                # =================================================
                # 重要：
                #
                # 保留 timeout。
                #
                # timeout 不再被解释成断开。
                #
                # _recv_exact() 会在 timeout 后继续等待。
                # =================================================

                sock.settimeout(
                    SOCK_POLL_TIMEOUT
                )


                print(
                    f"[server] accepted "
                    f"{addr[0]}:{addr[1]}"
                )


                sess = ClientSession(
                    sock,
                    addr,
                    self.llm_engine
                )


                sess.start()


                with self._lock:

                    self._sessions.add(
                        sess
                    )


        except KeyboardInterrupt:

            print(
                "[server] stopping..."
            )


        finally:

            self.stop()


    # ========================================================
    # PC 侧主动对话入口
    # ========================================================

    def get_active_session(self):
        """返回第一个仍存活的 ClientSession；没有则 None"""

        with self._lock:

            for sess in list(
                self._sessions
            ):

                if (
                    sess.is_alive()
                    and not sess.stop_event.is_set()
                ):

                    return sess


        return None


    def speak_text(self, text, llm_engine=None):
        """PC 文本 → LLM → TTS → ESP32 播放"""

        sess = self.get_active_session()

        if sess is None:

            print(
                "[server] speak_text: "
                "no ESP32 client connected"
            )

            return False


        return sess.speak_text(
            text,
            llm_engine=llm_engine
        )


    def speak_audio(self, wav_bytes, llm_engine=None):
        """PC WAV → ASR → LLM → TTS → ESP32 播放"""

        sess = self.get_active_session()

        if sess is None:

            print(
                "[server] speak_audio: "
                "no ESP32 client connected"
            )

            return False


        return sess.speak_audio(
            wav_bytes,
            llm_engine=llm_engine
        )


    # ========================================================
    # stop
    # ========================================================

    def stop(self):

        self.stop_event.set()


        with self._lock:

            for s in list(
                self._sessions
            ):

                s.stop_event.set()


                try:

                    s.sock.shutdown(
                        socket.SHUT_RDWR
                    )

                except Exception:
                    pass


                try:

                    s.sock.close()

                except Exception:
                    pass


            self._sessions.clear()


        try:

            self._server.close()

        except Exception:
            pass


# ============================================================
# CLI
# ============================================================

def main():

    parser = argparse.ArgumentParser(
        description=(
            "ESP32 Voice AI - "
            "Wi-Fi Server"
        )
    )


    parser.add_argument(
        "--host",
        default=config.WIFI_HOST_BIND
    )


    parser.add_argument(
        "--port",
        type=int,
        default=config.WIFI_TCP_PORT
    )


    parser.add_argument(
        "--engine",
        default=None,
        help=(
            "LLM engine: "
            "sensenova / ollama / gemini"
        )
    )


    args = parser.parse_args()


    server = AudioServer(
        host=args.host,
        port=args.port,
        llm_engine=args.engine
    )


    server.start()


    print(
        "[server] waiting for ESP32 clients..."
    )


    print(
        f"[server] current llm engine: "
        f"{server.llm_engine}"
    )


    # ========================================================
    # PC 侧主动对话控制台
    # ========================================================

    try:

        from pc_chat import start_pc_chat_console

        start_pc_chat_console(
            server,
            llm_engine=args.engine
        )


    except ImportError as e:

        print(
            f"[server] pc_chat console disabled: {e}"
        )


    server.serve_forever()


# ============================================================
# main
# ============================================================

if __name__ == "__main__":
    main()

