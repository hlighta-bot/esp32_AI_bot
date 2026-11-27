// ============================================================
// [OP-4D.4B.4] host 仿真专用 Arduino.h 最小替身
//
// 目的：让 **正式源码** firmware/esp32/src/audio/mic_adc.cpp
//       在不含 ESP-IDF 的 Linux host 上原样编译，
//       由 harness 驱动真实 updateInputRate() 控制流。
// 约束：本替身只提供符号，不改变任何被验证逻辑。
// ============================================================
#ifndef HOST_STUB_ARDUINO_H
#define HOST_STUB_ARDUINO_H

#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <cstring>

// ---- 时间基准：由 harness 提供的虚拟时钟 ----
extern uint32_t g_host_now_us;
extern uint32_t g_host_now_ms;

inline uint32_t micros() { return g_host_now_us; }
inline uint32_t millis() { return g_host_now_ms; }

// ---- Serial 替身：默认静默，可开关 ----
struct HostSerialStub {
    bool echo = false;
    int printf(const char *fmt, ...);
    int println(const char *s);
    int print(const char *s);
};

extern HostSerialStub Serial;

#endif  // HOST_STUB_ARDUINO_H
