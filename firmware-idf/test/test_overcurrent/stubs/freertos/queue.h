#pragma once
#include <string.h>
#include "freertos/FreeRTOS.h"
/* File FreeRTOS réelle mais sans attente : les tests sont monotâches. */
typedef void *QueueHandle_t;
typedef struct {
    unsigned len, size, head, count;
    unsigned char *data;
} stub_queue_t;
static inline QueueHandle_t xQueueCreate(unsigned len, unsigned size)
{
    stub_queue_t *q = new stub_queue_t{len, size, 0, 0, new unsigned char[len * size]};
    return q;
}
static inline BaseType_t xQueueSend(QueueHandle_t h, const void *item, TickType_t t)
{
    (void)t;
    stub_queue_t *q = static_cast<stub_queue_t *>(h);
    if (q == nullptr || q->count == q->len) return pdFALSE;
    memcpy(q->data + ((q->head + q->count) % q->len) * q->size, item, q->size);
    q->count++;
    return pdTRUE;
}
static inline BaseType_t xQueueReceive(QueueHandle_t h, void *item, TickType_t t)
{
    (void)t;
    stub_queue_t *q = static_cast<stub_queue_t *>(h);
    if (q == nullptr || q->count == 0) return pdFALSE;
    memcpy(item, q->data + q->head * q->size, q->size);
    q->head = (q->head + 1) % q->len;
    q->count--;
    return pdTRUE;
}
/* Comme FreeRTOS : réservé aux files de longueur 1. */
static inline BaseType_t xQueueOverwrite(QueueHandle_t h, const void *item)
{
    stub_queue_t *q = static_cast<stub_queue_t *>(h);
    if (q == nullptr) return pdFALSE;
    q->head = 0;
    q->count = 0;
    return xQueueSend(h, item, 0);
}
