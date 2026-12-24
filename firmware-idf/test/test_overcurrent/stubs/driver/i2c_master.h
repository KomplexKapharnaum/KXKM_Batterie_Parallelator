#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
typedef void *i2c_master_bus_handle_t;
typedef void *i2c_master_dev_handle_t;
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t dev, const uint8_t *tx, size_t tx_len, int timeout);
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t dev, const uint8_t *tx, size_t tx_len,
                                      uint8_t *rx, size_t rx_len, int timeout);
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t dev);
#include "freertos/task.h" /* vTaskDelay, comme via ESP-IDF */
