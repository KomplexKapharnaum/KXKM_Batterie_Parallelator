#pragma once
/* The protection stub has no spinlock: the BLE services take one. Tests are
 * single-threaded, so it is empty. */
#include_next "freertos/FreeRTOS.h"
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m)        ((void)(m))
#define portEXIT_CRITICAL(m)         ((void)(m))
