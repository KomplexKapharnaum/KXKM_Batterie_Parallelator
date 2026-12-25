#pragma once
/* The protection stub declares the semaphore functions without C linkage;
 * the bit-bang driver is compiled as C and needs it. */
#include "freertos/FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
#include_next "freertos/semphr.h"
#ifdef __cplusplus
}
#endif
