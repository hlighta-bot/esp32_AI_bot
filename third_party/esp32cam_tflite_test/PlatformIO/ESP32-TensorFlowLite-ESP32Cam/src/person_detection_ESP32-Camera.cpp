/* Copyright 2019 The TensorFlow Authors. All Rights Reserved.

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
==============================================================================*/
#include <Arduino.h>
#include <TensorFlowLite_ESP32.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <ESPmDNS.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>

#include "main_functions.h"

#include "detection_responder.h"
#include "detection_state.h"
#include "image_provider.h"
#include "model_settings.h"
#include "person_detect_model_data.h"
#include "robot_event.h"
#include "web_server.h"

#include "tensorflow/lite/micro/kernels/micro_ops.h"
#include "tensorflow/lite/micro/micro_error_reporter.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

// Globals, used for compatibility with Arduino-style sketches.
namespace {

tflite::ErrorReporter* error_reporter = nullptr;
const tflite::Model* model = nullptr;
tflite::MicroInterpreter* interpreter = nullptr;
TfLiteTensor* input = nullptr;

// Tensor arena.
// Allocate this area from external PSRAM.
constexpr int kTensorArenaSize = 100 * 1024;
static uint8_t* tensor_arena = nullptr;

// Used to prevent loop() from accessing input/interpreter
// when TensorFlow Lite initialization failed.
bool tflite_ready = false;

}  // namespace

// ============================================================
// Stage 2 mDNS 诊断：DNS packet 解析辅助函数（Task Q）
// ------------------------------------------------------------
// 用途：解析 raw UDP mDNS response（48B 典型），提取 A record 的
// IPv4 地址。仅用于 person_detection_ESP32-Camera.cpp 内部
// Stage 2 raw-UDP 诊断，不参与 mDNS 主业务链路。
//
// 关键设计：
//   - skipDnsName() 支持 RFC 1035 label 编码与 0xC0xx 压缩指针，
//     指针跳转上限 16 次防环。
//   - findARecord() 接受 CLASS ∈ {0x0001, 0x8001}（mDNS cache-flush
//     位 0x8000 屏蔽后仍为 IN class），这是 mDNS (RFC 6762 §10)
//     标准响应格式。
// ============================================================

