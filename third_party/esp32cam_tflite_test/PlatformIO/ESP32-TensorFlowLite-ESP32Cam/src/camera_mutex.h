// ============================================================
// camera_mutex.h · ESP32-CAM 全局摄像头互斥锁
//
// 目的:
//   让 image_provider.cpp 的 capture_image()（推理热路径）和
//   web_server.cpp 的 capture_handler / stream_handler（HTTP）
//   都能访问同一个 SemaphoreHandle_t。避免两个 .cpp 各自
//   xSemaphoreCreateMutex() 建独立锁，形同虚设。
//
// 使用方式:
//   #include "camera_mutex.h"
//   ...
//   cameraMutexLock();
//   s = esp_camera_fb_get();  // ... 用 s
//   esp_camera_fb_return(s);
//   cameraMutexUnlock();
//
// 关键点:
//   - 使用 xSemaphoreCreateMutex()（优先级继承），防止
//     低优先级 task 持锁 → 高优先级 task 等待 → 中间人抢占的优先级反转
//   - 全局 static + 懒初始化：调用方无需关心初始化时机
//   - FreeRTOS 保证 xSemaphoreCreateMutex() 线程安全
// ============================================================
#ifndef CAMERA_MUTEX_H
#define CAMERA_MUTEX_H

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

// 懒初始化: 首次调用返回同一个 SemaphoreHandle_t
static inline SemaphoreHandle_t cameraMutexEnsure() {
  static SemaphoreHandle_t s_m = NULL;
  if (s_m == NULL) {
    s_m = xSemaphoreCreateMutex();
  }
  return s_m;
}

// 便利封装
static inline void cameraMutexLock() {
  xSemaphoreTake(cameraMutexEnsure(), portMAX_DELAY);
}
static inline void cameraMutexUnlock() {
  xSemaphoreGive(cameraMutexEnsure());
}

#endif  // CAMERA_MUTEX_H
