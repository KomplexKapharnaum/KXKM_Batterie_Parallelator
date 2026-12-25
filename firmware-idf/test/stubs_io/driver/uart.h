#pragma once
/* Subset of esp_driver_uart used by bmu_vedirect; defined by the test. */
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef int uart_port_t;
#define UART_DATA_8_BITS         3
#define UART_PARITY_DISABLE      0
#define UART_STOP_BITS_1         1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT        0
#define UART_PIN_NO_CHANGE       (-1)
typedef struct {
    int baud_rate, data_bits, parity, stop_bits, flow_ctrl, rx_flow_ctrl_thresh, source_clk;
} uart_config_t;
esp_err_t uart_param_config(uart_port_t port, const uart_config_t *cfg);
esp_err_t uart_set_pin(uart_port_t port, int tx, int rx, int rts, int cts);
esp_err_t uart_driver_install(uart_port_t port, int rx_size, int tx_size, int queue_size, void *queue, int flags);
int uart_read_bytes(uart_port_t port, void *buf, uint32_t length, uint32_t ticks);