namespace {

// 从 pkt[off] 开始跳过 DNS name（labels + 可选压缩指针），
// 返回下一个字段的起始偏移；越界/损坏返回 -1。
int skipDnsName(const uint8_t *pkt, int len, int off)
{
    if (off < 0 || off >= len) return -1;
    int jumps = 0;
    while (off < len) {
        uint8_t b = pkt[off];
        if (b == 0x00) {
            return off + 1;                 // 根标签终止符
        }
        if ((b & 0xC0) == 0xC0) {           // 压缩指针 0xC0xx
            if (off + 1 >= len) return -1;
            int target = (((b & 0x3F) << 8) | pkt[off + 1]);
            if (target >= len) return -1;
            if (++jumps > 16) return -1;    // 防环
            off = target;
            continue;
        }
        // 常规 label: len(1B) + label(len B)
        if (off + 1 + b > len) return -1;
        off += 1 + b;
    }
    return -1;
}

// 跳过 count 条"问题"记录（NAME + QTYPE(2B) + QCLASS(2B)）
int skipQuestions(const uint8_t *pkt, int len, int off, uint16_t count)
{
    for (uint16_t i = 0; i < count; ++i) {
        int nameEnd = skipDnsName(pkt, len, off);
        if (nameEnd < 0 || nameEnd + 4 > len) return -1;
        off = nameEnd + 4;
    }
    return off;
}

// 跳过 count 条"资源记录"（NAME + TYPE + CLASS + TTL + RDLEN + RDATA）
// 与 Answer/Authority/Additional 段结构一致。
int skipRecords(const uint8_t *pkt, int len, int off, uint16_t count)
{
    for (uint16_t i = 0; i < count; ++i) {
        int nameEnd = skipDnsName(pkt, len, off);
        if (nameEnd < 0 || nameEnd + 10 > len) return -1;
        uint16_t rdlen = ((uint16_t)pkt[nameEnd + 8] << 8)
                         | pkt[nameEnd + 9];
        off = nameEnd + 10 + rdlen;
        if (off < 0 || off > len) return -1;
    }
    return off;
}

// 在 Answer Section 中查找 A record (TYPE=0x0001, CLASS∈IN, RDLEN=4,
// TTL<=86400*24)。命中时把 IP/TTL/RDLEN/记录起始偏移写回输出参数。
bool findARecord(const uint8_t *pkt, int len, int off, uint16_t count,
                 IPAddress &outIp, uint32_t &outTtl,
                 uint16_t &outRdlen, int &outRecOff)
{
    for (uint16_t i = 0; i < count; ++i) {
        int nameEnd = skipDnsName(pkt, len, off);
        if (nameEnd < 0 || nameEnd + 10 > len) return false;
        uint16_t type   = ((uint16_t)pkt[nameEnd]     << 8)
                          |  pkt[nameEnd + 1];
        uint16_t classV = ((uint16_t)pkt[nameEnd + 2] << 8)
                          |  pkt[nameEnd + 3];
        uint32_t ttl    = ((uint32_t)pkt[nameEnd + 4] << 24)
                          | ((uint32_t)pkt[nameEnd + 5] << 16)
                          | ((uint32_t)pkt[nameEnd + 6] <<  8)
                          |  (uint32_t)pkt[nameEnd + 7];
        uint16_t rdlen  = ((uint16_t)pkt[nameEnd + 8] << 8)
                          |  pkt[nameEnd + 9];
        int rdataOff = nameEnd + 10;
        if (rdataOff + rdlen > len) return false;
        // A record 判据：TYPE=A, CLASS (IN) 屏蔽 cache-flush bit 后仍为
        // 0x0001，TTL 有效，RDLEN==4。
        if (type == 0x0001 &&
            (classV & 0x7FFF) == 0x0001 &&
            ttl > 0 && ttl <= 86400u * 24u &&
            rdlen == 4) {
            outIp    = IPAddress(pkt[rdataOff],
                                 pkt[rdataOff + 1],
                                 pkt[rdataOff + 2],
                                 pkt[rdataOff + 3]);
            outTtl   = ttl;
            outRdlen = rdlen;
            outRecOff = off;
            return true;
        }
        off = rdataOff + rdlen;
    }
    return false;
}

}  // namespace


