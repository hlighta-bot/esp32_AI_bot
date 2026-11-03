// ============================================================
// detection_state.h
// 目的：线程安全的 TFLite 人体检测结果共享状态。
//
// 背景：
//   - loop() 在 Core 1 上运行，每次 Invoke() 后更新最新检测结果。
//   - HTTP Server 的 /status handler 跑在独立 httpd task 上，
//     需要读取最新的检测结果快照。
//   - ESP32 是双核，跨核读写不能用普通字段，需 portMUX 保护。
//
// 使用方式：
//   loop() 侧：detection_state::update(...)
//   HTTP 侧：  auto snap = detection_state::snapshot();
//
// 依赖：FreeRTOS portMUX（ESP-IDF 自带）
// ============================================================

#ifndef DETECTION_STATE_H
#define DETECTION_STATE_H

#include <cstdint>

namespace detection_state {

// 检测结果快照，全部字段均为标量，可一次性值拷贝
struct Snapshot {
  uint8_t  person_score       = 0;   // UINT8 raw score（person）
  uint8_t  no_person_score    = 0;   // UINT8 raw score（notperson）
  bool     is_person          = false; // (person_score > no_person_score)
  uint32_t frame_index        = 0;   // 累计推理次数
  int64_t  last_invoke_us     = 0;   // 最近一次 Invoke() 结束时间戳 (us)
  int32_t  invoke_duration_us = 0;   // 最近一次 Invoke() 耗时 (us)
};

// 由 loop() 在 Invoke() 成功后调用
// t_us   : 建议传入 esp_timer_get_time()（Invoke 结束时）
// dur_us : Invoke() 的耗时 (us)
void update(uint8_t person_score,
            uint8_t no_person_score,
            int64_t  t_us,
            int32_t  dur_us);

// 由 HTTP handler 或其他任务调用，返回线程安全快照
Snapshot snapshot();

}  // namespace detection_state

#endif  // DETECTION_STATE_H
