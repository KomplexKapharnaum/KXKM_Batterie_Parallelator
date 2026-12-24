/**
 * @file main.cpp
 * @brief KXKM BMU — ESP-IDF v5.4 (BOX-3)
 *
 * Init order: NVS → BSP/Display → WiFi → I2C (non-bloquant) → Protection → Cloud → Web
 * I2C hotplug: tache FreeRTOS bmu_i2c_hotplug re-scanne le bus periodiquement.
 * L'absence de sensors I2C ne bloque JAMAIS le boot.
 */
#include "bmu_i2c.h"
#include "bmu_ina237.h"
#include "bmu_tca9535.h"
#include "bmu_protection.h"
#include "bmu_battery_manager.h"
#include "bmu_config.h"
#include "bmu_wifi.h"
#include "bmu_storage.h"
#include "bmu_mqtt.h"
#include "bmu_influx.h"
#include "bmu_influx_store.h"
#include "bmu_balancer.h"
#include "bmu_ble_victron_gatt.h"
#include "bmu_ble_victron_scan.h"
#include "bmu_sntp.h"
#include "bmu_display.h"
#include "bmu_ui.h"
#include "bmu_vedirect.h"
#include "bmu_climate.h"
#include "bmu_ota.h"
#include "bmu_vrm.h"
#include "bmu_i2c_bitbang.h"
#if CONFIG_BMU_SOH_ENABLED
#include "bmu_soh.h"
#endif
#include "bmu_rint.h"
#ifdef CONFIG_BMU_I2C_HOTPLUG_ENABLED
#include "bmu_i2c_hotplug.h"
#endif
#ifdef CONFIG_BMU_BLE_ENABLED
#include "bmu_ble.h"
#endif
#ifdef CONFIG_BMU_VICTRON_BLE_ENABLED
#include "bmu_ble_victron.h"
#endif
#include "esp_log.h"
#include "esp_spiffs.h"
#include "bmu_types.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <cstdio>
#include <math.h>

static const char *TAG = "MAIN";

// ── Snapshot distribution queues ──
static QueueHandle_t s_q_balancer = NULL;
static QueueHandle_t s_q_display  = NULL;
static QueueHandle_t s_q_cloud    = NULL;
static QueueHandle_t s_q_ble      = NULL;

// ── Command queue → protection ──
static QueueHandle_t s_q_cmd      = NULL;

QueueHandle_t bmu_get_cmd_queue(void) {
    return s_q_cmd;
}

static bool bitbang_bus_conflicts_with_vedirect(void)
{
#if CONFIG_BMU_I2C_BB_ENABLED && defined(CONFIG_BMU_VEDIRECT_ENABLED) && CONFIG_BMU_VEDIRECT_ENABLED
    const int bb_sda = CONFIG_BMU_I2C_BB_SDA_GPIO;
    const int bb_scl = CONFIG_BMU_I2C_BB_SCL_GPIO;
    const int ve_rx = CONFIG_BMU_VEDIRECT_RX_GPIO;
    const int ve_tx = CONFIG_BMU_VEDIRECT_TX_GPIO;
    return ve_rx == bb_sda || ve_rx == bb_scl ||
           (ve_tx >= 0 && (ve_tx == bb_sda || ve_tx == bb_scl));
#else
    return false;
#endif
}

/* ── Cloud telemetry task ──────────────────────────────────────────── */
typedef struct {
    bmu_protection_ctx_t  *prot;
    bmu_battery_manager_t *mgr;
    uint8_t               *nb_ina;   /* pointer — follows hotplug changes */
    QueueHandle_t          q_snapshot;
    SemaphoreHandle_t      nb_ina_mutex;
} cloud_task_ctx_t;

