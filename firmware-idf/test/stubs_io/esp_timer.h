#pragma once
/* Adds what the services need on top of the protection timer stub. */
#include_next "esp_timer.h"
int esp_timer_stop(esp_timer_handle_t timer);
int esp_timer_delete(esp_timer_handle_t timer);
