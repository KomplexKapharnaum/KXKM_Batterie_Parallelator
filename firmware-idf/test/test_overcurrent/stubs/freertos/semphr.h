#pragma once
#include "freertos/FreeRTOS.h"
/* Mutex non récursif avec état : une double prise échoue et se compte.
 * Fonctions définies dans test_overcurrent.cpp. */
typedef void *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateMutex(void);
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t t);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
static inline void vSemaphoreDelete(SemaphoreHandle_t s) { (void)s; }