static void cloud_telemetry_task(void *pv)
{
    cloud_task_ctx_t *ctx = (cloud_task_ctx_t *)pv;
    const TickType_t period = pdMS_TO_TICKS(10000);

    ESP_LOGI("CLOUD", "Telemetry task started — period 10s");

    for (;;) {
        vTaskDelay(period);

        // Peek latest snapshot
        bmu_snapshot_t snap;
        if (xQueuePeek(ctx->q_snapshot, &snap, 0) == pdTRUE) {
            // Snapshot available — will use for telemetry in future refactor
        }

#if CONFIG_BMU_SOH_ENABLED
        bmu_soh_update_all(ctx->mgr, ctx->prot, *ctx->nb_ina);
#endif

        if (!bmu_wifi_is_connected()) continue;

#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
        /* Rejouer les données offline si présentes */
        if (bmu_influx_store_has_pending()) {
            int replayed = bmu_influx_store_replay();
            if (replayed > 0) {
                ESP_LOGI("CLOUD", "Replay offline: %d lignes renvoyées", replayed);
            }
        }
#endif

        uint8_t snap_ina = 0;
        if (ctx->nb_ina_mutex && xSemaphoreTake(ctx->nb_ina_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            snap_ina = *ctx->nb_ina;
            xSemaphoreGive(ctx->nb_ina_mutex);
        } else {
            snap_ina = *ctx->nb_ina;
        }
        for (int i = 0; i < snap_ina; i++) {
            float v_mv = bmu_protection_get_voltage(ctx->prot, i);
            float ah_d = bmu_battery_manager_get_ah_discharge(ctx->mgr, i);
            float ah_c = bmu_battery_manager_get_ah_charge(ctx->mgr, i);
            bmu_battery_state_t state = bmu_protection_get_state(ctx->prot, i);

            const char *state_str = "unknown";
            switch (state) {
                case BMU_STATE_CONNECTED:    state_str = "connected"; break;
                case BMU_STATE_DISCONNECTED: state_str = "disconnected"; break;
                case BMU_STATE_RECONNECTING: state_str = "reconnecting"; break;
                case BMU_STATE_ERROR:        state_str = "error"; break;
                case BMU_STATE_LOCKED:       state_str = "locked"; break;
            }

            float i_a = bmu_battery_manager_get_last_current_a(ctx->mgr, i);

            int nb_sw = 0;
            if (bmu_protection_get_switch_count(ctx->prot, i, &nb_sw) != ESP_OK) {
                nb_sw = 0;
            }

            /* Build full payload with health metrics */
            bmu_influx_battery_full_t full = {
                .battery_id    = i,
                .voltage_mv    = v_mv,
                .current_a     = i_a,
                .ah_discharge  = ah_d,
                .ah_charge     = ah_c,
                .state         = state_str,
                .nb_switch     = nb_sw,
                .r_ohmic_mohm  = NAN,
                .r_total_mohm  = NAN,
                .soh_percent   = NAN,
                .balancer_duty = -1,
            };

#if CONFIG_BMU_RINT_ENABLED
            bmu_rint_result_t rint = bmu_rint_get_cached((uint8_t)i);
            if (rint.valid) {
                full.r_ohmic_mohm = rint.r_ohmic_mohm;
                full.r_total_mohm = rint.r_total_mohm;
            }
#endif

#if CONFIG_BMU_SOH_ENABLED
            float soh = bmu_soh_get_cached(i);
            if (soh >= 0) full.soh_percent = soh * 100.0f;
#endif

            if (bmu_balancer_is_off((uint8_t)i)) {
                full.balancer_duty = 0; /* Currently in OFF phase */
            } else {
                int duty = bmu_balancer_get_duty_pct((uint8_t)i);
                if (duty < 100) full.balancer_duty = duty;
            }

#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
            bmu_influx_write_battery_full(&full);
#endif

            /* MQTT — 0-indexed, V en volts, champs optionnels */
            char payload[384];
            int plen = snprintf(payload, sizeof(payload),
                "{\"bat\":%d,\"v\":%.3f,\"i\":%.3f,"
                "\"ah_d\":%.3f,\"ah_c\":%.3f,\"nb_switch\":%d,\"state\":\"%s\"",
                i, v_mv / 1000.0f, i_a, ah_d, ah_c, nb_sw, state_str);

            if (!isnan(full.r_ohmic_mohm)) {
                plen += snprintf(payload + plen, sizeof(payload) - plen,
                    ",\"r_ohm\":%.1f,\"r_tot\":%.1f",
                    full.r_ohmic_mohm, full.r_total_mohm);
            }
            if (!isnan(full.soh_percent)) {
                plen += snprintf(payload + plen, sizeof(payload) - plen,
                    ",\"soh\":%.1f", full.soh_percent);
            }
            if (full.balancer_duty >= 0) {
                plen += snprintf(payload + plen, sizeof(payload) - plen,
                    ",\"bal_duty\":%d", full.balancer_duty);
            }
            snprintf(payload + plen, sizeof(payload) - plen, "}");

            char topic[64];
            snprintf(topic, sizeof(topic), "bmu/%s/battery/%d",
                     bmu_config_get_device_name(), i);  /* 0-indexed */
            bmu_mqtt_publish(topic, payload, 0, 0, false);
        }

        /* ── Climate (AHT30) ── */
        if (bmu_climate_is_available()) {
            float t_c = bmu_climate_get_temperature();
            float h_pct = bmu_climate_get_humidity();
#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
            bmu_influx_write_climate(t_c, h_pct);
#endif

            char clim_payload[96];
            snprintf(clim_payload, sizeof(clim_payload),
                "{\"temp_c\":%.2f,\"humidity\":%.1f}", t_c, h_pct);
            char clim_topic[64];
            snprintf(clim_topic, sizeof(clim_topic), "bmu/%s/climate",
                     bmu_config_get_device_name());
            bmu_mqtt_publish(clim_topic, clim_payload, 0, 0, false);
        }

#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
        bmu_influx_flush();
#endif

        /* ── Solar telemetry ── */
        if (bmu_vedirect_is_connected()) {
            const bmu_vedirect_data_t *sol = bmu_vedirect_get_data();
            if (sol && sol->valid) {
                /* MQTT */
                char solar_payload[192];
                snprintf(solar_payload, sizeof(solar_payload),
                    "{\"vpv\":%.1f,\"ppv\":%u,\"vbat\":%.2f,"
                    "\"ibat\":%.2f,\"cs\":\"%s\",\"yield\":%lu,\"err\":%u}",
                    sol->panel_voltage_v,
                    (unsigned)sol->panel_power_w,
                    sol->battery_voltage_v,
                    sol->battery_current_a,
                    bmu_vedirect_cs_name(sol->charge_state),
                    (unsigned long)sol->yield_today_wh,
                    (unsigned)sol->error_code);
                char solar_topic[64];
                snprintf(solar_topic, sizeof(solar_topic),
                    "bmu/%s/solar", bmu_config_get_device_name());
                bmu_mqtt_publish(solar_topic, solar_payload, 0, 0, false);

#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
                /* InfluxDB */
                char solar_tags[48];
                snprintf(solar_tags, sizeof(solar_tags),
                    "device=%s", bmu_config_get_device_name());
                char solar_fields[128];
                snprintf(solar_fields, sizeof(solar_fields),
                    "vpv=%.1f,ppv=%ui,vbat=%.2f,ibat=%.2f,cs=%ui,yield=%lui",
                    sol->panel_voltage_v,
                    (unsigned)sol->panel_power_w,
                    sol->battery_voltage_v,
                    sol->battery_current_a,
                    (unsigned)sol->charge_state,
                    (unsigned long)sol->yield_today_wh);
                bmu_influx_write("solar", solar_tags, solar_fields, 0);
#endif
            }
        }
    }
}

/* ── SPIFFS init ───────────────────────────────────────────────────── */
static esp_err_t init_spiffs(void)
{
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = "storage",
        .max_files = 5,
        .format_if_mount_failed = true
    };
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    if (ret == ESP_OK) {
        size_t total = 0, used = 0;
        esp_spiffs_info("storage", &total, &used);
        ESP_LOGI(TAG, "SPIFFS: total=%zu used=%zu", total, used);
    } else {
        ESP_LOGW(TAG, "SPIFFS mount failed: %s", esp_err_to_name(ret));
    }
    return ret;
}

