#pragma once
#include "freertos/FreeRTOS.h"
typedef void *TaskHandle_t;
/* Définie par le test : point où une autre tâche peut s'exécuter. */
void vTaskDelay(TickType_t t);
static inline void vTaskDelete(TaskHandle_t t) { (void)t; }
static inline TickType_t xTaskGetTickCount(void) { return 0; }
static inline void vTaskDelayUntil(TickType_t *w, TickType_t p) { (void)w; (void)p; }
static inline UBaseType_t uxTaskPriorityGet(TaskHandle_t t) { (void)t; return 0; }
static inline BaseType_t xTaskCreate(void (*f)(void *), const char *n, uint32_t s, void *a, UBaseType_t p, TaskHandle_t *h)
{ (void)f; (void)n; (void)s; (void)a; (void)p; (void)h; return pdPASS; }