// The name of this function is important for Arduino compatibility.
void setup() {
  // Set up serial output.
  Serial.begin(115200);
  delay(500);

  // Set up logging.
  static tflite::MicroErrorReporter micro_error_reporter;
  error_reporter = &micro_error_reporter;

  Serial.println();
  Serial.println("========================================");
  Serial.println("TensorFlow Lite ESP32-CAM");
  Serial.println("========================================");

  // ------------------------------------------------------------
  // PSRAM diagnostics
  // ------------------------------------------------------------

  Serial.printf(
      "PSRAM found: %s\n",
      psramFound() ? "YES" : "NO");

  Serial.printf(
      "PSRAM size: %u bytes\n",
      ESP.getPsramSize());

  Serial.printf(
      "PSRAM free before arena: %u bytes\n",
      ESP.getFreePsram());

  Serial.printf(
      "Heap free before arena: %u bytes\n",
      ESP.getFreeHeap());

  Serial.printf(
      "Tensor arena requested: %d bytes\n",
      kTensorArenaSize);

  // ------------------------------------------------------------
  // Allocate TensorFlow Lite Micro tensor arena from PSRAM.
  // ------------------------------------------------------------

  tensor_arena = static_cast<uint8_t*>(
      heap_caps_malloc(
          kTensorArenaSize,
          MALLOC_CAP_SPIRAM));

  Serial.printf(
      "tensor_arena=%p\n",
      tensor_arena);

  if (tensor_arena == nullptr) {
    error_reporter->Report(
        "Failed to allocate tensor arena in PSRAM");

    Serial.println(
        "ERROR: tensor_arena allocation failed.");

    return;
  }

  Serial.printf(
      "tensor_arena external RAM: %s\n",
      esp_ptr_external_ram(tensor_arena) ? "YES" : "NO");

  Serial.printf(
      "PSRAM free after arena: %u bytes\n",
      ESP.getFreePsram());

  // ------------------------------------------------------------
  // Map the model into a usable data structure.
  // ------------------------------------------------------------

  model = tflite::GetModel(
      g_person_detect_model_data);

  if (model->version() != TFLITE_SCHEMA_VERSION) {
    error_reporter->Report(
        "Model provided is schema version %d not equal "
        "to supported version %d.",
        model->version(),
        TFLITE_SCHEMA_VERSION);

    Serial.println(
        "ERROR: TensorFlow Lite schema version mismatch.");

    return;
  }

  Serial.printf(
      "Model schema version: %d\n",
      model->version());

  // ------------------------------------------------------------
  // Pull in only the operation implementations we need.
  // ------------------------------------------------------------

  static tflite::MicroMutableOpResolver<3>
      micro_mutable_op_resolver;

  micro_mutable_op_resolver.AddDepthwiseConv2D();
  micro_mutable_op_resolver.AddConv2D();
  micro_mutable_op_resolver.AddAveragePool2D();

  // ------------------------------------------------------------
  // Build interpreter.
  // ------------------------------------------------------------

  static tflite::MicroInterpreter static_interpreter(
      model,
      micro_mutable_op_resolver,
      tensor_arena,
      kTensorArenaSize,
      error_reporter);

  interpreter = &static_interpreter;

  Serial.println(
      "TensorFlow Lite interpreter created.");

  // ------------------------------------------------------------
  // Allocate tensors.
  // ------------------------------------------------------------

  TfLiteStatus allocate_status =
      interpreter->AllocateTensors();

  if (allocate_status != kTfLiteOk) {
    error_reporter->Report(
        "AllocateTensors() failed");

    Serial.println(
        "ERROR: AllocateTensors() failed.");

    Serial.printf(
        "PSRAM free after AllocateTensors failure: %u bytes\n",
        ESP.getFreePsram());

    Serial.printf(
        "Heap free after AllocateTensors failure: %u bytes\n",
        ESP.getFreeHeap());

    // Do NOT enter normal inference loop.
    tflite_ready = false;

    return;
  }

  Serial.println(
      "AllocateTensors() succeeded.");
    // Debug: inspect model input tensor
  TfLiteTensor* debug_input = interpreter->input(0);

  if (debug_input != nullptr) {
    Serial.printf(
        "DEBUG Input type: %s (%d)\n",
        TfLiteTypeGetName(debug_input->type),
        debug_input->type);

    Serial.printf(
        "DEBUG Input bytes: %d\n",
        debug_input->bytes);

    if (debug_input->quantization.type == kTfLiteAffineQuantization &&
        debug_input->quantization.params != nullptr) {
      const TfLiteAffineQuantization* quant =
          reinterpret_cast<const TfLiteAffineQuantization*>(
              debug_input->quantization.params);

      if (quant->scale != nullptr && quant->scale->size > 0 &&
          quant->zero_point != nullptr && quant->zero_point->size > 0) {
        Serial.printf(
            "DEBUG Input scale: %.9f\n",
            quant->scale->data[0]);

        Serial.printf(
            "DEBUG Input zero_point: %ld\n",
            static_cast<long>(quant->zero_point->data[0]));
      }
    }
  }

  // ------------------------------------------------------------
  // Get model input tensor.
  // ------------------------------------------------------------

  input = interpreter->input(0);

  if (input == nullptr) {
    Serial.println(
        "ERROR: interpreter->input(0) returned nullptr.");

    tflite_ready = false;

    return;
  }

  Serial.printf(
      "Input tensor dimensions: %d x %d x %d\n",
      input->dims->data[1],
      input->dims->data[2],
      input->dims->data[3]);

  Serial.printf(
      "Input tensor bytes: %d\n",
      input->bytes);

  // Everything is ready.
  tflite_ready = true;

  Serial.println(
      "TensorFlow Lite initialization OK.");

  Serial.println(
      "========================================");

  // ------------------------------------------------------------
  // Wi-Fi STA + Web Server (Web v1)
  // ------------------------------------------------------------
  // Note: WiFi.begin() defaults to STA mode; no need to explicitly set mode.
  //
  // CRITICAL: Disable Wi-Fi Light-Sleep before WiFi.begin().
  // ESP32 default is WiFi.setSleep(true); in light-sleep the STA radio
  // duty-cycles and DROPS multicast UDP packets on 224.0.0.251:5353,
  // which is why MDNS.queryHost() fails while unicast TCP/IP (HTTP)
  // still works. This is the S3-side equivalent of wifi_client.cpp:52.
  WiFi.setSleep(false);
  WiFi.begin(CONFIG_WIFI_SSID, CONFIG_WIFI_PASSWORD);
  Serial.printf(
      "Connecting to WiFi '%s'...\n",
      CONFIG_WIFI_SSID);

  int waited_ms = 0;
  while (WiFi.status() != WL_CONNECTED && waited_ms < 10000) {
    delay(200);
    waited_ms += 200;
    Serial.print('.');
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi connected");
    Serial.printf(
        "IP: %s\n",
        WiFi.localIP().toString().c_str());

    // ------------------------------------------------------------
    // mDNS 诊断（两阶段）：
    //   阶段 1：MDNS.queryHost() —— 走 Arduino-ESP32 ESPmDNS 库
    //          （内部封装 ESP-IDF mdns_query_a()）。
    //   阶段 2：raw UDP mDNS 查询 —— 完全绕过 ESPmDNS 库：
    //          手构标准 mDNS A record 查询报文（QCLASS=IN），
    //          通过 WiFiUDP 发到 224.0.0.251:5353，打印完整 TX/RX
    //          十六进制 + 解析 DNS header + 解析 Answer Section
    //          （含 DNS name compression pointer 0xC0xx 支持）。
    //
    // 用途：区分「ESPmDNS 库 bug」vs「S3 没答这个查询」vs
    //        「multicast 通路不通」。两个阶段结果对比：
    //          stage1 OK  + stage2 A record  → 全部正常
    //          stage1 FAIL + stage2 A record → ESPmDNS 库行为异常
    //          stage1 FAIL + stage2 no reply → multicast 层不通
    //          stage1 FAIL + stage2 reply but no A → S3 收到别的查询
    //                                                但没答我们这个
    // 只在开机时打一次日志；不影响 robot_event / TFLite / 摄像头。
    // ------------------------------------------------------------
    {
        const char *target = "esp32-voice-ai.local";
        const uint16_t timeout_ms = 2000;

        Serial.printf("[MDNS-TEST-1] MDNS.queryHost(%s, %u ms)\n",
                    target, (unsigned)timeout_ms);
        IPAddress ip = MDNS.queryHost(target, timeout_ms);
        if (ip == IPAddress(0, 0, 0, 0)) {
            Serial.printf("[MDNS-TEST-1] FAILED (no response)\n");
        } else {
            Serial.printf("[MDNS-TEST-1] OK -> %s\n",
                          ip.toString().c_str());
        }
    }

    // ------------------------------------------------------------
    // 阶段 2：raw UDP mDNS 查询（绕过 ESPmDNS 库）
    //
    // Task P 修正：
    //   - 原诊断用 uint32_t 0xC0FFEE 存 TXID，写/读时都只截低 16 位
    //     (0xFFEE)，但比较却拿 uint16_t buf[0:1] 与 uint32_t 0xC0FFEE
    //     直接比 → 0xFFEE != 0xC0FFEE → 一直判 txid mismatch，
    //     即便 S3 已经按 RFC 6762 正确回显。改用 16-bit TXID=0xC0FF。
    //   - 不再假设只有 txid 匹配才可能是我们的答案；
    //     mDNS 允许 0x0000 (RFC 6762 §18)，本诊断同时校验 ancount>0
    //     和 A record 结构。
    //   - QCLASS 用标准 IN (0x0001)，不带 QU bit。
    //   - 打印完整 TX/RX hex + 解析 DNS header + 解析 Answer Section
    //     (支持 0xC0xx DNS name compression pointer)。
    // ------------------------------------------------------------
    {
        // 标准 16-bit Transaction ID。
        const uint16_t TXID = 0xC0FF;
        const char *QUERY_NAME = "esp32-voice-ai.local";

        // DNS header (12 B) + question (NAME + QTYPE=A + QCLASS=IN)
        uint8_t pkt[128];
        pkt[0]  = (TXID >> 8) & 0xFF;
        pkt[1]  = TXID & 0xFF;
        pkt[2]  = 0x00;  // Flags hi: QR=0 QOP=0 AA=0 TC=0 RD=0
        pkt[3]  = 0x00;  // Flags lo: RA=0
        pkt[4]  = 0x00;  // QDCOUNT hi
        pkt[5]  = 0x01;  // QDCOUNT lo = 1
        pkt[6]  = 0x00;  // ANCOUNT = 0
        pkt[7]  = 0x00;
        pkt[8]  = 0x00;  // NSCOUNT = 0
        pkt[9]  = 0x00;
        pkt[10] = 0x00;  // ARCOUNT = 0
        pkt[11] = 0x00;

        size_t p = 12;
        {
            const char *q = QUERY_NAME;
            const char *dot;
            while ((dot = strchr(q, '.')) != nullptr) {
                uint8_t len = (uint8_t)(dot - q);
                if (len == 0 || len > 63) break;
                pkt[p++] = len;
                memcpy(&pkt[p], q, len);
                p += len;
                q = dot + 1;
            }
            uint8_t len = (uint8_t)strlen(q);
            if (len > 0 && len <= 63) {
                pkt[p++] = len;
                memcpy(&pkt[p], q, len);
                p += len;
            }
            pkt[p++] = 0x00;  // root label terminator
        }
        pkt[p++] = 0x00; pkt[p++] = 0x01;  // QTYPE = A (0x0001)
        pkt[p++] = 0x00; pkt[p++] = 0x01;  // QCLASS = IN (0x0001), no QU bit

        // TX hex 打印（每行 16 B，带偏移列）
        Serial.printf("[MDNS-TEST-2] TX (%u B) hex:\n", (unsigned)p);
        for (size_t off = 0; off < p; off += 16) {
            char line[64];
            size_t ll = 0;
            ll += snprintf(line + ll, sizeof(line) - ll, "%04X: ", (unsigned)off);
            for (size_t j = 0; j < 16 && off + j < p; j++) {
                ll += snprintf(line + ll, sizeof(line) - ll, "%02X ", pkt[off + j]);
            }
            Serial.println(line);
        }

        // 发 UDP 查询到 mDNS 组播
        WiFiUDP udp_tx;
        if (udp_tx.begin(5353) != 1) {
            Serial.println("[MDNS-TEST-2] SKIP send: udp_tx.begin failed");
        } else {
            int n_begin = udp_tx.beginPacket("224.0.0.251", 5353);
            if (n_begin > 0) {
                int n_written = (int)udp_tx.write(pkt, p);
                int n_end     = udp_tx.endPacket();
                Serial.printf("[MDNS-TEST-2] sent %u B to 224.0.0.251:5353 "
                              "(beginPacket=%d, write=%d, endPacket=%d)\n",
                              (unsigned)p, n_begin, n_written, n_end);
            } else {
                Serial.printf("[MDNS-TEST-2] beginPacket FAILED (ret=%d)\n",
                              n_begin);
            }
            udp_tx.stop();
        }

        // 收包 socket：同时监听 0.0.0.0:5353 (unicast reply) 和
        // 224.0.0.251:5353 (multicast reply)。mDNS responder 可能选择
        // 任一方式回包；lwIP 会为两种 bind 分别创建 socket。
        WiFiUDP udp_rx_u;
        WiFiUDP udp_rx_m;
        bool rxu_ok = (udp_rx_u.begin(5353) == 1);
        bool rxm_ok = (udp_rx_m.beginMulticast(
                           IPAddress(224, 0, 0, 251), 5353) == 1);
        Serial.printf("[MDNS-TEST-2] listening: unicast=%s multicast=%s\n",
                      rxu_ok ? "OK" : "FAIL",
                      rxm_ok ? "OK" : "FAIL");
        // If both sockets failed, the polling loop below simply receives
        // nothing and the 2000 ms deadline ends the wait. We don't return
        // here because returning would skip startWebServer().

        const uint32_t deadline = millis() + 2000;
        uint8_t buf[512];
        bool got_any = false;
        bool got_matched_rx = false;
        bool found_a = false;

        while (millis() < deadline) {
            // 依次 poll 两个 socket
            int n = 0;
            IPAddress srcIp;
            uint16_t  srcPort;
            if (rxu_ok) {
                n = udp_rx_u.parsePacket();
                if (n > 0) {
                    srcIp = udp_rx_u.remoteIP();
                    srcPort = udp_rx_u.remotePort();
                    if (n > (int)sizeof(buf)) n = (int)sizeof(buf);
                    udp_rx_u.read(buf, n);
                }
            }
            if (n <= 0 && rxm_ok) {
                n = udp_rx_m.parsePacket();
                if (n > 0) {
                    srcIp = udp_rx_m.remoteIP();
                    srcPort = udp_rx_m.remotePort();
                    if (n > (int)sizeof(buf)) n = (int)sizeof(buf);
                    udp_rx_m.read(buf, n);
                }
            }
            if (n <= 0) continue;

            got_any = true;
            Serial.printf("[MDNS-TEST-2] RX %d B from %s:%u\n",
                          n, srcIp.toString().c_str(), srcPort);

            // DNS Header (12 B)
            uint16_t txid = ((uint16_t)buf[0] << 8) | buf[1];
            uint16_t flags = ((uint16_t)buf[2] << 8) | buf[3];
            uint16_t qd = ((uint16_t)buf[4] << 8) | buf[5];
            uint16_t an = ((uint16_t)buf[6] << 8) | buf[7];
            uint16_t ns = ((uint16_t)buf[8] << 8) | buf[9];
            uint16_t ar = ((uint16_t)buf[10] << 8) | buf[11];
            Serial.printf("[MDNS-TEST-2] DNS header: txid=0x%04X flags=0x%04X "
                          "qd=%u an=%u ns=%u ar=%u\n",
                          (unsigned)txid, (unsigned)flags,
                          (unsigned)qd, (unsigned)an,
                          (unsigned)ns, (unsigned)ar);

            // RX hex 前 128 B（防止串口日志爆炸）
            Serial.printf("[MDNS-TEST-2] RX hex (%d B, first 128):\n", n);
            for (int off = 0; off < n && off < 128; off += 16) {
                char line[64];
                size_t ll = 0;
                ll += snprintf(line + ll, sizeof(line) - ll, "%04X: ", (unsigned)off);
                for (int j = 0; j < 16 && off + j < n; j++) {
                    ll += snprintf(line + ll, sizeof(line) - ll, "%02X ",
                                   buf[off + j]);
                }
                Serial.println(line);
            }

            // ------------------------------------------------------------
            // 按 DNS packet 结构顺序解析 Answer Section（Task Q 重写）
            //
            // 旧解析器为什么不认 CLASS=0x8001：
            //   旧代码在 buf 上扫描固定 4 字节签名 `00 01 00 01`
            //   (TYPE=0x0001 + CLASS=0x0001) 来找 A record；但 mDNS
            //   response (RFC 6762 §10) 会在 CLASS 字段高位设置
            //   cache-flush bit，即 CLASS=0x8001（"IN class + cache
            //   flush"），字节序列是 `00 01 80 01`。旧扫描器要求
            //   buf[k+2]==0x00 && buf[k+3]==0x01，遇到 0x80 就命中失败
            //   → 一直打印 "RX some UDP but no A record found"。
            //
            // 新解析器：按 Header → Question → Answer → Authority →
            // Additional 顺序解包，CLASS 用 `(val & 0x7FFF) == 0x0001`
            // 同时接受 0x0001 与 0x8001；NAME 用 skipDnsName() 处理
            // 0xC0xx 压缩指针（跳数上限 16，防环）。
            // ------------------------------------------------------------
            if (n >= 12) {
                // 使用文件作用域的 skipDnsName / skipQuestions / skipRecords
                // / findARecord（Task Q 引入，见文件头部 <namespace> 块）。

                int off = 12;

                // Question Section（mDNS response 通常 QDCOUNT=0，防御性跳过）
                if (qd > 0) {
                    off = skipQuestions(buf, n, off, qd);
                    if (off < 0) {
                        Serial.println("[MDNS-TEST-2] parse error: question section");
                        continue;
                    }
                }

                // Answer Section
                if (an > 0 && off >= 0) {
                    IPAddress resolvedIp;
                    uint32_t ttl = 0;
                    uint16_t rdlen = 0;
                    int recOff = -1;
                    if (findARecord(buf, n, off, an,
                                    resolvedIp, ttl, rdlen, recOff)) {
                        Serial.printf(
                            "[MDNS-TEST-2] A record found: %s "
                            "(TTL=%u RDLEN=%u, at offset %d)\n",
                            resolvedIp.toString().c_str(),
                            (unsigned)ttl,
                            (unsigned)rdlen,
                            recOff);
                        found_a = true;
                        got_matched_rx = true;
                    } else {
                        Serial.printf(
                            "[MDNS-TEST-2] Answer section scanned, "
                            "ancount=%u but no valid A record "
                            "(TYPE=0x0001 CLASS(IN|cache-flush) "
                            "TTL<=86400*24 RDLEN=4)\n",
                            (unsigned)an);
                    }
                }

                // Authority / Additional 段：解析上不需要，但推进游标以便
                // 未来诊断扩展；这里用与 Answer 相同的 NAME+RR 结构跳过。
                if (ns > 0 && off >= 0) {
                    off = skipRecords(buf, n, off, ns);
                }
                if (ar > 0 && off >= 0) {
                    off = skipRecords(buf, n, off, ar);
                }
            }

            // 只要解出至少一个 A record 就退出
            if (got_matched_rx) break;
        }

        udp_rx_u.stop();
        udp_rx_m.stop();

        // 最终诊断摘要
        if (found_a) {
            Serial.println("[MDNS-TEST-2] OK: A record parsed from raw UDP reply");
        } else if (got_any) {
            Serial.println("[MDNS-TEST-2] RX some UDP but no A record found "
                           "in parsed sections (see hex above)");
        } else {
            Serial.println("[MDNS-TEST-2] NO REPLY within 2000 ms "
                           "(multicast path broken, Wi-Fi Light-Sleep still on, "
                           "or AP blocks multicast)");
        }
    }

    startWebServer();
  } else {
    Serial.println("WiFi connect failed (timeout). Web server disabled.");
  }
}


