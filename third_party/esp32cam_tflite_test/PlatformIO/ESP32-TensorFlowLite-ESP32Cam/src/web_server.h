// ============================================================
// web_server.h
// 目的：启动 ESP32-CAM Web v1 最小 HTTP 服务器。
//
// 路由：
//   GET /         -> 静态 HTML（浏览器自动刷新检测状态）
//   GET /status   -> JSON {person, no_person, decision, frame, invoke_us}
//
// 依赖：ESP-IDF esp_http_server（Arduino ESP32 framework 自带）
// 不包含 JPEG / MJPEG / 摄像头抓拍。
// ============================================================

#ifndef WEB_SERVER_H
#define WEB_SERVER_H

// 启动 HTTP Server 并注册 / 与 /status 路由。
// 调用前必须已完成 WiFi 连接（Web server 依赖网络栈）。
void startWebServer();

#endif  // WEB_SERVER_H
