/**
 * @file main.cpp
 * @brief KXKM BMU — ESP-IDF v5.4 (BOX-3)
 *
 * Init order: bus I2C + coupure aveugle → NVS → Display → BLE → scan I2C
 *             → Protection → SOH → tâche de protection + hotplug
 * Aucun réseau IP : ni WiFi, ni MQTT, ni OTA, ni heure murale (temps depuis
 * le démarrage seulement).
 * I2C hotplug: tache FreeRTOS bmu_i2c_hotplug re-scanne le bus periodiquement.
 * L'absence de sensors I2C ne bloque JAMAIS le boot.
 */
#include "bmu_i2c.h"
#include "bmu_ina237.h"
#include "bmu_tca9535.h"
#include "bmu_protection.h"
#include "bmu_protection_store.h"
#include "bmu_battery_manager.h"
#include "bmu_config.h"
#include "bmu_storage.h"
#include "bmu_ble_victron_gatt.h"
#include "bmu_ble_victron_scan.h"
#include "bmu_display.h"
#include "bmu_ui.h"
#include "bmu_vedirect.h"
#include "bmu_climate.h"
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
#include "bmu_types.h"
#include "bsp/esp-box-3.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <cstring>

/* Le second bus (bit-bang, batteries 17-32) n'est ni mesuré ni coupé par la
 * tâche de protection. */
#if CONFIG_BMU_I2C_BB_ENABLED
#error "CONFIG_BMU_I2C_BB_ENABLED : le second bus I2C bit-bang n'est pas couvert par la protection, le désactiver"
#endif

#define I2C_SCAN_ATTEMPTS 3

static const char *TAG = "MAIN";

// ── Snapshot distribution queues ──
static QueueHandle_t s_q_display  = NULL;
static QueueHandle_t s_q_ble      = NULL;

// ── Command queue → protection ──
static QueueHandle_t s_q_cmd      = NULL;

QueueHandle_t bmu_get_cmd_queue(void) {
    return s_q_cmd;
}

