#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned int UBaseType_t;
#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define portMAX_DELAY 0xFFFFFFFFu
/* Tick à 100 Hz, le défaut ESP-IDF : une durée en ticks passée là où des
 * millisecondes sont attendues se voit (50 ms devient 5). */
#define pdMS_TO_TICKS(ms) ((TickType_t)((ms) / 10))
