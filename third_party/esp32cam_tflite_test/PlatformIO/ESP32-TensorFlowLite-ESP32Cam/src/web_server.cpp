// ============================================================
// web_server.cpp
// 目的：ESP32-CAM Web v1 HTTP 服务器。
//
// 路由：
//   GET /         返回静态 HTML，浏览器手动点按钮拉 /capture，
//                 后台每 500ms 拉 /status 更新数字指标
//   GET /capture  返回单张 JPEG（当前摄像头帧，无 overlay）
//   GET /status   返回 detection_state 快照 JSON
//
// 设计要点：
//   1) 使用 ESP-IDF 自带 esp_http_server。
//   2) 摄像头 fb_count=1，与 TFLite 推理 task 存在竞争。
//      所有 esp_camera_fb_get()/esp_camera_fb_return() 都必须在
//      cameraMutex 内执行，防止 driver 内部 buffer 索引错乱
//      或 heap corruption。
//   3) /capture handler 持锁跨越 JPEG 传输（~200ms），
//      TFLite task 会等锁 —— 只在用户点按钮的瞬间阻塞一次，
//      不会影响稳态推理。
//   4) JPEG 直接从 camera_fb_t.buf 送出去，因为摄像头已配置
//      pixel_format=PIXFORMAT_JPEG，fb->buf 本身是 JPEG 字节流。
//   5) 不实现 /stream（MJPEG）—— v2 再设计，避免长连接下
//      fb_count=1 的死锁风险。
// ============================================================

#include "web_server.h"

#include <Arduino.h>

#include <esp_camera.h>
#include <esp_http_server.h>
#include <esp_timer.h>

#include "camera_mutex.h"
#include "detection_state.h"
#include "img_converters.h"