/* ── app_main ──────────────────────────────────────────────────────── */
extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "══════════════════════════════════════════════");
    ESP_LOGI(TAG, "  KXKM BMU — ESP-IDF v5.4 (BOX-3)");
    ESP_LOGI(TAG, "  Free heap: %lu bytes", (unsigned long)esp_get_free_heap_size());
    ESP_LOGI(TAG, "══════════════════════════════════════════════");

    /* ── 1. NVS + Config runtime ──────────────────────────────────── */
    bmu_nvs_init();
    bmu_config_load();
    bmu_config_log();

    /* ── 1b. Create RTOS queues ─────────────────────────────────────── */
    s_q_balancer = xQueueCreate(1, sizeof(bmu_snapshot_t));
    s_q_display  = xQueueCreate(1, sizeof(bmu_snapshot_t));
    s_q_cloud    = xQueueCreate(2, sizeof(bmu_snapshot_t));
    s_q_ble      = xQueueCreate(1, sizeof(bmu_snapshot_t));
    s_q_cmd      = xQueueCreate(8, sizeof(bmu_cmd_t));
    if (!s_q_balancer || !s_q_display || !s_q_cloud || !s_q_ble || !s_q_cmd) {
        ESP_LOGE(TAG, "Failed to create RTOS queues");
        return;
    }
    ESP_LOGI(TAG, "RTOS queues created (snapshot + cmd)");

    /* ── 2. SPIFFS (web assets) ────────────────────────────────────── */
    init_spiffs();

    /* ── 3. Display EN PREMIER (BSP init I2C_NUM_0 + I2C_NUM_1 dock) */
    ESP_LOGI(TAG, "Init display...");
    static bmu_protection_ctx_t prot = {};
    static bmu_battery_manager_t mgr = {};
    static bmu_display_ctx_t disp_ctx = { .prot = &prot, .mgr = &mgr, .nb_ina_ptr = &prot.nb_ina };
    esp_err_t disp_ret = bmu_display_init(&disp_ctx);
    if (disp_ret == ESP_OK) {
        ESP_LOGI(TAG, "Display OK");
    } else {
        ESP_LOGW(TAG, "Display init failed: %s — continuing", esp_err_to_name(disp_ret));
    }

    /* ── 4. WiFi+BLE coex (ordre critique) ───────────────────────────── */
    /* Phase 1: WiFi alloc buffers + config STA (PAS de radio)
     * Phase 2: BLE nimble_port_init (controller BT)
     * Phase 3: WiFi start radio — coex BLE/WiFi gère le partage */
    bmu_wifi_init();   /* buffers + config, pas de radio */

