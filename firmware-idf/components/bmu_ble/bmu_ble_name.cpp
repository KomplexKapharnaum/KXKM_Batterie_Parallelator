/**
 * @file bmu_ble_name.cpp
 * @brief Nom Bluetooth unique par boîtier (annonce, GAP, écran).
 */
#include "bmu_ble.h"
#include "bmu_ble_logic.h"
#include "bmu_config.h"

#include "esp_log.h"
#include "esp_mac.h"

#include <cstdio>

void bmu_ble_compose_name(char *out, size_t size, size_t max_len)
{
    static char device[33];
    static uint8_t mac[6];
    static bool read = false;
    if (!read) {
        snprintf(device, sizeof(device), "%s", bmu_config_get_device_name());
        const esp_err_t ret = esp_read_mac(mac, ESP_MAC_BT);
        if (ret != ESP_OK) {
            ESP_LOGE("BLE_NAME", "Adresse de la puce illisible (%s) : nom non unique",
                     esp_err_to_name(ret));
        }
        read = true;
    }
    ble_adv_name(out, size, device, mac, max_len);
}
