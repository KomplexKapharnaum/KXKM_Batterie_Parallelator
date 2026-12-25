#pragma once

#include "sdkconfig.h"
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ── Kconfig compile-time defaults (inchangé) ──────────────────────── */
#define BMU_MIN_VOLTAGE_MV      CONFIG_BMU_MIN_VOLTAGE_MV
#define BMU_MAX_VOLTAGE_MV      CONFIG_BMU_MAX_VOLTAGE_MV
#define BMU_RETURN_VOLTAGE_MV   CONFIG_BMU_RETURN_VOLTAGE_MV
#define BMU_OV_RETURN_VOLTAGE_MV CONFIG_BMU_OV_RETURN_VOLTAGE_MV
#define BMU_MAX_CURRENT_MA      CONFIG_BMU_MAX_CURRENT_MA
#define BMU_VOLTAGE_DIFF_MV     CONFIG_BMU_VOLTAGE_DIFF_MV
#define BMU_RECONNECT_DELAY_MS  CONFIG_BMU_RECONNECT_DELAY_MS
#define BMU_NB_SWITCH_MAX       CONFIG_BMU_NB_SWITCH_MAX
#define BMU_OVERCURRENT_FACTOR  CONFIG_BMU_OVERCURRENT_FACTOR
#define BMU_LOOP_PERIOD_MS      CONFIG_BMU_LOOP_PERIOD_MS

/* Profil du parc compilé (bmu_chemistry_t est dans bmu_types.h). */
#if defined(CONFIG_BMU_CHEMISTRY_LIION_7S)
#define BMU_CHEMISTRY           BMU_CHEM_LIION_7S
#define BMU_CHEMISTRY_NAME      "Li-ion 7S"
#elif defined(CONFIG_BMU_CHEMISTRY_LIFEPO4_8S)
#define BMU_CHEMISTRY           BMU_CHEM_LIFEPO4_8S
#define BMU_CHEMISTRY_NAME      "LiFePO4 8S"
#else
#error "Chimie du parc non definie (BMU_CHEMISTRY, menuconfig)"
#endif

#define BMU_MAX_BATTERIES       32
#define BMU_MAX_TCA             8

/* ── Limites buffers ───────────────────────────────────────────────── */
#define BMU_CONFIG_NAME_MAX     32

/* ── Init / log ────────────────────────────────────────────────────── */

/**
 * @brief Charge toute la config depuis NVS namespace "bmu".
 *        Si une cle est absente, le defaut Kconfig est conserve.
 *        Appeler UNE FOIS apres bmu_nvs_init().
 */
esp_err_t bmu_config_load(void);

/** Affiche la config courante (runtime, pas Kconfig brut). */
void bmu_config_log(void);

/* ── Device identity ───────────────────────────────────────────────── */
esp_err_t   bmu_config_set_device_name(const char *name);
const char *bmu_config_get_device_name(void);

/* ── Seuils de protection : fixés à la compilation, lecture seule ──── */
void bmu_config_get_thresholds(uint16_t *min_mv, uint16_t *max_mv,
                                uint16_t *max_ma, uint16_t *diff_mv);

/* ── BLE Victron settings ─────────────────────────────────────────── */
#define BMU_CONFIG_BLE_KEY_MAX  33  /* 32 hex chars + NUL */

esp_err_t   bmu_config_set_victron_ble_key(const char *hex_key);
const char *bmu_config_get_victron_ble_key(void);
esp_err_t   bmu_config_set_victron_ble_enabled(bool enabled);
bool        bmu_config_get_victron_ble_enabled(void);

/* Victron device keys (per-MAC AES-128 for Instant Readout decryption) */
#define BMU_CONFIG_VIC_MAX_DEVICES  8
#define BMU_CONFIG_VIC_KEY_LEN      33  /* 32 hex + NUL */
#define BMU_CONFIG_VIC_LABEL_LEN    16

esp_err_t   bmu_config_set_victron_device_key(const uint8_t mac[6], const char *hex_key);
esp_err_t   bmu_config_get_victron_device_key(const uint8_t mac[6], char *hex_key, size_t len);
esp_err_t   bmu_config_del_victron_device_key(const uint8_t mac[6]);
esp_err_t   bmu_config_set_victron_device_label(const uint8_t mac[6], const char *label);
esp_err_t   bmu_config_get_victron_device_label(const uint8_t mac[6], char *label, size_t len);
int         bmu_config_list_victron_devices(uint8_t macs[][6], int max);

/* ── Battery labels (file on /fatfs/batteries.cfg, USB-editable) ───── */
#define BMU_CONFIG_BATLABEL_MAX  9  /* 8 chars + NUL */

esp_err_t   bmu_config_load_battery_labels(void);
esp_err_t   bmu_config_save_battery_labels(void);
esp_err_t   bmu_config_set_battery_label(int idx, const char *label);
const char *bmu_config_get_battery_label(int idx);

#ifdef __cplusplus
}
#endif