#ifdef CONFIG_BMU_BLE_ENABLED
    {
        esp_err_t ble_ret = bmu_ble_init(&prot, &mgr, 0);
        if (ble_ret == ESP_OK) {
            ESP_LOGI(TAG, "BLE active — '%s'", bmu_config_get_device_name());
        } else {
            ESP_LOGW(TAG, "BLE init failed: %s", esp_err_to_name(ble_ret));
        }
    }
#endif

    bmu_wifi_start();  /* lance la radio — BLE déjà init */

    /* ── 5. Storage ──────────────────────────────────────────────────── */
    bmu_fat_init();     /* internal FAT partition (config files, USB-editable) */
    bmu_usb_msc_init();   /* TinyUSB MSC (if enabled) */
    bmu_config_load_battery_labels();  /* /fatfs/batteries.cfg */
    /* SD externe montee a la demande pour garder un boot propre sans carte. */

    /* ── 6. SNTP ───────────────────────────────────────────────────── */
    if (bmu_wifi_is_connected()) {
        bmu_sntp_init();
    }

    /* ── 7. I2C BMU — NON BLOQUANT ─────────────────────────────────── */
    /* Le BSP a deja cree les deux bus I2C dans bsp_display_start().
     * bmu_i2c_init() recupere le handle du bus DOCK (I2C_NUM_1, GPIO40/41).
     * Si ca echoue (pas de pull-ups, pas de dock), on continue sans I2C. */
    i2c_master_bus_handle_t i2c_bus = NULL;
    bool i2c_ok = false;
    esp_err_t i2c_ret = bmu_i2c_init(&i2c_bus);
    if (i2c_ret == ESP_OK) {
        ESP_LOGI(TAG, "I2C BMU bus OK");
        i2c_ok = true;
    } else {
        ESP_LOGW(TAG, "I2C BMU init failed: %s — running sans sensors", esp_err_to_name(i2c_ret));
    }

    /* ── 8. Scan I2C + init sensors (si bus ok) ──────────────────── */
    static bmu_ina237_t ina[BMU_MAX_BATTERIES] = {};
    static uint8_t nb_ina = 0;
    static SemaphoreHandle_t nb_ina_mutex = xSemaphoreCreateMutex();
    configASSERT(nb_ina_mutex != NULL);
    static bmu_tca9535_handle_t tca[BMU_MAX_TCA] = {};
    static uint8_t nb_tca = 0;
    static bool topology_ok = false;

    if (i2c_ok) {
        /* ── 8-pre. Bus recovery preventif (cas device stuck reliquat) ── */
        ESP_LOGI(TAG, "Bus recovery I2C preventif...");
        esp_err_t rec_ret = bmu_i2c_bus_recover();
        if (rec_ret != ESP_OK) {
            ESP_LOGW(TAG, "Bus recovery failed: %s — continuing", esp_err_to_name(rec_ret));
        }
        vTaskDelay(pdMS_TO_TICKS(10));  /* laisser le bus se stabiliser */

        /* Le scan diagnostic sert de "warm-up" du bus I2C — sans lui,
         * les esclaves derriere l'ISO1540 ne repondent pas.
         * IMPORTANT: ne pas supprimer ce scan. */
        /* Scan + init avec retry — les INA237 derriere l'ISO1540
         * peuvent mettre 1-2s a repondre apres power-on. */
        for (int attempt = 0; attempt < 3; attempt++) {
            if (attempt > 0) {
                ESP_LOGW(TAG, "I2C scan retry %d/3 — attente 500ms", attempt + 1);
                i2c_master_bus_reset(i2c_bus);
                vTaskDelay(pdMS_TO_TICKS(500));
            }

            int dev_count = bmu_i2c_scan(i2c_bus);
            ESP_LOGI(TAG, "I2C scan: %d devices", dev_count);

            /* Bus reset apres scan pour nettoyer les handles internes */
            i2c_master_bus_reset(i2c_bus);
            vTaskDelay(pdMS_TO_TICKS(50));

            /* Si le scan diagnostic a trouve tres peu de devices (< 9 = 8 INA + 1 TCA min),
             * le bus est probablement en mauvais etat. On saute les scan_init qui
             * spinent lourdement sur un bus degrade et laisse le hotplug task
             * reessayer en background plus tard (il est plus tolerant). */
            if (dev_count < 9) {
                ESP_LOGW(TAG, "I2C bus degrade (%d/10 devices) — skip scan_init, hotplug prendra le relais", dev_count);
                break;
            }

            bmu_ina237_scan_init(i2c_bus, 2000, INA237_CURRENT_FULL_SCALE_A, ina, &nb_ina);
            ESP_LOGI(TAG, "INA237: %d", nb_ina);

            vTaskDelay(pdMS_TO_TICKS(10));

            bmu_tca9535_scan_init(i2c_bus, tca, BMU_MAX_TCA, &nb_tca);
            ESP_LOGI(TAG, "TCA9535: %d", nb_tca);

            if (nb_ina > 0 && nb_tca > 0) break; /* Tous trouves */
        }
        bmu_ui_debug_set_device_count(nb_ina + nb_tca);
        bmu_ui_debug_log("I2C scan OK");

        /* Chaque capteur et chaque TCA à l'emplacement donné par son adresse ;
         * nb_ina et nb_tca deviennent des nombres d'emplacements. */
        const uint8_t found_ina = nb_ina, found_tca = nb_tca;
        bmu_protection_place_by_address(ina, &nb_ina, tca, &nb_tca);
        topology_ok = bmu_protection_topology_complete(ina, nb_ina, tca, nb_tca);
        if (!topology_ok && (nb_ina > 0 || nb_tca > 0)) {
            ESP_LOGW(TAG, "TOPOLOGY incomplete: %d INA, %d TCA trouves pour %d carte(s)",
                     found_ina, found_tca, nb_tca);
        }
        bmu_ui_debug_set_device_count(nb_ina + nb_tca);
        bmu_ui_debug_log("I2C scan OK");
    }

    /* ── 8a. Capteur climat AHT30 (apres scan BMU pour eviter la concurrence boot) ── */
    if (i2c_ok) {
        esp_err_t clim_ret = bmu_climate_init(i2c_bus);
        if (clim_ret == ESP_OK) {
            ESP_LOGI(TAG, "AHT30 climat OK — T=%.1f°C  H=%.1f%%",
                     bmu_climate_get_temperature(), bmu_climate_get_humidity());
        } else {
            ESP_LOGW(TAG, "AHT30 init failed: %s — pas de capteur climat",
                     esp_err_to_name(clim_ret));
        }
    }

    /* ── 8b. I2C Bus 2 — bit-bang (batteries 17-32) ──────────────────── */
