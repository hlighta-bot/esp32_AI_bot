// ============================================================
// robot_event.cpp
// 目的：三态事件状态机 + HTTP POST 事件通知实现。
//
// 事件状态机（Task P，人机交互优化）：
//
//   NO_PERSON
//     └─ person → 立即 fire person_detected → PERSON_PRESENT
//
//   PERSON_PRESENT
//     ├─ person    → 保持 PRESENT，静默
//     └─ no_person → LOST_CANDIDATE
//
//   LOST_CANDIDATE
//     ├─ person    → 回到 PERSON_PRESENT，静默（不重发 detected）
//     └─ 连续 ROBOT_DEBOUNCE_N 次 no_person
//             → NO_PERSON
//             → fire person_lost
//
// 交互语义：见人要快（立即打招呼），走人要稳（3 帧防抖）。
//
// 事件发送流程：
//   feed(raw)
//     ↓
//   状态机推进（可能触发 fire）
//     ↓
//   若触发 fire：生成 event 名称 → HTTP POST → 打日志
//     ↓
//   返回 Event::kDetected / kLost / kNone
//
// 线程安全：
//   feed() 仅在 loop() 内单线程调用，无并发。
//   HTTP 阻塞最长 ROBOT_HTTP_TIMEOUT_MS，此时不持有 camera_mutex。
// ============================================================

#include "robot_event.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <IPAddress.h>
#include <WiFi.h>
#include <WiFiClient.h>
#include <WiFiUdp.h>

