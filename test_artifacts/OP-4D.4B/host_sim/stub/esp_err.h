// [OP-4D.4B.4] host 仿真专用 esp_err.h 最小替身
#ifndef HOST_STUB_ESP_ERR_H
#define HOST_STUB_ESP_ERR_H

#include <cstdint>

typedef int esp_err_t;

#define ESP_OK                  0
#define ESP_FAIL                (-1)
#define ESP_ERR_TIMEOUT         0x107
#define ESP_ERR_INVALID_STATE   0x103
#define ESP_ERR_INVALID_ARG     0x102

#endif