#if CONFIG_BMU_I2C_BB_ENABLED
    static bmu_ina237_bb_t ina_bb[INA237_MAX_DEVICES] = {};
    uint8_t nb_ina_bb = 0;
    static bmu_tca9535_bb_handle_t tca_bb[TCA9535_MAX_DEVICES] = {};
    uint8_t nb_tca_bb = 0;

#if defined(CONFIG_BMU_VEDIRECT_ENABLED) && CONFIG_BMU_VEDIRECT_ENABLED
    if (bitbang_bus_conflicts_with_vedirect()) {
        ESP_LOGW(TAG, "I2C bus 2 skippe: conflit de pins avec VE.Direct "
                      "(BB SDA=%d SCL=%d, VE RX=%d TX=%d)",
                 CONFIG_BMU_I2C_BB_SDA_GPIO,
                 CONFIG_BMU_I2C_BB_SCL_GPIO,
                 CONFIG_BMU_VEDIRECT_RX_GPIO,
                 CONFIG_BMU_VEDIRECT_TX_GPIO);
    } else
#endif
    {
        bmu_i2c_bb_config_t bb_cfg = {
            .sda_gpio = CONFIG_BMU_I2C_BB_SDA_GPIO,
            .scl_gpio = CONFIG_BMU_I2C_BB_SCL_GPIO,
            .freq_hz = CONFIG_BMU_I2C_BB_FREQ_HZ,
        };
        bmu_i2c_bb_handle_t bb_bus = NULL;
        if (bmu_i2c_bb_init(&bb_cfg, &bb_bus) == ESP_OK) {
            ESP_LOGI(TAG, "I2C bus 2 (bit-bang) OK");

            bmu_ina237_bb_scan_init(bb_bus, 2000, INA237_CURRENT_FULL_SCALE_A, ina_bb, &nb_ina_bb);
            ESP_LOGI(TAG, "Bus 2 INA237: %d", nb_ina_bb);

            vTaskDelay(pdMS_TO_TICKS(10));

            bmu_tca9535_bb_scan_init(bb_bus, tca_bb, TCA9535_MAX_DEVICES, &nb_tca_bb);
            ESP_LOGI(TAG, "Bus 2 TCA9535: %d", nb_tca_bb);
        } else {
            ESP_LOGW(TAG, "I2C bus 2 init failed — single bus mode");
        }
    }

    /* Update topology for dual bus */
    {
        bool bus1_ok = (nb_ina == 0 && nb_tca == 0) ||
                       bmu_protection_topology_complete(ina, nb_ina, tca, nb_tca);
        bool bus2_ok = (nb_ina_bb == 0 && nb_tca_bb == 0) || (nb_tca_bb * 4 == nb_ina_bb);
        topology_ok = bus1_ok && bus2_ok;
        if (!topology_ok) {
            ESP_LOGW(TAG, "TOPOLOGY: bus1(%d TCA * 4 != %d INA) bus2(%d TCA * 4 != %d INA)",
                     nb_tca, nb_ina, nb_tca_bb, nb_ina_bb);
        }
    }

    uint8_t total_ina = nb_ina + nb_ina_bb;
    ESP_LOGI(TAG, "Total batteries: %d (%d + %d)", total_ina, nb_ina, nb_ina_bb);
