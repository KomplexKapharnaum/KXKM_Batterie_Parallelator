#pragma once
#include "freertos/FreeRTOS.h"
typedef void *QueueHandle_t;
static inline BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t t) { (void)q; (void)item; (void)t; return pdFALSE; }
static inline BaseType_t xQueueOverwrite(QueueHandle_t q, const void *item) { (void)q; (void)item; return pdTRUE; }
static inline BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t t) { (void)q; (void)item; (void)t; return pdTRUE; }
