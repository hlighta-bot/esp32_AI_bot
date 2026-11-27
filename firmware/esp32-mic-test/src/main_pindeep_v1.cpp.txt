/*
 * ESP32-S3 引脚级深度诊断固件  PINDEEP v1
 * 目的：区分「模块输出被硬钳到 GND」与「模块未供电/OUT 悬空」，并提供拔插线对比实验
 * 串口：921600  每约 1.5 秒打印一组完整报告
 * 判读方法写在启动横幅里
 */
#include <Arduino.h>

static const int PINS[] = {1, 2, 4, 5};
static const int NPIN = 4;
static const int BURST = 2000;

static void sampleBurst(int pin, uint32_t &avg, int &mn, int &mx, float &acrms, int &span) {
  pinMode(pin, INPUT);
  delay(3);
  uint32_t sum = 0;
  uint64_t sq = 0;
  mn = 4095;
  mx = 0;
  for (int i = 0; i < BURST; i++) {
    int r = analogRead(pin);
    sum += (uint32_t)r;
    sq += (uint64_t)r * (uint64_t)r;
    if (r < mn) mn = r;
    if (r > mx) mx = r;
    delayMicroseconds(120);
  }
  avg = sum / BURST;
  double m = (double)sum / (double)BURST;
  double var = (double)sq / (double)BURST - m * m;
  if (var < 0) var = 0;
  acrms = (float)sqrt(var);
  span = mx - mn;
}

void setup() {
  Serial.begin(921600);
  delay(400);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);
  Serial.println();
  Serial.println("=== PINDEEP v1  (S3 pin-level diag) ===");
  Serial.println("实验: 观测过程中把 OUT 线拔下 / 插回, 对比 GPIO5 三模式读数变化");
  Serial.println("判读: UP=4095  -> 该脚悬空(没有被外部低阻拉低)");
  Serial.println("      UP=0     -> 被低阻钳到 GND");
  Serial.println("      FLOAT 稳定在 0 且 span=0 -> 死钳位(硬短地 or 模块输出级拉死)");
  Serial.println("      FLOAT 稳定在 2000-2200 -> 模块已供电、静默正常输出(1.65V)");
  Serial.println();
}

void loop() {
  Serial.println("---------------- pin report ----------------");
  for (int k = 0; k < NPIN; k++) {
    int pin = PINS[k];
    uint32_t avg;
    int mn, mx, span;
    float ac;
    sampleBurst(pin, avg, mn, mx, ac, span);

    pinMode(pin, INPUT);
    delay(25);
    int vF = analogRead(pin);
    pinMode(pin, INPUT_PULLUP);
    delay(25);
    int vU = analogRead(pin);
    pinMode(pin, INPUT_PULLDOWN);
    delay(25);
    int vD = analogRead(pin);
    pinMode(pin, INPUT);

    char rb[24];
    if (vU >= 4090) {
      snprintf(rb, sizeof(rb), "OPEN");
    } else if (vU <= 5) {
      snprintf(rb, sizeof(rb), "<0.2k");
    } else {
      float r = 45.0f * (float)vU / (4095.0f - (float)vU);
      snprintf(rb, sizeof(rb), "%0.1fk", r);
    }

    Serial.printf("GPIO%-2d avg=%4lu [%4d..%4d] ACrms=%5.1f span=%4d | F=%4d UP=%4d DN=%4d | Rext=%s\n",
                  pin, (unsigned long)avg, mn, mx, ac, span, vF, vU, vD, rb);
  }
  Serial.println("--------------------------------------------");
  delay(1200);
}
