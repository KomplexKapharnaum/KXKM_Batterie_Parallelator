#pragma once
#include <stdio.h>
/* Arguments vérifiés par le compilateur, rien n'est imprimé. */
#define ESP_LOG_STUB(tag, ...) do { (void)(tag); if (0) printf(__VA_ARGS__); } while (0)
#define ESP_LOGE(tag, ...) ESP_LOG_STUB(tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) ESP_LOG_STUB(tag, __VA_ARGS__)
#define ESP_LOGI(tag, ...) ESP_LOG_STUB(tag, __VA_ARGS__)
#define ESP_LOGD(tag, ...) ESP_LOG_STUB(tag, __VA_ARGS__)