#else
    uint8_t nb_ina_bb = 0;
    uint8_t total_ina = nb_ina;
#endif

    /* ── 9. Protection + Battery Manager ───────────────────────────── */
    ESP_ERROR_CHECK(bmu_protection_init(&prot, ina, nb_ina, tca, nb_tca));

    // Wire RTOS queues to protection
    bmu_protection_queues_t prot_queues = {
        .q_balancer = s_q_balancer,
        .q_display  = s_q_display,
        .q_cloud    = s_q_cloud,
        .q_ble      = s_q_ble,
        .q_cmd      = s_q_cmd,
    };
    bmu_protection_set_queues(&prot, &prot_queues);

    bmu_battery_manager_init(&mgr, ina, nb_ina);
    bmu_ble_set_nb_ina(nb_ina); /* Update BLE after I2C scan */
    if (nb_ina > 0) {
        bmu_battery_manager_start(&mgr);
    }

#if CONFIG_BMU_SOH_ENABLED
    if (bmu_soh_init() == ESP_OK && nb_ina > 0) {
        ESP_LOGI(TAG, "SOH predictor ready — %d batteries", nb_ina);
    }
#endif

#if CONFIG_BMU_RINT_ENABLED
    bmu_rint_set_ctx(&prot);
    bmu_rint_init();
    if (nb_ina > 0) {
        bmu_rint_start_periodic();
    }
#endif

    /* Display context: nb_ina_ptr pointe vers prot.nb_ina (live via hotplug) */
    disp_ctx.q_snapshot = s_q_display;
    bmu_display_request_update();

    /* ── 9c. I2C Hotplug (si bus ok ET devices trouves au boot) ─────── */