namespace {

// JPEG 编码回调的上下文：把 esp_http_server 的 chunk 发送
// 累积长度记录下来；每次 frame2jpg_cb 推一段 JPEG 字节过来
// 就调用 httpd_resp_send_chunk 转发出去。
struct JpgChunkCtx {
  httpd_req_t *req;
  size_t len;
};

// frame2jpg_cb 的 jpg_out_cb 实现。
// 返回值语义：0 表示中止（编码会终止），非 0 表示成功。
static size_t jpg_encode_stream(void *arg, size_t index,
                                const void *data, size_t len) {
  JpgChunkCtx *j = reinterpret_cast<JpgChunkCtx *>(arg);
  if (index == 0) {
    j->len = 0;
  }
  if (httpd_resp_send_chunk(j->req, static_cast<const char *>(data), len)
          != ESP_OK) {
    return 0;
  }
  j->len += len;
  return len;
}

// ------------------------------------------------------------
// /capture handler
// 摄像头初始化配置为 PIXFORMAT_GRAYSCALE / 160x120 / fb_count=1，
// 因此 fb->buf 是 19200 字节的原始灰度数据，不是 JPEG。
// 必须用 esp32-camera 提供的 frame2jpg_cb() 把灰度数据编码成
// JPEG，然后流式送出。
// ============================================================
esp_err_t capture_handler(httpd_req_t *req) {
  int64_t t0 = esp_timer_get_time();

  // 摄像头与 TFLite 共用同一颗 fb（fb_count=1），必须持锁
  cameraMutexLock();

  camera_fb_t *fb = esp_camera_fb_get();
  if (fb == nullptr) {
    cameraMutexUnlock();
    Serial.println("ERROR: camera capture failed");
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_set_type(req, "text/plain");
    const char *msg = "Camera capture failed";
    return httpd_resp_send(req, msg, strlen(msg));
  }

  // --- 响应头 ---
  httpd_resp_set_type(req, "image/jpeg");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  httpd_resp_set_hdr(req, "Cache-Control",
                     "no-cache, no-store, must-revalidate");
  httpd_resp_set_hdr(req, "Pragma", "no-cache");

  // 无论 fb->format 是 JPEG 还是 GRAYSCALE 都能安全处理：
  //   - PIXFORMAT_JPEG:  直接把 fb->buf 当 JPEG 流发送
  //   - 其它格式(灰度): 用 frame2jpg_cb() 编码后再流式发送
  esp_err_t res = ESP_OK;
  if (fb->format == PIXFORMAT_JPEG) {
    res = httpd_resp_send(req, reinterpret_cast<const char *>(fb->buf),
                          fb->len);
  } else {
    JpgChunkCtx jctx = {req, 0};
    bool ok = frame2jpg_cb(fb, 70, jpg_encode_stream, &jctx);
    httpd_resp_send_chunk(req, nullptr, 0);  // 结束 chunk 流
    res = ok ? ESP_OK : ESP_FAIL;
    int64_t t1 = esp_timer_get_time();
    Serial.printf("CAP: %ux%u %s %uB %ums\n",
                  fb->width, fb->height,
                  fb->format == PIXFORMAT_GRAYSCALE ? "GRAY" : "OTHER",
                  static_cast<unsigned>(jctx.len),
                  static_cast<unsigned>((t1 - t0) / 1000));
  }

  esp_camera_fb_return(fb);
  cameraMutexUnlock();
  return res;
}

// ------------------------------------------------------------
// /status JSON handler
// ------------------------------------------------------------
esp_err_t status_handler(httpd_req_t *req) {
  const detection_state::Snapshot snap = detection_state::snapshot();

  char body[192];
  int len = snprintf(body, sizeof(body),
                     "{"
                     "\"person\":%u,"
                     "\"no_person\":%u,"
                     "\"decision\":\"%s\","
                     "\"frame\":%u,"
                     "\"invoke_us\":%d"
                     "}",
                     static_cast<unsigned>(snap.person_score),
                     static_cast<unsigned>(snap.no_person_score),
                     snap.is_person ? "PERSON" : "NO PERSON",
                     snap.frame_index,
                     snap.invoke_duration_us);

  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
  if (len > 0) {
    return httpd_resp_send(req, body, len);
  }
  return httpd_resp_send(req, "{}", 2);
}

// ------------------------------------------------------------
// / HTML handler
// ------------------------------------------------------------
const char *INDEX_HTML = R"rawliteral(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32-CAM Person Detection</title>
<style>
  body{font-family:-apple-system,Segoe UI,Roboto,sans-serif;background:#111;color:#eee;margin:0;padding:20px;line-height:1.5}
  h1{font-size:18px;margin:0 0 10px 0}
  .wrap{display:flex;gap:16px;flex-wrap:wrap;align-items:flex-start}
  .col{flex:1;min-width:280px}
  .box{background:#1e1e1e;border:1px solid #333;border-radius:6px;padding:12px}
  .row{display:flex;justify-content:space-between;padding:3px 0}
  .lbl{color:#888}
  .val{color:#eee;font-weight:600}
  .person{color:#7CFC00}
  .no-person{color:#ff6b6b}
  button{background:#3a3a3a;color:#eee;border:1px solid #555;border-radius:4px;padding:8px 14px;cursor:pointer;font-size:14px}
  button:hover{background:#4a4a4a}
  button:disabled{opacity:.5;cursor:not-allowed}
  img{max-width:100%;border:1px solid #444;border-radius:4px;background:#000}
  .foot{margin-top:10px;color:#666;font-size:12px}
  .status{margin-top:8px;font-size:12px;color:#aaa}
</style>
</head>
<body>
<div class="wrap">
  <div class="col">
    <div class="box">
      <h1>ESP32-CAM Person Detection</h1>
      <div class="row"><span class="lbl">Status:</span>
        <span id="status" class="val">--</span></div>
      <div class="row"><span class="lbl">Person score:</span>
        <span id="person" class="val">--</span></div>
      <div class="row"><span class="lbl">No person score:</span>
        <span id="noperson" class="val">--</span></div>
      <div class="row"><span class="lbl">Frame:</span>
        <span id="frame" class="val">--</span></div>
      <div class="row"><span class="lbl">Inference:</span>
        <span id="invoke" class="val">--</span></div>
      <div class="foot">Status auto-refresh every 500 ms</div>
    </div>
  </div>
  <div class="col">
    <div class="box">
      <h1>Live Frame</h1>
      <button id="btnCap" onclick="doCapture()">Capture</button>
      <div class="status" id="capStatus"></div>
      <div style="margin-top:10px">
        <img id="img" alt="camera capture" style="display:none">
      </div>
    </div>
  </div>
</div>
<script>
  function update() {
    fetch('/status')
      .then(r => r.json())
      .then(d => {
        document.getElementById('person').textContent   = d.person;
        document.getElementById('noperson').textContent = d.no_person;
        document.getElementById('frame').textContent    = d.frame;
        document.getElementById('invoke').textContent   = d.invoke_us + ' us';
        var s = document.getElementById('status');
        s.textContent = d.decision;
        s.className = 'val ' + (d.decision === 'PERSON' ? 'person' : 'no-person');
      })
      .catch(err => {
        document.getElementById('status').textContent = 'ERR';
      });
  }
  setInterval(update, 500);
  update();

  function doCapture() {
    var img = document.getElementById('img');
    var st  = document.getElementById('capStatus');
    var t0  = Date.now();
    st.textContent = 'loading...';
    img.onload = function() {
      img.style.display = 'block';
      st.textContent = 'ok, ' + (Date.now() - t0) + ' ms';
    };
    img.onerror = function() {
      img.style.display = 'none';
      st.textContent = 'error';
    };
    // 时间戳查询参数强制浏览器重新请求，避免命中缓存
    img.src = '/capture?t=' + t0;
  }
</script>
</body>
</html>
)rawliteral";

esp_err_t index_handler(httpd_req_t *req) {
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, INDEX_HTML, strlen(INDEX_HTML));
}

}  // namespace

void startWebServer() {
  httpd_config_t config = HTTPD_DEFAULT_CONFIG();
  config.server_port = 80;
  config.ctrl_port   = 32768;
  // /capture 传输 ~20KB JPEG，需要更大 buffer；同时避免 httpd task
  // 因为 buffer 抢占导致 TFLite task 饥饿
  config.lru_purge_enable = true;
  config.max_open_sockets = 4;

  httpd_handle_t server = nullptr;
  if (httpd_start(&server, &config) != ESP_OK) {
    Serial.println("ERROR: httpd_start failed");
    return;
  }

  httpd_uri_t index_uri = {
    .uri      = "/",
    .method   = HTTP_GET,
    .handler  = index_handler,
    .user_ctx = nullptr,
  };
  httpd_uri_t capture_uri = {
    .uri      = "/capture",
    .method   = HTTP_GET,
    .handler  = capture_handler,
    .user_ctx = nullptr,
  };
  httpd_uri_t status_uri = {
    .uri      = "/status",
    .method   = HTTP_GET,
    .handler  = status_handler,
    .user_ctx = nullptr,
  };

  if (httpd_register_uri_handler(server, &index_uri) != ESP_OK) {
    Serial.println("ERROR: register / failed");
    return;
  }
  if (httpd_register_uri_handler(server, &capture_uri) != ESP_OK) {
    Serial.println("ERROR: register /capture failed");
    return;
  }
  if (httpd_register_uri_handler(server, &status_uri) != ESP_OK) {
    Serial.println("ERROR: register /status failed");
    return;
  }

  Serial.printf("Web server started on port %d\n", config.server_port);
  Serial.println("  GET /          HTML");
  Serial.println("  GET /capture   single JPEG");
  Serial.println("  GET /status    JSON snapshot");
}
