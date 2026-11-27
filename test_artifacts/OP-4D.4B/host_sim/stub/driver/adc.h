// ============================================================
// [OP-4D.4B.4] host 仿真专用 driver/adc.h 最小替身
//
// 只声明 mic_adc.cpp 实际使用的类型与符号，字段名与 ESP-IDF
// legacy ADC continuous (adc_digi_*) 保持一致，保证源码原样编译。
// ============================================================
#ifndef HOST_STUB_DRIVER_ADC_H
#define HOST_STUB_DRIVER_ADC_H

#include <cstdint>
#include "esp_err.h"

typedef enum {
    ADC_UNIT_1 = 0,
    ADC_UNIT_2 = 1,
} adc_unit_t;

typedef enum {
    ADC1_CHANNEL_0 = 0,
    ADC1_CHANNEL_1,
    ADC1_CHANNEL_2,
    ADC1_CHANNEL_3,
    ADC1_CHANNEL_4,
    ADC1_CHANNEL_5,
    ADC1_CHANNEL_6,
    ADC1_CHANNEL_7,
    ADC1_CHANNEL_8,
    ADC1_CHANNEL_9,
} adc1_channel_t;

#define ADC1_CH0  ADC1_CHANNEL_0
#define ADC1_CH1  ADC1_CHANNEL_1
#define ADC1_CH9  ADC1_CHANNEL_9

#define ADC_ATTEN_DB_12  3
#define ADC_MAX_VALUE    4095

#define ADC_CONV_SINGLE_UNIT_1  1
#define ADC_DIGI_OUTPUT_FORMAT_TYPE2  2

typedef struct {
    uint8_t atten;
    uint8_t channel;
    uint8_t unit;
    uint8_t bit_width;
} adc_digi_pattern_config_t;

typedef struct {
    uint32_t max_store_buf_size;
    uint32_t conv_num_each_intr;
    uint32_t adc1_chan_mask;
    uint32_t adc2_chan_mask;
} adc_digi_init_config_t;

typedef struct {
    bool conv_limit_en;
    uint32_t conv_limit_num;
    uint32_t pattern_num;
    adc_digi_pattern_config_t *adc_pattern;
    uint32_t sample_freq_hz;
    int conv_mode;
    int format;
} adc_digi_configuration_t;

esp_err_t adc_digi_initialize(const adc_digi_init_config_t *init_config);
esp_err_t adc_digi_controller_configure(const adc_digi_configuration_t *config);
esp_err_t adc_digi_start(void);
esp_err_t adc_digi_stop(void);
esp_err_t adc_digi_deinitialize(void);
esp_err_t adc_digi_read_bytes(uint8_t *buf, uint32_t length_max, uint32_t *out_length,
                              uint32_t timeout_ms);

#endif