namespace robot_event {

namespace {

// ------------------------------------------------------------
// 事件状态机（Task P 更新）
// ------------------------------------------------------------
// 三个内部状态：
//   NO_PERSON       : 稳定"无人"。第一次见 person 立即 fire detected，不防抖。
//   PERSON_PRESENT  : 已确认有人。person 帧静默，no_person 帧转 LOST_CANDIDATE。
//   LOST_CANDIDATE  : 从 PERSON_PRESENT 观察到 first no_person，累计
//                     ROBOT_DEBOUNCE_N 帧 no_person 后转 NO_PERSON 并 fire lost。
//                     中途若再见 person，静默回到 PERSON_PRESENT（不重发 detected）。
//
// 交互语义（人机体验优先）：
//   - "见"人要快：不防抖，第一时间打招呼。
//   - "走"人要稳：3 帧防抖，避免短暂遮挡/边缘抖动误报 lost。
enum class State { NO_PERSON, PERSON_PRESENT, LOST_CANDIDATE };
static State s_state      = State::NO_PERSON;
// LOST_CANDIDATE 下已经观测到的连续 no_person 帧数（含触发进入 LOST 的那一帧）。
static int   s_lost_count = 0;

// ------------------------------------------------------------
// ESP32-S3 目标 IP 的 mDNS 解析结果缓存。
// ------------------------------------------------------------
// WiFiClient::connect() 走 lwIP 标准 DNS，不会自动查 mDNS，
// 因此当 ROBOT_SERVER_HOST 是 mDNS hostname 时，必须显式
// 通过 UDP multicast (224.0.0.251:5353) 发 mDNS A 查询，
// 从 responder 的 48 B response 中提取 A record 的 IPv4，
// 再把 IP 的字符串形式传给 HTTPClient::begin()。
// 缓存 60 s：即便 S3 重启换 IP，最多 60 s 后自动重新解析。
//
// 若 ROBOT_SERVER_HOST 本身就是 IPv4（例如 "192.168.0.10"），
// 直接绕过 mDNS，把该 IP 当作目标地址，避免误查 hostname。
//
// Task R：不再使用 MDNS.queryHost()——它在同一 ESP32-CAM 上
// 实机确认恒失败（Stage 1 MDNS-TEST-1 FAILED），改用 raw UDP
// mDNS 查询（Stage 2 MDNS-TEST-2 已实机成功解析出 192.168.0.10）。
// ------------------------------------------------------------
static IPAddress s_cached_ip = IPAddress(0, 0, 0, 0);
static uint32_t  s_cached_ms = 0;
static bool      s_fixed_ip  = false;  // 一次判定，之后固定
static bool      s_ip_ready  = false;  // resolveRobotIp() 已成功过

// ------------------------------------------------------------
// 判断字符串是否是点分 IPv4（"a.b.c.d" 形式，每段 0-255）。
// 用来区分 "192.168.0.10" vs "esp32-voice-ai"。
// ------------------------------------------------------------
static bool isIPv4Literal(const char *s) {
  IPAddress ip;
  if (!ip.fromString(s)) {
    return false;
  }
  // IPAddress::fromString() 对 "0.0.0.0" 也返回 true，但那是"能解析"
  // 不代表是有效主机；这里额外排除 0.0.0.0，避免误判。
  if (ip == IPAddress(0, 0, 0, 0)) {
    return false;
  }
  // 反向验证：从 4 段整数拼回字符串，避免 "192.168.0" 之类模糊匹配。
  char buf[16];
  snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
           static_cast<unsigned>(ip[0]), static_cast<unsigned>(ip[1]),
           static_cast<unsigned>(ip[2]), static_cast<unsigned>(ip[3]));
  return (strcmp(buf, s) == 0);
}

// ------------------------------------------------------------
// DNS/mDNS 解析辅助函数（Task R）
// ------------------------------------------------------------
// 与 person_detection_ESP32-Camera.cpp 的 Stage 2 诊断共用同一套
// 解析规则（skipDnsName + CLASS 掩码 + 顺序段解析），只是这里
// 不需要把 48 B 的 hex 打到串口。
// ------------------------------------------------------------

// 从 pkt[off] 跳过 DNS name（labels + 可选 0xC0xx 压缩指针）。
// 越界/损坏返回 -1；正常返回下一个字段的起始偏移。
static int skipDnsName(const uint8_t *pkt, int len, int off) {
  if (off < 0 || off >= len) return -1;
  int jumps = 0;
  while (off < len) {
    const uint8_t b = pkt[off];
    if (b == 0x00) {
      return off + 1;                    // 根标签终止
    }
    if ((b & 0xC0) == 0xC0) {            // 压缩指针 0xC0xx
      if (off + 1 >= len) return -1;
      const int target = (((b & 0x3F) << 8) | pkt[off + 1]);
      if (target >= len) return -1;
      if (++jumps > 16) return -1;       // 防环
      off = target;
      continue;
    }
    // 常规 label：len(1B) + label(len B)
    if (off + 1 + b > len) return -1;
    off += 1 + b;
  }
  return -1;
}

// 跳过 count 条"问题"记录（NAME + QTYPE(2B) + QCLASS(2B)）。
static int skipDnsQuestions(const uint8_t *pkt, int len, int off,
                            uint16_t count) {
  for (uint16_t i = 0; i < count; ++i) {
    const int nameEnd = skipDnsName(pkt, len, off);
    if (nameEnd < 0 || nameEnd + 4 > len) return -1;
    off = nameEnd + 4;
  }
  return off;
}

// 跳过 count 条资源记录（NAME + TYPE + CLASS + TTL + RDLEN + RDATA）。
// Answer/Authority/Additional 段结构一致，共用这个跳过器。
static int skipDnsRecords(const uint8_t *pkt, int len, int off,
                          uint16_t count) {
  for (uint16_t i = 0; i < count; ++i) {
    const int nameEnd = skipDnsName(pkt, len, off);
    if (nameEnd < 0 || nameEnd + 10 > len) return -1;
    const uint16_t rdlen =
        ((uint16_t)pkt[nameEnd + 8] << 8) | pkt[nameEnd + 9];
    off = nameEnd + 10 + rdlen;
    if (off < 0 || off > len) return -1;
  }
  return off;
}

// 在 Answer Section 中查找 A record (TYPE=0x0001, CLASS∈IN, RDLEN=4,
// TTL<=86400*24)。命中则把 IPv4 写回 outIp 并返回 true。
// CLASS 用 (classV & 0x7FFF) == 0x0001，同时接受 0x0001 与 0x8001
// （mDNS cache-flush bit），与实机 response 兼容。
static bool findARecord(const uint8_t *pkt, int len, int off,
                        uint16_t count, IPAddress &outIp) {
  for (uint16_t i = 0; i < count; ++i) {
    const int nameEnd = skipDnsName(pkt, len, off);
    if (nameEnd < 0 || nameEnd + 10 > len) return false;
    const uint16_t type   = ((uint16_t)pkt[nameEnd]     << 8)
                            |  pkt[nameEnd + 1];
    const uint16_t classV = ((uint16_t)pkt[nameEnd + 2] << 8)
                            |  pkt[nameEnd + 3];
    const uint32_t ttl    = ((uint32_t)pkt[nameEnd + 4] << 24)
                            | ((uint32_t)pkt[nameEnd + 5] << 16)
                            | ((uint32_t)pkt[nameEnd + 6] <<  8)
                            |  (uint32_t)pkt[nameEnd + 7];
    const uint16_t rdlen  = ((uint16_t)pkt[nameEnd + 8] << 8)
                            |  pkt[nameEnd + 9];
    const int rdataOff = nameEnd + 10;
    if (rdataOff + rdlen > len) return false;
    if (type == 0x0001 &&
        (classV & 0x7FFF) == 0x0001 &&
        ttl > 0 && ttl <= 86400u * 24u &&
        rdlen == 4) {
      outIp = IPAddress(pkt[rdataOff], pkt[rdataOff + 1],
                        pkt[rdataOff + 2], pkt[rdataOff + 3]);
      return true;
    }
    off = rdataOff + rdlen;
  }
  return false;
}

// ------------------------------------------------------------
// 一次性 mDNS A 查询：向 224.0.0.251:5353 发 UDP 查询，等待
// 首个匹配的 response，返回解析出的 IPv4。
//
// 与 person_detection_ESP32-Camera.cpp Stage 2 (Task Q) 完全
// 同构（那里实机已验证成功解出 192.168.0.10）：
//   TXID   : 16-bit 0xC0FF
//   FLAGS  : 0x0000 (query)
//   QDCOUNT: 1, ANCOUNT/NSCOUNT/ARCOUNT: 0
//   QNAME  : host.local（每段 <len><chars>，最后 0x00 结尾）
//   QTYPE  : A (0x0001)
//   QCLASS : IN (0x0001)，不带 QU bit
//
// Socket 生命周期采用 Task Q 的顺序：
//   1. udp_tx 打开 → 发送 → stop()
//   2. udp_rx_u / udp_rx_m 再打开（不与 udp_tx 并存）
//   3. poll 到 deadline
//   4. 全部 stop()
// 这样避免多 socket 同时 bind 5353 潜在冲突。
// ------------------------------------------------------------
static bool queryMdnsARecord(const char *host,
                             uint32_t timeout_ms,
                             IPAddress &outIp) {
  const size_t host_len = strlen(host);
  if (host_len == 0) {
    Serial.println("[ROBOT] mDNS TX failed: empty host");
    return false;
  }

  // 诊断日志：打印即将查询的完整 FQDN
  char fqdn[80];
  snprintf(fqdn, sizeof(fqdn), "%s.local", host);
  Serial.printf("[ROBOT] mDNS query start: %s\n", fqdn);

  // 100 B 足够容纳 header(12) + QNAME(~50) + QTYPE/QCLASS(4)。
  static uint8_t pkt[100];
  const uint16_t TXID = 0xC0FF;
  pkt[0]  = (TXID >> 8) & 0xFF;
  pkt[1]  = TXID & 0xFF;
  pkt[2]  = 0x00;  // Flags hi: QR=0 QOP=0 AA=0 TC=0 RD=0
  pkt[3]  = 0x00;  // Flags lo: RA=0
  pkt[4]  = 0x00; pkt[5]  = 0x01;  // QDCOUNT = 1
  pkt[6]  = 0x00; pkt[7]  = 0x00;  // ANCOUNT = 0
  pkt[8]  = 0x00; pkt[9]  = 0x00;  // NSCOUNT = 0
  pkt[10] = 0x00; pkt[11] = 0x00;  // ARCOUNT = 0

  size_t p = 12;

  // QNAME: 直接把 host 作为 "esp32-voice-ai.local" 形式整体编码。
  // 关键点：不能先编码 host 再拼 ".local"——那样 ".local" 的首个
  // 字符是 '.'，第一个"段"长度=0，会导致下面的 seg_len==0 检查
  // 立即 return false，还没发出任何 UDP 包（Task R 首次失败根因）。
  //
  // 改为构造临时字符串 "host.local"，用与 Task Q 相同的
  // while (strchr(q, '.')) 循环编码，保证 label 顺序为
  // "esp32-voice-ai" + "local" + 0x00。
  char qname[80];
  snprintf(qname, sizeof(qname), "%s.local", host);
  {
    const char *q = qname;
    const char *dot;
    while ((dot = strchr(q, '.')) != nullptr) {
      const uint8_t len = (uint8_t)(dot - q);
      if (len == 0 || len > 63) {
        Serial.println("[ROBOT] mDNS TX failed: bad QNAME label");
        return false;
      }
      if (p + 1 + len >= sizeof(pkt)) {
        Serial.println("[ROBOT] mDNS TX failed: QNAME overflow");
        return false;
      }
      pkt[p++] = len;
      memcpy(&pkt[p], q, len);
      p += len;
      q = dot + 1;
    }
    // 最后一段
    const uint8_t len = (uint8_t)strlen(q);
    if (len == 0 || len > 63) {
      Serial.println("[ROBOT] mDNS TX failed: bad QNAME tail");
      return false;
    }
    if (p + 1 + len >= sizeof(pkt)) {
      Serial.println("[ROBOT] mDNS TX failed: QNAME overflow");
      return false;
    }
    pkt[p++] = len;
    memcpy(&pkt[p], q, len);
    p += len;
    if (p + 1 >= sizeof(pkt)) {
      Serial.println("[ROBOT] mDNS TX failed: QNAME overflow");
      return false;
    }
    pkt[p++] = 0x00;  // root label terminator
  }
  pkt[p++] = 0x00; pkt[p++] = 0x01;  // QTYPE = A (0x0001)
  pkt[p++] = 0x00; pkt[p++] = 0x01;  // QCLASS = IN (0x0001), no QU bit

  // ---- 发送 socket（Task Q 顺序：先 send 再 stop） ----
  WiFiUDP udp_tx;
  const int tx_bind = udp_tx.begin(5353);
  if (tx_bind != 1) {
    Serial.printf("[ROBOT] mDNS TX failed: bind(ret=%d)\n", tx_bind);
    udp_tx.stop();
    return false;
  }
  const int n_begin = udp_tx.beginPacket("224.0.0.251", 5353);
  if (n_begin <= 0) {
    Serial.printf("[ROBOT] mDNS TX failed: beginPacket(ret=%d)\n",
                  n_begin);
    udp_tx.stop();
    return false;
  }
  const int n_written = (int)udp_tx.write(pkt, p);
  const int n_end     = udp_tx.endPacket();
  Serial.printf("[ROBOT] mDNS TX: %u bytes (begin=%d write=%d end=%d)\n",
                (unsigned)p, n_begin, n_written, n_end);
  udp_tx.stop();

  // ---- 接收 socket（Task Q 顺序：send 完再开 rx） ----
  WiFiUDP udp_rx_u, udp_rx_m;
  const int b_u = udp_rx_u.begin(5353);
  const int b_m = udp_rx_m.beginMulticast(IPAddress(224, 0, 0, 251), 5353);
  const bool rxu_ok = (b_u == 1);
  const bool rxm_ok = (b_m == 1);
  Serial.printf("[ROBOT] mDNS listening: unicast=%s(ret=%d) "
                "multicast=%s(ret=%d)\n",
                rxu_ok ? "OK" : "FAIL", b_u,
                rxm_ok ? "OK" : "FAIL", b_m);
  if (!rxu_ok && !rxm_ok) {
    Serial.println("[ROBOT] mDNS TX failed: no rx socket");
    return false;
  }

  // ---- 等待 response ----
  const uint32_t deadline = millis() + timeout_ms;
  uint8_t rx[512];
  bool got = false;
  bool any_rx = false;
  while (millis() < deadline) {
    int n = 0;
    IPAddress srcIp;
    uint16_t srcPort = 0;
    if (rxu_ok) {
      n = udp_rx_u.parsePacket();
      if (n > 0) {
        srcIp   = udp_rx_u.remoteIP();
        srcPort = udp_rx_u.remotePort();
        if (n > (int)sizeof(rx)) n = (int)sizeof(rx);
        udp_rx_u.read(rx, n);
      }
    }
    if (n <= 0 && rxm_ok) {
      n = udp_rx_m.parsePacket();
      if (n > 0) {
        srcIp   = udp_rx_m.remoteIP();
        srcPort = udp_rx_m.remotePort();
        if (n > (int)sizeof(rx)) n = (int)sizeof(rx);
        udp_rx_m.read(rx, n);
      }
    }
    if (n <= 0) continue;
    any_rx = true;
    Serial.printf("[ROBOT] mDNS RX: %d bytes from %s:%u\n",
                  n, srcIp.toString().c_str(), (unsigned)srcPort);

    if (n < 12) continue;
    const uint16_t r_txid = ((uint16_t)rx[0]  << 8) | rx[1];
    const uint16_t r_qd   = ((uint16_t)rx[4]  << 8) | rx[5];
    const uint16_t r_an   = ((uint16_t)rx[6]  << 8) | rx[7];
    const uint16_t r_ns   = ((uint16_t)rx[8]  << 8) | rx[9];
    const uint16_t r_ar   = ((uint16_t)rx[10] << 8) | rx[11];
    (void)r_txid;  // mDNS 允许 txid=0；仅用 ancount+record 结构判据
    if (r_an == 0) continue;

    int off = 12;
    if (r_qd > 0) {
      off = skipDnsQuestions(rx, n, off, r_qd);
      if (off < 0) {
        Serial.println("[ROBOT] mDNS parse failed: question section");
        continue;
      }
    }
    IPAddress resolved;
    if (findARecord(rx, n, off, r_an, resolved) &&
        resolved != IPAddress(0, 0, 0, 0)) {
      Serial.printf("[ROBOT] mDNS answer: %s\n",
                    resolved.toString().c_str());
      outIp = resolved;
      got = true;
      break;
    }
    // Authority / Additional 段推进游标（本诊断不消费）
    if (r_ns > 0 && off >= 0) {
      off = skipDnsRecords(rx, n, off, r_ns);
    }
    if (r_ar > 0 && off >= 0) {
      off = skipDnsRecords(rx, n, off, r_ar);
    }
  }

  if (!got) {
    Serial.println(any_rx
                       ? "[ROBOT] mDNS parse failed (response but no A)"
                       : "[ROBOT] mDNS timeout");
  }

  // ---- socket 生命周期收尾 ----
  if (rxu_ok) udp_rx_u.stop();
  if (rxm_ok) udp_rx_m.stop();
  return got;
}

// ------------------------------------------------------------
// 通过 mDNS 或固定 IP 获取 ESP32-S3 的目标地址。
// 返回 true 表示 s_cached_ip 已就绪，postEvent() 可直接使用。
//
//   - 若 ROBOT_SERVER_HOST 是 IPv4 literal：一次解析后永久固定，
//     不发 mDNS 查询。
//   - 否则走 raw UDP mDNS A 查询（见 queryMdnsARecord），
//     结果缓存 ROBOT_IP_CACHE_MS。
//
// 单次尝试，失败立刻返回 false，不阻塞 loop()、不重试。
// ------------------------------------------------------------
static bool resolveRobotIp() {
  // 首帧：判定 host 类型，并做一次解析/固化。
  if (!s_ip_ready) {
    if (isIPv4Literal(ROBOT_SERVER_HOST)) {
      IPAddress ip;
      ip.fromString(ROBOT_SERVER_HOST);
      if (ip != IPAddress(0, 0, 0, 0)) {
        s_cached_ip = ip;
        s_cached_ms = millis();
        s_fixed_ip  = true;
        Serial.printf("[ROBOT] using fixed IP: %s\n",
                      ROBOT_SERVER_HOST);
        s_ip_ready = true;
        return true;
      }
      // 极端情况：fromString 通过但结果无效（不该发生）。
      Serial.printf("[ROBOT] invalid fixed IP: %s\n", ROBOT_SERVER_HOST);
      return false;
    }
    // hostname → raw UDP mDNS A 查询
    IPAddress ip = IPAddress(0, 0, 0, 0);
    if (!queryMdnsARecord(ROBOT_SERVER_HOST,
                          ROBOT_MDNS_TIMEOUT_MS, ip) ||
        ip == IPAddress(0, 0, 0, 0)) {
      Serial.printf("[ROBOT] mDNS query failed: %s\n",
                    ROBOT_SERVER_HOST);
      return false;
    }
    s_cached_ip = ip;
    s_cached_ms = millis();
    Serial.printf("[ROBOT] mDNS resolved: %s -> %s\n",
                  ROBOT_SERVER_HOST, ip.toString().c_str());
    s_ip_ready = true;
    return true;
  }

  // 固定 IP 模式：解析结果不会变，永远可用。
  if (s_fixed_ip) {
    return true;
  }

  // mDNS 模式：检查缓存是否过期。
  const uint32_t now = millis();
  if ((now - s_cached_ms) < ROBOT_IP_CACHE_MS) {
    return true;
  }
  IPAddress ip = IPAddress(0, 0, 0, 0);
  if (!queryMdnsARecord(ROBOT_SERVER_HOST,
                        ROBOT_MDNS_TIMEOUT_MS, ip) ||
      ip == IPAddress(0, 0, 0, 0)) {
    Serial.printf("[ROBOT] mDNS query failed: %s\n",
                  ROBOT_SERVER_HOST);
    return false;
  }
  s_cached_ip = ip;
  s_cached_ms = now;
  Serial.printf("[ROBOT] mDNS resolved: %s -> %s\n",
                ROBOT_SERVER_HOST, ip.toString().c_str());
  return true;
}

// ------------------------------------------------------------
// 执行一次 HTTP POST。失败不影响后续检测。
// ------------------------------------------------------------
static void postEvent(const char *event_name) {
  // 打印"要发送什么"
  Serial.printf("[ROBOT] event=%s\n", event_name);

  // 先通过 mDNS 拿到 ESP32-S3 的实际 IP；失败直接返回，
  // 保持原有单次尝试语义，不阻塞主循环。
  if (!resolveRobotIp()) {
    return;
  }
  const String target = s_cached_ip.toString();
  // 日志用「人看得懂」的 URL（省略默认端口），实际连接仍用
  // ROBOT_SERVER_PORT 传给 HTTPClient。
  if (ROBOT_SERVER_PORT == 80) {
    Serial.printf("[ROBOT] POST http://%s%s\n",
                  target.c_str(), ROBOT_EVENT_PATH);
  } else {
    Serial.printf("[ROBOT] POST http://%s:%u%s\n",
                  target.c_str(),
                  static_cast<unsigned>(ROBOT_SERVER_PORT),
                  ROBOT_EVENT_PATH);
  }

  // 构造 JSON body：{"event":"person_detected"}
  char body[64];
  snprintf(body, sizeof(body), "{\"event\":\"%s\"}", event_name);

  WiFiClient client;
  HTTPClient http;
  http.setConnectTimeout(ROBOT_HTTP_TIMEOUT_MS);  // 连接超时
  http.setTimeout(ROBOT_HTTP_TIMEOUT_MS);         // 读取超时

  int code = -1;
  if (!http.begin(client, target.c_str(), ROBOT_SERVER_PORT, ROBOT_EVENT_PATH)) {
    Serial.println("[ROBOT] HTTP request failed (begin)");
    return;
  }
  http.addHeader("Content-Type", "application/json");
  code = http.POST(body);
  http.end();

  if (code > 0) {
    Serial.printf("[ROBOT] HTTP %d\n", code);
  } else {
    Serial.printf("[ROBOT] HTTP request failed (code=%d)\n", code);
  }
}

}  // namespace