/* ── app_main ──────────────────────────────────────────────────────── */
extern "C" void app_main(void)
{
    ESP_LOGI(TAG, "══════════════════════════════════════════════");
    ESP_LOGI(TAG, "  KXKM BMU — ESP-IDF v5.4 (BOX-3)");
    ESP_LOGI(TAG, "  Free heap: %lu bytes", (unsigned long)esp_get_free_heap_size());
    ESP_LOGI(TAG, "══════════════════════════════════════════════");

    /* ── 0. Bus I2C BMU et coupure à l'aveugle ────────────────────────
     * Avant écran et BLE : après un reboot logiciel les TCA9535 gardent
     * leurs sorties, et les voies restent fermées sans protection.
     * bsp_i2c_init() est idempotent, l'écran le rappelle ensuite. */
    static i2c_master_bus_handle_t i2c_bus = NULL;
    bool i2c_ok = false;
    esp_err_t i2c_ret = bsp_i2c_init();
    if (i2c_ret == ESP_OK) i2c_ret = bmu_i2c_init(&i2c_bus);
    if (i2c_ret == ESP_OK) {
        i2c_ok = true;
        esp_err_t rec_ret = bmu_i2c_bus_recover(); /* device stuck reliquat */
        if (rec_ret != ESP_OK) {
            ESP_LOGW(TAG, "Bus recovery failed: %s — continuing", esp_err_to_name(rec_ret));
        }
        /* Les esclaves derrière l'isolateur peuvent ne pas répondre tout de
         * suite : quelques passes tant que personne n'acquitte. */
        const int acked = bmu_tca9535_blind_all_off_retry(i2c_bus);
        ESP_LOGW(TAG, "Coupure aveugle au démarrage : %d TCA9535 ont acquitté", acked);
    } else {
        ESP_LOGE(TAG, "I2C BMU init failed: %s — coupure aveugle impossible", esp_err_to_name(i2c_ret));
    }

    /* ── 1. NVS + Config runtime ──────────────────────────────────── */
    bmu_nvs_init();
    /* Marqué tout de suite : un redémarrage avant l'init de la protection ne
     * doit pas passer pour un premier démarrage. */
    if (bmu_nvs_was_erased() && bmu_protection_store_mark_lost() != ESP_OK) {
        ESP_LOGE(TAG, "Perte des verrous non mémorisée");
    }
    bmu_config_load();
    bmu_config_log();

    /* ── 1b. Create RTOS queues ─────────────────────────────────────── */
    s_q_display  = xQueueCreate(1, sizeof(bmu_snapshot_t));
    s_q_ble      = xQueueCreate(1, sizeof(bmu_snapshot_t));
    s_q_cmd      = xQueueCreate(8, sizeof(bmu_cmd_t));
    if (!s_q_display || !s_q_ble || !s_q_cmd) {
        ESP_LOGE(TAG, "Failed to create RTOS queues");
        return;
    }
    ESP_LOGI(TAG, "RTOS queues created (snapshot + cmd)");

    /* ── 2. Display EN PREMIER (BSP init I2C_NUM_0 + I2C_NUM_1 dock) */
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

    /* ── 3. BLE ──────────────────────────────────────────────────── */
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

    /* ── 4. Storage ──────────────────────────────────────────────────── */
    bmu_fat_init();     /* internal FAT partition (config files, USB-editable) */
    bmu_usb_msc_init();   /* TinyUSB MSC (if enabled) */
    bmu_config_load_battery_labels();  /* /fatfs/batteries.cfg */
    /* SD externe montee a la demande pour garder un boot propre sans carte. */

    /* ── 5. I2C BMU — NON BLOQUANT ─────────────────────────────────── */
    /* bmu_i2c_init() recupere le handle d'un bus cree par le BSP. Si l'essai
     * du début a échoué, nouvel essai après l'écran. Si ca echoue encore, on
     * continue sans I2C. */
    if (!i2c_ok) {
        i2c_ret = bmu_i2c_init(&i2c_bus);
        if (i2c_ret == ESP_OK) {
            i2c_ok = true;
            const int acked = bmu_tca9535_blind_all_off_retry(i2c_bus);
            ESP_LOGW(TAG, "Coupure aveugle après écran : %d TCA9535 ont acquitté", acked);
        } else {
            ESP_LOGW(TAG, "I2C BMU init failed: %s — running sans sensors", esp_err_to_name(i2c_ret));
        }
    }

    /* ── 6. Scan I2C + init sensors (si bus ok) ──────────────────── */
    static bmu_ina237_t ina[BMU_MAX_BATTERIES] = {};
    static uint8_t nb_ina = 0;
    static SemaphoreHandle_t nb_ina_mutex = xSemaphoreCreateMutex();
    configASSERT(nb_ina_mutex != NULL);
    static bmu_tca9535_handle_t tca[BMU_MAX_TCA] = {};
    static uint8_t nb_tca = 0;
    static bool topology_ok = false;

    if (i2c_ok) {
        /* Le scan diagnostic sert de "warm-up" du bus I2C — sans lui,
         * les esclaves derriere l'ISO1540 ne repondent pas.
         * IMPORTANT: ne pas supprimer ce scan. */
        /* Scan + init avec retry borné — les INA237 derriere l'ISO1540
         * peuvent mettre 1-2s a repondre apres power-on. */
        for (int attempt = 0; attempt < I2C_SCAN_ATTEMPTS; attempt++) {
            if (attempt > 0) {
                ESP_LOGW(TAG, "I2C scan retry %d/%d — attente 500ms", attempt + 1, I2C_SCAN_ATTEMPTS);
                bmu_i2c_bus_recover();
                vTaskDelay(pdMS_TO_TICKS(500));
            }

            int dev_count = bmu_i2c_scan(i2c_bus);
            ESP_LOGI(TAG, "I2C scan: %d devices", dev_count);

            /* Bus reset apres scan pour nettoyer les handles internes */
            bmu_i2c_bus_recover();
            vTaskDelay(pdMS_TO_TICKS(50));

            /* Coupure répétée une fois le bus « réchauffé » */
            bmu_tca9535_blind_all_off(i2c_bus);

            if (dev_count == 0) continue;

            /* Libérer les handles de l'essai précédent avant de rescanner */
            for (int i = 0; i < nb_ina; i++) i2c_master_bus_rm_device(ina[i].dev);
            for (int t = 0; t < nb_tca; t++) i2c_master_bus_rm_device(tca[t].dev);
            memset(ina, 0, sizeof(ina));
            memset(tca, 0, sizeof(tca));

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

    /* ── 6b. Capteur climat AHT30 (apres scan BMU pour eviter la concurrence boot) ── */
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

    /* ── 7. Protection + Battery Manager ───────────────────────────── */
    ESP_ERROR_CHECK(bmu_protection_init(&prot, ina, nb_ina, tca, nb_tca));

    // Wire RTOS queues to protection
    bmu_protection_queues_t prot_queues = {
        .q_display  = s_q_display,
        .q_cloud    = NULL, /* plus de consommateur */
        .q_ble      = s_q_ble,
        .q_cmd      = s_q_cmd,
    };
    bmu_protection_set_queues(&prot, &prot_queues);

    bmu_battery_manager_init(&mgr, ina, nb_ina);
    bmu_ble_set_nb_ina(nb_ina); /* Update BLE after I2C scan */
    /* Même sans capteur au démarrage : le hotplug peut en ajouter. */
    if (i2c_ok && bmu_battery_manager_start(&mgr) != ESP_OK) {
        ESP_LOGE(TAG, "Battery manager task not started");
    }

#if CONFIG_BMU_SOH_ENABLED
    /* Tâche lancée même sans capteur : le hotplug peut en ajouter. */
    esp_err_t soh_ret = bmu_soh_init();
    if (soh_ret == ESP_OK) soh_ret = bmu_soh_start_task(&mgr, &prot);
    if (soh_ret != ESP_OK) {
        ESP_LOGW(TAG, "SOH indisponible : %s", esp_err_to_name(soh_ret));
    }
#endif

#if CONFIG_BMU_RINT_ENABLED
    bmu_rint_set_ctx(&prot);
    /* Mesure à la demande seulement ; la tâche attend, hotplug compris. */
    if (bmu_rint_init() != ESP_OK || bmu_rint_start_task() != ESP_OK) {
        ESP_LOGE(TAG, "R_int task not started");
    }
#endif

    /* Display context: nb_ina_ptr pointe vers prot.nb_ina (live via hotplug) */
    disp_ctx.q_snapshot = s_q_display;
    bmu_display_request_update();

    /* ── 7b. BLE Victron (si enabled) ──────────────────────────────── */
#ifdef CONFIG_BMU_VICTRON_BLE_ENABLED
    bmu_ble_victron_init(&prot, &mgr, nb_ina);
#endif

#ifdef CONFIG_BMU_VIC_SCAN_ENABLED
    bmu_vic_scan_init();
    bmu_vic_scan_start();
    ESP_LOGI(TAG, "Victron BLE scanner started");
#endif

    /* ── 8. VE.Direct ─────────────────────────────────────────────── */
    bmu_vedirect_init();

    ESP_LOGI(TAG, "Init complete — heap: %lu — loop %dms",
             (unsigned long)esp_get_free_heap_size(), BMU_LOOP_PERIOD_MS);

    /* ── 9. Start protection as autonomous FreeRTOS task ───────────── */
    /* Period 200ms = 5 Hz. Always started if I2C bus is OK — the task
     * handles nb_ina=0 and invalid topology internally (iterates 0 to
     * nb_ina-1, gets updated via CMD_TOPOLOGY_CHANGED from hotplug). */
    if (i2c_ok) {
        if (!topology_ok) {
            ESP_LOGW(TAG, "Topology invalid at boot — fail-safe all OFF, task will pick up via hotplug");
            bmu_protection_all_off(&prot);
        }
        const uint32_t prot_period_ms = 200;
        esp_err_t prot_ret = bmu_protection_start_task(&prot, prot_period_ms, 8, 8192);
        if (prot_ret != ESP_OK) {
            ESP_LOGE(TAG, "Protection task NOT started (%s) — toutes voies tenues ouvertes",
                     esp_err_to_name(prot_ret));
            /* Le maintien refuse toute fermeture (écran, BLE, R_int). */
            for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
                bmu_protection_set_channel_hold(&prot, i, true);
            }
            bmu_protection_all_off(&prot);
            bmu_tca9535_blind_all_off(i2c_bus);
        } else {
            ESP_LOGI(TAG, "Protection task launched (period=%lums, prio=8, nb_ina=%d)",
                     (unsigned long)prot_period_ms, nb_ina);

            /* ── 9b. I2C Hotplug, même si rien n'a été trouvé au démarrage.
             * Après la protection : il lève les maintiens qu'il ne motive pas. */
#ifdef CONFIG_BMU_I2C_HOTPLUG_ENABLED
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
            esp_err_t hp_ret = bmu_hotplug_init(&hp_cfg);
            if (hp_ret == ESP_OK) hp_ret = bmu_hotplug_start();
            if (hp_ret == ESP_OK) {
                ESP_LOGI(TAG, "I2C hotplug active — scan every %ds",
                         CONFIG_BMU_I2C_HOTPLUG_INTERVAL_S);
            } else {
                ESP_LOGE(TAG, "I2C hotplug NOT started: %s", esp_err_to_name(hp_ret));
            }
#endif

            /* Small delay to let protection task do its warm-up before display
             * starts reading battery values. */
            vTaskDelay(pdMS_TO_TICKS(1100));
        }
    }

    /* ── 10. Start display updates (AFTER protection is running) ──── */
    bmu_display_start_updates();

    /* Main task: idle loop (protection runs in its own task now) */
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