// The name of this function is important for Arduino compatibility.
void loop() {

  // ------------------------------------------------------------
  // Prevent crash when TensorFlow Lite initialization failed.
  // ------------------------------------------------------------

  if (!tflite_ready) {
    delay(1000);
    return;
  }

  // ------------------------------------------------------------
  // 5 FPS 限帧（非阻塞），保守降功耗。
  // 目的：让 TFLite Invoke() 最多每秒运行 5 次（200 ms 间隔），
  // 从 10 FPS 进一步降低 CPU 持续负载与发热。
  // 直接 return 不阻塞，让 FreeRTOS 调度到 httpd / cam task，
  // Web Server 与摄像头仍能及时响应。不使用 delay()。
  // ------------------------------------------------------------
  
  static uint32_t last_inference_ms = 0;
  const uint32_t now_ms = millis();
  if ((now_ms - last_inference_ms) < 200) {
    return;
  }
  last_inference_ms = now_ms;

  // ------------------------------------------------------------
  // Get image from camera.
  // ------------------------------------------------------------

  if (kTfLiteOk != GetImage(
          error_reporter,
          kNumCols,
          kNumRows,
          kNumChannels,
          input->data.uint8)) {

    error_reporter->Report(
        "Image capture failed.");

    return;
  }

  // ------------------------------------------------------------
  // Run inference.
  // ------------------------------------------------------------

  const int64_t invoke_start_us = esp_timer_get_time();
  if (kTfLiteOk != interpreter->Invoke()) {

    error_reporter->Report(
        "Invoke failed.");

    return;
  }
  const int64_t invoke_end_us = esp_timer_get_time();

  // ------------------------------------------------------------
  // Get output tensor.
  // ------------------------------------------------------------

  TfLiteTensor* output =
      interpreter->output(0);

  if (output == nullptr) {
    error_reporter->Report(
        "Output tensor is null.");

    return;
  }

  // ------------------------------------------------------------
  // Process inference results.
  // ------------------------------------------------------------

  uint8_t person_score =
      output->data.uint8[kPersonIndex];

  uint8_t no_person_score =
      output->data.uint8[kNotAPersonIndex];

  detection_state::update(
      person_score,
      no_person_score,
      invoke_end_us,
      static_cast<int32_t>(invoke_end_us - invoke_start_us));

  // ------------------------------------------------------------
  // Robot event 通知：ESP32-CAM → Wi-Fi → HTTP POST → ESP32-S3
  // 判定方式与 detection_state::update() 内一致（person > no_person）。
  // 内部含防抖 + 状态机，仅状态切换时发送一次事件；HTTP 失败不影响检测。
  // 此处不持有 camera_mutex，HTTP 阻塞不会死锁 /capture。
  // ------------------------------------------------------------
  robot_event::feed(person_score > no_person_score);

  RespondToDetection(
      error_reporter,
      person_score,
      no_person_score);
}