Event feed(bool is_person) {
  // ------------------------------------------------------------
  // NO_PERSON：任何人形立即 fire detected，不防抖。
  // ------------------------------------------------------------
  if (s_state == State::NO_PERSON) {
    if (is_person) {
      s_state = State::PERSON_PRESENT;
      s_lost_count = 0;
      Serial.println("[ROBOT] PERSON detected (immediate)");
      postEvent("person_detected");
      return Event::kDetected;
    }
    // 继续 NO_PERSON 且仍无 person：静默。
    return Event::kNone;
  }

  // ------------------------------------------------------------
  // PERSON_PRESENT：稳定态。person 静默；no_person 进入 LOST 候选。
  // ------------------------------------------------------------
  if (s_state == State::PERSON_PRESENT) {
    if (is_person) {
      // 稳定状态，不重复发送 detected。
      return Event::kNone;
    }
    // 首次观察到 no_person，进入 LOST_CANDIDATE 并计为第 1 帧。
    s_state      = State::LOST_CANDIDATE;
    s_lost_count = 1;
    return Event::kNone;
  }

  // ------------------------------------------------------------
  // LOST_CANDIDATE：累计 no_person 帧数；提前见 person 静默回滚。
  // ------------------------------------------------------------
  if (is_person) {
    // 人又回来了：立即恢复 PERSON_PRESENT，不重发 detected。
    s_state      = State::PERSON_PRESENT;
    s_lost_count = 0;
    return Event::kNone;
  }
  s_lost_count += 1;
  if (s_lost_count >= ROBOT_DEBOUNCE_N) {
    const int final_count = s_lost_count;
    s_state      = State::NO_PERSON;
    s_lost_count = 0;
    Serial.printf("[ROBOT] PERSON lost (after %d no_person frames)\n",
                  final_count);
    postEvent("person_lost");
    return Event::kLost;
  }
  return Event::kNone;
}

}  // namespace robot_event
