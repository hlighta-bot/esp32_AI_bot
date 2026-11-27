// ============================================================
//  MAX9814 MIC 录音流固件  (esp32-s3-n16r8 / arduino core 2.0.17)
//  GPIO5(ADC1_CH4) -> 环形缓冲 -> 独立任务串口输出
//  计时用 CPU cycle 计数（无锁），避免 micros() 高频调用拖死系统
//  帧格式: AA 55 <uint16 n> <n * uint16 LE, 12bit raw>
// ============================================================
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/ringbuf.h>
#include "driver/adc.h"
#include "xtensa/hal.h"

#define MIC_CHANNEL  ADC1_CHANNEL_4     // GPIO5
#define CPU_MHZ      240
#define TARGET_RATE  12000
#define SERIAL_BAUD  460800
#define RING_SIZE    32768
#define SAMPLES_PER_CHUNK 64

static RingbufHandle_t s_ring = NULL;

static inline int32_t cyc() {
  return (int32_t)xthal_get_ccount();
}

// ---------- 采样任务：按 cycle 绝对时间表取点 ----------
static void sampleTask(void *arg) {
  const int32_t period_cyc = (int32_t)((CPU_MHZ * 1000000L) / TARGET_RATE);
  uint16_t chunk[SAMPLES_PER_CHUNK];
  int bi = 0;
  int32_t next = cyc() + period_cyc;

  for (;;) {
    while ((int32_t)(cyc() - next) < 0) {
    }
    chunk[bi++] = (uint16_t)adc1_get_raw(MIC_CHANNEL);
    next += period_cyc;

    if (bi >= SAMPLES_PER_CHUNK) {
      xRingbufferSend(s_ring, chunk, (size_t)bi * 2, 0);
      bi = 0;
    }

    // 落后超过 8 个周期则重新对齐，防止越拖越远
    if ((int32_t)(cyc() - next) > (int32_t)(period_cyc * 8)) {
      next = cyc() + period_cyc;
    }
  }
}

// ---------- 发送任务 ----------
static void txTask(void *arg) {
  for (;;) {
    size_t len = 0;
    uint8_t *data = (uint8_t *)xRingbufferReceive(s_ring, &len, portMAX_DELAY);
    if (data == NULL) continue;

    size_t pos = 0;
    while (pos < len) {
      size_t chunk = len - pos;
      if (chunk > 1024) chunk = 1024;
      chunk &= ~((size_t)1);
      if (chunk == 0) break;
      uint16_t n = (uint16_t)(chunk / 2);
      uint8_t hdr[4];
      hdr[0] = 0xAA;
      hdr[1] = 0x55;
      hdr[2] = (uint8_t)(n & 0xFF);
      hdr[3] = (uint8_t)(n >> 8);
      Serial.write(hdr, 4);
      Serial.write(data + pos, chunk);
      pos += chunk;
    }
    vRingbufferReturnItem(s_ring, data);
  }
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  delay(400);

  analogReadResolution(12);
  adc1_config_width(ADC_WIDTH_BIT_12);
  adc1_config_channel_atten(MIC_CHANNEL, ADC_ATTEN_DB_11);

  delay(30);
  uint32_t sum = 0;
  for (int i = 0; i < 64; i++) sum += adc1_get_raw(MIC_CHANNEL);
  Serial.print("[1] avg=");
  Serial.print(sum / 64);

  int32_t c0 = cyc();
  for (int i = 0; i < 2000; i++) (void)adc1_get_raw(MIC_CHANNEL);
  int32_t dc = cyc() - c0;
  Serial.print("  adc_us=");
  Serial.println((float)dc / (2000.0f * CPU_MHZ));

  s_ring = xRingbufferCreate(RING_SIZE, RINGBUF_TYPE_BYTEBUF);
  if (s_ring == NULL) {
    Serial.println("[!] ringbuf fail");
    while (1) { delay(1000); }
  }

  Serial.println("MICSTREAM v5 rate=12000 bits=12 gpio5");
  Serial.println("READY");
  delay(30);

  disableCore1WDT();
  xTaskCreatePinnedToCore(txTask, "tx", 4096, NULL, 3, NULL, 0);
  xTaskCreatePinnedToCore(sampleTask, "sample", 4096, NULL, 5, NULL, 1);
}

void loop() {
  delay(1000);
}
