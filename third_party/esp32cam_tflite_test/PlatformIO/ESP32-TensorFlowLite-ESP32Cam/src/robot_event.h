// ============================================================
// robot_event.h
// 目的：ESP32-CAM 通过 Wi-Fi 把"有人出现 / 人离开"事件
//       通知给 ESP32-S3（POST /robot/event）。
//
// 设计要点（Task P 更新）：
//   1) 三态状态机：NO_PERSON / PERSON_PRESENT / LOST_CANDIDATE。
//   2) 交互语义（人机优先）：
//      - 见人要快：NO_PERSON 首次见 person → 立即 fire person_detected，
//        不经过 candidate，不等待 ROBOT_DEBOUNCE_N。
//      - 走人要稳：PERSON_PRESENT 首次见 no_person → LOST_CANDIDATE；
//        连续 ROBOT_DEBOUNCE_N 帧 no_person 后 fire person_lost。
//        LOST_CANDIDATE 期间若再现 person → 静默回到 PERSON_PRESENT
//        （不重发 person_detected）。
//      - 稳定状态不重复发送事件。
//   3) ROBOT_DEBOUNCE_N = 3 保持不变，仅用于 lost 方向防抖。
//   4) HTTP 用 Arduino 自带的 HTTPClient，短超时，单次尝试，
//      失败不重试；ESP32-S3 离线不影响后续检测。
//   5) 不引入任何第三方 HTTP 库。
//
// 线程/锁说明：
//   feed() 在 loop()（Core 1）里被调用，此时 loop() **不持有**
//   camera_mutex（image_provider::capture_image() 内部自锁自解，
//   /capture handler 也自锁自解），因此 HTTP POST 阻塞最多
//   ROBOT_HTTP_TIMEOUT_MS 毫秒，不会与相机互斥锁死锁，也不会
//   阻塞 httpd task。
// ============================================================

#ifndef ROBOT_EVENT_H
#define ROBOT_EVENT_H

// ------------------------------------------------------------
// 目标 ESP32-S3 配置 —— mDNS 主机名（不带 .local 后缀）
// ------------------------------------------------------------
// ESP32-S3 已 MDNS.begin("esp32-voice-ai")，
// 因此对外可解析为 esp32-voice-ai.local。
// 换 S3 主机名只改这一处。
#define ROBOT_SERVER_HOST    "esp32-voice-ai"
#define ROBOT_SERVER_PORT    80
#define ROBOT_EVENT_PATH     "/robot/event"

// ------------------------------------------------------------
// mDNS 解析配置
// ------------------------------------------------------------
// mDNS raw UDP 查询超时（ms）。Task R 从 500 提升到 2000：
// 首次查询需要容忍 Wi-Fi 调度抖动 + multicast 往返 + mDNS responder
// 响应时间，Stage 2 实机用 2000 ms 才能稳定收到 48 B 的 response。
// 该超时仅在 IP cache 过期或首次解析时命中一次，60 s 内不再触发，
// 不会阻塞 loop()。
#define ROBOT_MDNS_TIMEOUT_MS  2000
// 解析结果的本地缓存时间（ms）。避免每帧都发一次 mDNS 查询。
// 60 s 缓存：即便 S3 重启换 IP，最多 60 s 后自动重试解析。
#define ROBOT_IP_CACHE_MS      60000

// ------------------------------------------------------------
// 行为配置
// ------------------------------------------------------------
// 单次 HTTP 连接/读取超时（ms）。失败立刻返回，不影响检测。
// 1000 ms：留一点余量，避免 ESP32-S3 WebServer 主循环调度抖动
//         或短暂 Wi-Fi 抖动导致误报 read Timeout。
//         这不是掩盖 S3 阻塞问题的补丁；S3 侧已通过 s_helloPending
//         把 playHelloHi() 推迟到下一轮 loop，HTTP 200 会先在本轮
//         flush 出去。
#define ROBOT_HTTP_TIMEOUT_MS  1000
// 防抖阈值：连续 N 次相同检测才确认状态变化。
// 5 FPS × 200 ms × 3 = 约 600 ms 确认窗口。
#define ROBOT_DEBOUNCE_N       3

namespace robot_event {

// 事件枚举：无 / 有人 / 人离开
enum class Event { kNone, kDetected, kLost };

// ------------------------------------------------------------
// 每次 TFLite Invoke 成功后调用一次。
// is_person : 本次 raw 检测结论（person_score > no_person_score）
// 返回值：本次是否产生了对外事件。
//         若返回 kDetected/kLost，说明内部状态已切换，
//         HTTP POST 已同步发起一次（可能失败）。
// ------------------------------------------------------------
Event feed(bool is_person);

}  // namespace robot_event

#endif  // ROBOT_EVENT_H
