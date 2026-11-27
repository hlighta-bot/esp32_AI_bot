"""
pc_chat.py - PC 端主动对话控制台
================================

改造背景：

    MAX9814 模拟麦克风输入判定不可靠，
    上行采集链路暂时搁置。

    主链路改为：

        PC 键盘输入 / PC 麦克风
              ↓
            LLM (llm.py)
              ↓
            TTS (tts.py, edge-tts)
              ↓
            PLAY + chunks + ACK
              ↓
          ESP32 I2S 播放

启动：

    python wifi_server.py

然后在同一个终端直接输入文字回车即可。

指令：

    /voice [秒]   用 PC 麦克风录一段（默认 5 秒）→ ASR → LLM → TTS → 播放
    /secs N       修改默认录音秒数
    /dev          列出 PC 录音设备
    /h            帮助
    /q            关闭控制台（服务器继续运行）

环境变量：

    PC_CHAT_CONSOLE=0   关闭控制台（只用 ESP32 上行链路时）
"""

import os
import sys
import threading


PROMPT = "[pc] "


HELP_TEXT = """
============================================================
PC 端输入对话
============================================================

  直接输入文字 + 回车
        文本 → LLM → TTS → ESP32 播放

  /voice [秒]   PC 麦克风录音（默认 5 秒）
               录音 → ASR → LLM → TTS → ESP32 播放

  /secs N       修改 /voice 默认录音秒数

  /dev          列出 PC 录音设备（排查麦克风用）

  /h            显示本帮助

  /q            关闭控制台（服务器继续运行）

提示：
  必须先让 ESP32 连上本服务器（日志出现 accepted），
  否则只会在终端出文字，不会下发语音。
============================================================
"""


class PCChatConsole(threading.Thread):
    """标准输入 → LLM → TTS → ESP32 播放"""

    def __init__(self, server, llm_engine=None):

        super().__init__(daemon=True)

        self.server = server
        self.llm_engine = llm_engine

        self.record_seconds = 5.0

        self._llm = None
        self._recorder = None


    # --------------------------------------------------------
    # 延迟初始化
    # --------------------------------------------------------

    def _get_llm(self):

        if self._llm is None:

            from llm import LLMRouter

            self._llm = LLMRouter(
                engine=self.llm_engine
            )

        return self._llm


    def _get_recorder(self):

        if self._recorder is None:

            from mic import MicrophoneRecorder

            self._recorder = MicrophoneRecorder()

        return self._recorder


    # --------------------------------------------------------
    # 文本 → LLM → TTS → 播放
    # --------------------------------------------------------

    def _reply_and_speak(self, user_text):

        from voice_pipeline import synthesize

        print(f"[user] {user_text}")

        # ----------------------------------------------------
        # 命令路由优先：唤醒词 / 打断词 / 舵机命令不经过 LLM
        # ----------------------------------------------------
        try:

            sess0 = self.server.get_active_session()

            if (
                sess0 is not None
                and sess0.route_text_command(user_text)
            ):
                return True

        except Exception as e:

            print(f"[pc-chat] 命令路由失败: {e}")

        try:

            reply = self._get_llm().chat(
                user_text
            )

        except Exception as e:

            print(f"[pc-chat] LLM 失败: {e}")

            return False


        if not reply:

            print("[pc-chat] LLM 返回空内容")

            return False


        print(f"[bot] {reply}")


        wav = synthesize(reply)


        if not wav:

            print("[pc-chat] TTS 失败")

            return False


        sess = self.server.get_active_session()


        if sess is None:

            print(
                "[pc-chat] 当前没有 ESP32 连接，"
                "语音未下发"
            )

            return False


        return sess.speak_wav(wav)


    # --------------------------------------------------------
    # PC 麦克风 → ASR → LLM → TTS → 播放
    # --------------------------------------------------------

    def _voice_turn(self, seconds):

        from voice_pipeline import transcribe

        try:

            recorder = self._get_recorder()

            print(
                f"[pc-chat] 录音 {seconds:.1f}s ... "
                f"请说话"
            )

            wav = recorder.record(seconds)

        except Exception as e:

            print(f"[pc-chat] 录音失败: {e}")

            return False


        if not wav:

            print("[pc-chat] 录音为空")

            return False


        print("[pc-chat] 识别中 ...")

        text = transcribe(wav)


        if not text:

            print("[pc-chat] ASR 失败或没有识别到内容")

            return False


        return self._reply_and_speak(text)


    # --------------------------------------------------------
    # 辅助
    # --------------------------------------------------------

    def _list_devices(self):

        try:

            from mic import list_devices

            devs = list_devices()

        except Exception as e:

            print(f"[pc-chat] 无法枚举设备: {e}")

            return


        if not devs:

            print("[pc-chat] 没有可用录音设备")

            return


        print("[pc-chat] 可用录音设备：")

        for idx, name, ch, sr in devs:

            print(
                f"  [{idx}] {name} "
                f"in_ch={ch} sr={sr}"
            )


    # --------------------------------------------------------
    # 主循环
    # --------------------------------------------------------

    def run(self):

        print(HELP_TEXT)

        while True:

            try:

                line = input(PROMPT)

            except (EOFError, KeyboardInterrupt):

                print()

                break


            line = line.strip()


            if not line:

                continue


            # ---------------- 退出 ----------------

            if line in ("/q", "/quit", "/exit", "exit", "quit"):

                print(
                    "[pc-chat] 控制台已关闭，"
                    "服务器继续运行"
                )

                break


            # ---------------- 帮助 / 设备 ----------------

            if line in ("/h", "/help", "?"):

                print(HELP_TEXT)

                continue


            if line == "/dev":

                self._list_devices()

                continue


            # ---------------- 录音秒数 ----------------

            if line.startswith("/secs"):

                parts = line.split()

                if len(parts) < 2:

                    print(
                        f"[pc-chat] 当前录音秒数 "
                        f"{self.record_seconds:.1f}"
                    )

                    continue

                try:

                    self.record_seconds = max(
                        1.0,
                        float(parts[1])
                    )

                    print(
                        f"[pc-chat] 录音秒数设为 "
                        f"{self.record_seconds:.1f}"
                    )

                except ValueError:

                    print("[pc-chat] 秒数不合法")

                continue


            # ---------------- 语音输入 ----------------

            if line.startswith("/voice") or line == "/v":

                parts = line.split()

                seconds = self.record_seconds


                if len(parts) >= 2:

                    try:

                        seconds = max(
                            1.0,
                            float(parts[1])
                        )

                    except ValueError:

                        pass


                try:

                    self._voice_turn(seconds)

                except Exception as e:

                    print(f"[pc-chat] 语音轮次失败: {e}")

                continue


            # ---------------- 文本输入 ----------------

            try:

                self._reply_and_speak(line)

            except Exception as e:

                print(f"[pc-chat] 文本轮次失败: {e}")


        print("[pc-chat] console thread exit")


# ============================================================
# 启动入口
# ============================================================

def start_pc_chat_console(server, llm_engine=None):
    """由 wifi_server.main() 调用：挂上 PC 端输入控制台"""

    if os.environ.get(
        "PC_CHAT_CONSOLE",
        "1"
    ).lower() in ("0", "false", "no", "off"):

        print("[pc-chat] disabled by PC_CHAT_CONSOLE")

        return None


    if not sys.stdin or not sys.stdin.isatty():

        print(
            "[pc-chat] stdin 不是终端（后台运行），"
            "控制台未启用；"
            "如需输入请前台运行 python wifi_server.py"
        )

        return None


    console = PCChatConsole(
        server,
        llm_engine=llm_engine
    )

    console.start()

    return console
