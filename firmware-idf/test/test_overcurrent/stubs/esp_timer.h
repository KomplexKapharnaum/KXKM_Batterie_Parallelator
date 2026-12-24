#pragma once
#include <stdint.h>
int64_t esp_timer_get_time(void);

typedef void *esp_timer_handle_t;
#define ESP_TIMER_TASK 0
typedef struct {
    void (*callback)(void *);
    void *arg;
    int dispatch_method;
    const char *name;
    bool skip_unhandled_events;
} esp_timer_create_args_t;
int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out);
int esp_timer_start_periodic(esp_timer_handle_t timer, uint64_t period_us);
