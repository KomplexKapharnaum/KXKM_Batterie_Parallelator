#pragma once
#include <stdint.h>
#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
#define GPIO_MODE_INPUT_OUTPUT_OD 7
#define GPIO_PULLUP_ENABLE        1
#define GPIO_PULLDOWN_DISABLE     0
#define GPIO_INTR_DISABLE         0
typedef struct {
    uint64_t pin_bit_mask;
    int mode, pull_up_en, pull_down_en, intr_type;
} gpio_config_t;
esp_err_t gpio_config(const gpio_config_t *cfg);
int gpio_set_level(int pin, uint32_t level);
int gpio_get_level(int pin);
#ifdef __cplusplus
}
#endif
