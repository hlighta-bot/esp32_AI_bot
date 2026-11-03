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
============================================================================*/

// ============================================================
// app_camera_init
// 目的：初始化 ESP32-CAM (AI-Thinker) + OV2640 摄像头
// 输入：无（GPIO 常量来自 app_camera_esp.h）
// 输出：0 成功；-1 失败
// 关键修复：
//   1) camera_config_t 必须零初始化 (`= {}`)，否则新版
//      esp32-camera 驱动（v2.x / framework 3.20017.241212+）
//      会读到未定义字段（sccb_i2c_port / fb_location / grab_mode），
//      触发 "Detected camera not supported" / ESP_ERR_NOT_SUPPORTED(0x106)。
//   2) 使用现代字段名 pin_sccb_sda / pin_sccb_scl
//      （旧名 pin_sscb_* 已 deprecated，虽然功能等价，但为避免
//      未来框架升级后彻底移除，切到现代命名）。
//   3) 显式设置 fb_location / grab_mode / sccb_i2c_port。
//   4) 增加初始化前参数打印 + 失败时的错误码解释，便于硬件排查。
// ============================================================

#include "app_camera_esp.h"

static const char *TAG = "app_camera";

int app_camera_init() {
#if CONFIG_CAMERA_MODEL_ESP_EYE
  /* IO13, IO14 is designed for JTAG by default,
   * to use it as generalized input,
   * firstly declair it as pullup input */
  gpio_config_t conf;
  conf.mode = GPIO_MODE_INPUT;
  conf.pull_up_en = GPIO_PULLUP_ENABLE;
  conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
  conf.intr_type = GPIO_INTR_DISABLE;
  conf.pin_bit_mask = 1LL << 13;
  gpio_config(&conf);
  conf.pin_bit_mask = 1LL << 14;
  gpio_config(&conf);
#endif

  // 关键：必须零初始化，否则 sccb_i2c_port/fb_location/grab_mode 为随机值
  camera_config_t config = {};

  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer   = LEDC_TIMER_0;
  config.pin_d0       = Y2_GPIO_NUM;
  config.pin_d1       = Y3_GPIO_NUM;
  config.pin_d2       = Y4_GPIO_NUM;
  config.pin_d3       = Y5_GPIO_NUM;
  config.pin_d4       = Y6_GPIO_NUM;
  config.pin_d5       = Y7_GPIO_NUM;
  config.pin_d6       = Y8_GPIO_NUM;
  config.pin_d7       = Y9_GPIO_NUM;
  config.pin_xclk     = XCLK_GPIO_NUM;
  config.pin_pclk     = PCLK_GPIO_NUM;
  config.pin_vsync    = VSYNC_GPIO_NUM;
  config.pin_href     = HREF_GPIO_NUM;
  // 使用现代字段名（旧名 pin_sscb_* 已 deprecated）
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn     = PWDN_GPIO_NUM;
  config.pin_reset    = -1;  // ESP32-CAM 通常不接 RESET
  // 保守降功耗：从 20 MHz 降到 16 MHz（XCLK_FREQ 宏 = 20000000）
  // 对 QQVGA 灰度图（160x120）采样带宽富余充足，16 MHz 仍能稳定出帧。
  config.xclk_freq_hz = 16000000;
  config.pixel_format = CAMERA_PIXEL_FORMAT;
  config.frame_size   = CAMERA_FRAME_SIZE;
  config.jpeg_quality = 10;
  config.fb_count     = 1;
  // 显式指定缓冲区位置与抓取模式（避免驱动 fallback 到未初始化值）
  config.fb_location   = CAMERA_FB_IN_DRAM;
  config.grab_mode     = CAMERA_GRAB_WHEN_EMPTY;
  // pin_sccb_sda 有效（>=0），不使用已配置好的 I2C port
  config.sccb_i2c_port = -1;

  // ---- 初始化前调试打印 ----
#if CONFIG_CAMERA_MODEL_AI_THINKER
  const char *model = "AI-Thinker (ESP32-CAM)";
#else
  const char *model = "Other";
#endif
  ESP_LOGI(TAG, "=== Camera init params (model=%s) ===", model);
  ESP_LOGI(TAG, "  PWDN=%d  RESET=%d  XCLK=%d  SIOD=%d  SIOC=%d",
           config.pin_pwdn, config.pin_reset, config.pin_xclk,
           config.pin_sccb_sda, config.pin_sccb_scl);
  ESP_LOGI(TAG, "  D7=%d  D6=%d  D5=%d  D4=%d  D3=%d  D2=%d  D1=%d  D0=%d",
           config.pin_d7, config.pin_d6, config.pin_d5, config.pin_d4,
           config.pin_d3, config.pin_d2, config.pin_d1, config.pin_d0);
  ESP_LOGI(TAG, "  VSYNC=%d  HREF=%d  PCLK=%d",
           config.pin_vsync, config.pin_href, config.pin_pclk);
  ESP_LOGI(TAG, "  xclk_freq_hz=%d  fb_count=%u  fb_loc=%d  grab=%d",
           config.xclk_freq_hz, (unsigned)config.fb_count,
           (int)config.fb_location, (int)config.grab_mode);
  ESP_LOGI(TAG, "  pixel_format=%d (0=RGB565,2=YUV422,3=GRAY,4=JPEG,5=RGB888)",
           (int)config.pixel_format);
  ESP_LOGI(TAG, "  frame_size=%d", (int)config.frame_size);

  // camera init
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK) {
    // 详细错误日志：错误码 + 含义 + 关键上下文
    const char *err_msg;
    switch (err) {
      case ESP_ERR_NOT_SUPPORTED:
        err_msg = "NOT_SUPPORTED(0x106) - probe 识别到 sensor ID 但驱动不支持，"
                  "多为 config 未零初始化或 SIOD/SIOC 引脚错误";
        break;
      case ESP_ERR_NOT_FOUND:
        err_msg = "NOT_FOUND(0x105) - 无法与 sensor 通信，"
                  "多为接线/供电/排针接触问题";
        break;
      case ESP_ERR_NO_MEM:
        err_msg = "NO_MEM - 内存不足，无法分配 framebuffer";
        break;
      default:
        err_msg = "other";
        break;
    }
    ESP_LOGE(TAG, "Camera init FAILED: 0x%x (%s)", err, err_msg);
    ESP_LOGE(TAG, "  → 检查: SIOD(GPIO%d) SIOC(GPIO%d) 接线 / OV2640 供电 / 排针接触",
             SIOD_GPIO_NUM, SIOC_GPIO_NUM);
    return -1;
  }

#if CONFIG_CAMERA_VFLIP
  sensor_t *sensor = esp_camera_sensor_get();
  if (sensor) {
    sensor->set_vflip(sensor, 1);
    sensor->set_hmirror(sensor, 1);
  }
#endif

  ESP_LOGI(TAG, "Camera init OK");
  return 0;
}