#ifdef CONFIG_BMU_I2C_HOTPLUG_ENABLED
    if (i2c_ok && (nb_ina > 0 || nb_tca > 0)) {
        bmu_hotplug_cfg_t hp_cfg = {
            .bus = i2c_bus,
            .ina_devices = ina,
            .tca_devices = tca,
            .nb_ina = &nb_ina,
            .nb_tca = &nb_tca,
            .topology_ok = &topology_ok,
            .prot = &prot,
            .mgr = &mgr,
            .q_cmd = s_q_cmd,
            .nb_ina_mutex = nb_ina_mutex,
        };
        if (bmu_hotplug_init(&hp_cfg) == ESP_OK) {
            bmu_hotplug_start();
            ESP_LOGI(TAG, "I2C hotplug active — scan every %ds",
                     CONFIG_BMU_I2C_HOTPLUG_INTERVAL_S);
        }
    }
#endif

    /* ── 9b. BLE Victron (si enabled) ──────────────────────────────── */
#ifdef CONFIG_BMU_VICTRON_BLE_ENABLED
    bmu_ble_victron_init(&prot, &mgr, nb_ina);
#endif

#ifdef CONFIG_BMU_VIC_SCAN_ENABLED
    bmu_vic_scan_init();
    bmu_vic_scan_start();
    ESP_LOGI(TAG, "Victron BLE scanner started");
#endif

    /* ── 10. Cloud (si WiFi) ───────────────────────────────────────── */
#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
    /* Persistance offline de la voie directe (rejeu à la reconnexion WiFi).
       Uniquement en mode InfluxDB direct ; en MQTT-only il n'y a pas de
       buffer offline (cf. compromis QoS documenté). */
    bmu_influx_store_init();
#endif
    {
        bmu_balancer_config_t bal_cfg = {
            .q_snapshot = s_q_balancer,
            .q_cmd      = s_q_cmd,
        };
        bmu_balancer_init(&bal_cfg);
        bmu_balancer_start_task(3, 3072);
    }
    if (bmu_wifi_is_connected()) {
        bmu_mqtt_init();
#if CONFIG_BMU_INFLUX_DIRECT_ENABLED
        bmu_influx_init();
#endif

        /* Cloud telemetry task — push MQTT + InfluxDB toutes les 10s */
        static cloud_task_ctx_t cloud_ctx = {};
        cloud_ctx.prot = &prot;
        cloud_ctx.mgr = &mgr;
        cloud_ctx.nb_ina = &nb_ina;
        cloud_ctx.q_snapshot = s_q_cloud;
        cloud_ctx.nb_ina_mutex = nb_ina_mutex;
        xTaskCreate(cloud_telemetry_task, "cloud", 4096, &cloud_ctx, 2, NULL);

        /* VRM — publish to Victron cloud */
        bmu_vrm_init(&prot, &mgr, nb_ina);
    }

    /* ── 12. VE.Direct ─────────────────────────────────────────────── */
    bmu_vedirect_init();

    /* ── 13. OTA validation ────────────────────────────────────────── */
    bmu_ota_mark_valid();

    ESP_LOGI(TAG, "Init complete — heap: %lu — loop %dms",
             (unsigned long)esp_get_free_heap_size(), BMU_LOOP_PERIOD_MS);

    /* ── 14. Start protection as autonomous FreeRTOS task ───────────── */
    /* Period 200ms = 5 Hz. Always started if I2C bus is OK — the task
     * handles nb_ina=0 and invalid topology internally (iterates 0 to
     * nb_ina-1, gets updated via CMD_TOPOLOGY_CHANGED from hotplug). */
    if (i2c_ok) {
        if (!topology_ok) {
            ESP_LOGW(TAG, "Topology invalid at boot — fail-safe all OFF, task will pick up via hotplug");
            bmu_protection_all_off(&prot);
        }
        const uint32_t prot_period_ms = 200;
        bmu_protection_start_task(&prot, prot_period_ms, 8, 8192);
        ESP_LOGI(TAG, "Protection task launched (period=%lums, prio=8, nb_ina=%d)",
                 (unsigned long)prot_period_ms, nb_ina);

        /* Small delay to let protection task do its warm-up before display
         * starts reading battery values. */
        vTaskDelay(pdMS_TO_TICKS(1100));
    }

    /* ── 15. Start display updates (AFTER protection is running) ──── */
    bmu_display_start_updates();

    /* Main task: idle loop (protection runs in its own task now) */
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
