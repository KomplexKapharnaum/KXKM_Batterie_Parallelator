#pragma once

#include "esp_err.h"
#include "bmu_battery_manager.h"
#include "bmu_protection.h"
#include "bmu_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize TFLite Micro interpreter for SOH prediction.
 * Call once after bmu_battery_manager_init().
 */
esp_err_t bmu_soh_init(void);

/**
 * @brief Take one sample for a battery channel; run the inference when its
 *        60 s window closes.
 *
 * Uses the measurements cached by the protection task and the Ah counters of
 * the battery manager (no I2C access). Must be called once per
 * CONFIG_BMU_SOH_SAMPLE_PERIOD_MS, from a single task.
 *
 * @param mgr   Battery manager (for Ah, INA devices)
 * @param prot  Protection context (for cached V and I)
 * @param idx   Battery channel index (0..nb_ina-1)
 * @return SOH 0.0-1.0 of the last complete window, or -1.0 if not available
 */
float bmu_soh_predict(bmu_battery_manager_t *mgr,
                      bmu_protection_ctx_t *prot,
                      int idx);

/**
 * @brief One sampling step for all batteries. Yields after each inference.
 *        Called by the SOH task.
 */
void bmu_soh_update_all(bmu_battery_manager_t *mgr,
                        bmu_protection_ctx_t *prot,
                        int nb_ina);

/**
 * @brief Start the low-priority task that calls update_all every
 *        CONFIG_BMU_SOH_SAMPLE_PERIOD_MS. Call after bmu_soh_init().
 *        mgr and prot must stay valid for the life of the firmware.
 */
esp_err_t bmu_soh_start_task(bmu_battery_manager_t *mgr,
                             bmu_protection_ctx_t *prot);

/**
 * @brief Get cached SOH value for a battery (from last update_all).
 * @return SOH 0.0-1.0, or -1.0 if not available
 */
float bmu_soh_get_cached(int idx);

#ifdef __cplusplus
}
#endif
