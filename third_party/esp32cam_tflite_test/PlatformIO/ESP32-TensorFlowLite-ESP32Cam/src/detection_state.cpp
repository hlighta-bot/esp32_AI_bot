// ============================================================
// detection_state.cpp
// 目的：实现 detection_state::update / snapshot 的线程安全版本。
//
// 线程安全方式：
//   - 使用 FreeRTOS portMUX_TYPE 保护，跨 Core 安全。
//   - portMUX 是关中断/关任务调度级别的原语，适合"写入几个标量
//     字段"这种极短临界区（通常 < 1us）。
//   - Snapshot 结构体全部是标量字段，值拷贝安全。
//
// 输入：person_score / no_person_score / 时间戳 / 耗时
// 输出：线程安全的全局状态，可通过 snapshot() 读取
// ============================================================

#include "detection_state.h"

#include "freertos/FreeRTOS.h"

namespace detection_state {

static Snapshot     s_state;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

void update(uint8_t person_score,
            uint8_t no_person_score,
            int64_t t_us,
            int32_t dur_us) {
  portENTER_CRITICAL(&s_lock);
  s_state.person_score       = person_score;
  s_state.no_person_score    = no_person_score;
  s_state.is_person          = (person_score > no_person_score);
  s_state.frame_index       += 1;
  s_state.last_invoke_us     = t_us;
  s_state.invoke_duration_us = dur_us;
  portEXIT_CRITICAL(&s_lock);
}

Snapshot snapshot() {
  Snapshot out;
  portENTER_CRITICAL(&s_lock);
  out = s_state;  // 值拷贝，全部字段都是标量
  portEXIT_CRITICAL(&s_lock);
  return out;
}

}  // namespace detection_state
