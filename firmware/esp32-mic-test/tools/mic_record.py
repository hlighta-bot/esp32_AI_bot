#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
MAX9814 收音测试录音脚本
------------------------------------------------------------
用法:
    python3 tools/mic_record.py                 # 默认 /dev/ttyACM0
    python3 tools/mic_record.py -p /dev/ttyUSB0
    python3 tools/mic_record.py --speak 10 -o ~/mic.wav

流程:
    倒数准备 -> 安静1.5s(录底噪) -> 说话8s -> 停1s -> 存WAV
    全程有倒计时/大字提示/实时电平条，说与停一目了然。
"""

import argparse
import math
import os
import sys
import time
import wave

try:
    import serial
except ImportError:
    print("缺少 pyserial，请先执行: pip install pyserial")
    sys.exit(1)

BAUD = 460800
RATE = 12000          # 默认值，实际以固件握手行 rate= 及实测样本率为准
HDR0, HDR1 = 0xAA, 0x55


def read_handshake(ser, timeout=1.5):
    """读固件启动行，取实际采样率；错过则返回 None"""
    import re
    buf = bytearray()
    end = time.time() + timeout
    while time.time() < end:
        chunk = ser.read(ser.in_waiting or 1)
        if chunk:
            buf.extend(chunk)
        if b"rate=" in buf:
            break
    m = re.search(rb"rate=\s*(\d+)", bytes(buf))
    if m:
        try:
            return int(m.group(1))
        except ValueError:
            return None
    return None


def pick_port(user_port):
    if user_port:
        return user_port
    for p in ("/dev/ttyACM0", "/dev/ttyUSB0", "/dev/ttyACM1", "/dev/ttyUSB1"):
        if os.path.exists(p):
            return p
    return None


def default_out():
    # 优先存到 Windows 桌面，方便直接双击试听
    for d in ("/mnt/c/Users/HQB/Desktop", os.path.expanduser("~/Desktop"), "."):
        if os.path.isdir(d):
            return os.path.join(d, time.strftime("mic_test_%Y%m%d_%H%M%S.wav"))
    return time.strftime("mic_test_%Y%m%d_%H%M%S.wav")


class StreamReader:
    """从串口二进制流中解析 AA55 帧，产出 12bit 样本"""

    def __init__(self, ser):
        self.ser = ser
        self.buf = bytearray()

    def read_samples(self, timeout=0.03):
        # 持续读满整个时间窗，保证读取占空比接近 100%，避免丢帧
        end = time.time() + timeout
        while time.time() < end:
            n = self.ser.in_waiting
            chunk = self.ser.read(n if n else 1)
            if chunk:
                self.buf.extend(chunk)
        out = []
        while True:
            i = self.buf.find(b"\xaa\x55")
            if i < 0:
                # 保留尾部 1 字节，防止半个包头被丢
                if len(self.buf) > 1:
                    del self.buf[:-1]
                break
            if i > 0:
                del self.buf[:i]
            if len(self.buf) < 4:
                break
            n = self.buf[2] | (self.buf[3] << 8)
            need = 4 + n * 2
            if n == 0 or n > 2048:
                del self.buf[:2]
                continue
            if len(self.buf) < need:
                break
            payload = self.buf[4:need]
            del self.buf[:need]
            out.extend(payload[j] | (payload[j + 1] << 8)
                       for j in range(0, n * 2, 2))
        return out


def bar(level, width=24):
    """level: 0..1 -> 电平条"""
    blocks = " ▁▂▃▄▅▆▇█"
    idx = int(max(0.0, min(1.0, level)) * (len(blocks) - 1))
    return blocks[idx] * 3


def meter(rms, peak, width=20):
    frac = min(1.0, rms / 600.0)
    filled = int(frac * width)
    return "[" + "#" * filled + "." * (width - filled) + "]"


def clear_line():
    sys.stdout.write("\r" + " " * 78 + "\r")
    sys.stdout.flush()


def say(msg):
    clear_line()
    print(msg, flush=True)


def write_wav(path, samples, dc, gain, hp=True, rate=None):
    """去直流 + 可选高通 + 增益 -> int16 WAV"""
    if not samples:
        return 0.0
    rate = rate or RATE
    x = [s - dc for s in samples]

    if hp:
        # 一阶高通 80Hz，去掉低频隆隆声/直流漂移
        rc = 1.0 / (2 * math.pi * 80.0)
        dt = 1.0 / rate
        a = rc / (rc + dt)
        y = [0.0] * len(x)
        prev_x = x[0]
        prev_y = 0.0
        for i, v in enumerate(x):
            prev_y = a * (prev_y + v - prev_x)
            prev_x = v
            y[i] = prev_y
        x = y

    frames = bytearray()
    for v in x:
        s = int(v * gain)
        s = 32767 if s > 32767 else (-32768 if s < -32768 else s)
        frames += int(s).to_bytes(2, "little", signed=True)

    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(int(round(rate)))
        w.writeframes(bytes(frames))
    return gain


def stats(samples, dc):
    dev = [abs(s - dc) for s in samples]
    if not dev:
        return {}
    rms = math.sqrt(sum(d * d for d in dev) / len(dev))
    return {
        "rms": rms,
        "peak": max(dev),
        "clip_lo": sum(1 for s in samples if s <= 2),
        "clip_hi": sum(1 for s in samples if s >= 4093),
        "n": len(samples),
    }


def main():
    global RATE
    ap = argparse.ArgumentParser()
    ap.add_argument("-p", "--port", default=None)
    ap.add_argument("-o", "--out", default=None)
    ap.add_argument("--speak", type=float, default=8.0, help="说话时长(秒)")
    ap.add_argument("--noise", type=float, default=1.5, help="前置底噪时长(秒)")
    ap.add_argument("--tail", type=float, default=1.0, help="尾部静音时长(秒)")
    ap.add_argument("--lead", type=float, default=3.0, help="倒数准备时长(秒)")
    args = ap.parse_args()

    port = pick_port(args.port)
    if not port:
        print("未找到串口设备，请用 -p 指定，例如 -p /dev/ttyACM0")
        return 1

    out_path = os.path.abspath(os.path.expanduser(args.out or default_out()))

    print("=" * 62)
    print("  MAX9814 收音测试录音   (GPIO5 / 12bit)")
    print("=" * 62)
    print(f"  串口: {port} @ {BAUD}")
    print(f"  输出: {out_path}")
    print("-" * 62)
    print(f"  流程: 倒数{args.lead:.0f}s -> 安静{args.noise:.1f}s -> "
          f"说话{args.speak:.0f}s -> 停{args.tail:.1f}s")
    print("=" * 62)

    try:
        ser = serial.Serial(port, BAUD, timeout=0.005)
    except Exception as e:
        print(f"打开串口失败: {e}")
        return 1

    try:
        ser.dtr = False
        ser.rts = False
    except Exception:
        pass
    time.sleep(0.2)

    hw_rate = read_handshake(ser)
    if hw_rate:
        RATE = hw_rate
    print(f"  采样率: 固件标称 {RATE} Hz")
    ser.reset_input_buffer()
    reader = StreamReader(ser)

    # 预热：丢掉前 0.4s，让 DMA 与波特率稳定
    t_end = time.time() + 0.4
    while time.time() < t_end:
        reader.read_samples(0.03)
    ser.reset_input_buffer()

    input("  准备就绪，按 回车 开始录音 ...")
    print()

    # ---------------- 倒数 ----------------
    t0 = time.time()
    while True:
        left = args.lead - (time.time() - t0)
        if left <= 0:
            break
        clear_line()
        sys.stdout.write(f"\r  准备中 ... {left:0.1f}s   ")
        sys.stdout.flush()
        reader.read_samples(0.03)
        time.sleep(0.02)

    # ---------------- 正式采集 ----------------
    total = args.noise + args.speak + args.tail
    rec = []
    peak_win = []
    t_start = time.time()
    stage = None
    dc_est = 0.0

    while True:
        el = time.time() - t_start
        if el >= total:
            break

        samples = reader.read_samples(0.03)
        if samples:
            rec.extend(samples)
            peak_win.extend(samples)
            if len(peak_win) > 800:
                del peak_win[:len(peak_win) - 800]

        # 阶段判定
        if el < args.noise:
            new_stage = "noise"
        elif el < args.noise + args.speak:
            new_stage = "speak"
        else:
            new_stage = "tail"

        if new_stage != stage:
            stage = new_stage
            say("")
            if stage == "noise":
                print("=" * 62)
                print("   >>> 请保持安静，录底噪 <<<")
                print("=" * 62, flush=True)
            elif stage == "speak":
                print("=" * 62)
                print("   >>> 现在开始说话！ 正常语速，约 30cm 距离 <<<")
                print("=" * 62, flush=True)
                sys.stdout.write("\a")
                sys.stdout.flush()
            else:
                print("=" * 62)
                print("   >>> 停！ 停止说话，保持安静 <<<")
                print("=" * 62, flush=True)
                sys.stdout.write("\a")
                sys.stdout.flush()

        # 实时电平
        if peak_win:
            w = peak_win[-400:]
            m = sum(w) / len(w)
            r = math.sqrt(sum((s - m) ** 2 for s in w) / len(w))
            if stage == "noise":
                left = args.noise - el
                tag = f"底噪 剩余{left:4.1f}s"
            elif stage == "speak":
                left = args.noise + args.speak - el
                tag = f"说话中 {left:4.1f}s"
            else:
                left = total - el
                tag = f"静音 剩余{left:4.1f}s"
            clear_line()
            sys.stdout.write(f"\r  {tag} {meter(r, max(w))} {r:5.0f} ")
            sys.stdout.flush()

    say("")
    print()
    print("采集完成，正在处理 ...")

    # ---------------- 后处理 ----------------
    if len(rec) < RATE * 0.3:
        print(f"警告: 只收到 {len(rec)} 个样本，串口可能没数据。")
        print("请确认固件已烧录为 MICSTREAM 版本，且没有其它程序占用串口。")
        ser.close()
        return 1

    actual_rate = len(rec) / total
    n_noise = int(len(rec) * (args.noise / total))
    noise_seg = rec[:max(1, n_noise)]
    dc = sum(noise_seg) / len(noise_seg)

    # 增益：按说话段峰值适配，上限 60
    s0 = noise_seg
    s1 = rec[n_noise:]
    st_all = stats(s1 if s1 else rec, dc)
    gain = 40.0
    if st_all["peak"] > 1:
        gain = min(60.0, 30000.0 / st_all["peak"])
    gain = max(4.0, gain)

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    write_wav(out_path, rec, dc, gain, hp=True, rate=actual_rate)

    st_n = stats(noise_seg, dc)
    s2 = rec[n_noise:]
    st_s = stats(s2, dc)

    print()
    print("=" * 62)
    print("  结果")
    print("=" * 62)
    print(f"  实际采样率 : {actual_rate:0.0f} Hz  (目标 {RATE})")
    print(f"  样本数     : {len(rec)}  ({len(rec)/max(actual_rate,1):0.2f}s)")
    print(f"  直流偏置   : {dc:0.0f} LSB  ≈ {dc*3.6/4095:0.2f} V")
    print(f"  底噪 RMS   : {st_n['rms']:0.1f} LSB")
    print(f"  说话 RMS   : {st_s['rms']:0.1f} LSB   峰值 {st_s['peak']:0.0f} LSB")
    print(f"  撞底次数   : {st_s['clip_lo']}   撞顶次数: {st_s['clip_hi']}")
    if st_s["n"]:
        pct = 100.0 * (st_s["clip_lo"] + st_s["clip_hi"]) / st_s["n"]
        print(f"  削波占比   : {pct:0.3f}%")
    snr = 20 * math.log10(max(st_s["rms"], 1e-6) / max(st_n["rms"], 1e-6))
    print(f"  信噪比粗估 : {snr:0.1f} dB")
    if st_n["rms"] > 0:
        head = 20 * math.log10(max(st_n["rms"], 1e-6) / 1.0)
        print(f"  录音增益   : x{gain:0.1f}  (自动适配)")
    print("-" * 62)
    print(f"  已保存: {out_path}")
    win = None
    if out_path.startswith("/mnt/c/"):
        win = "C:\\" + out_path[7:].replace("/", "\\")
        print(f"  窗口路径: {win}")
    print("=" * 62)
    print("  直接双击该 wav 即可试听收音效果。")
    print("=" * 62)

    ser.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
