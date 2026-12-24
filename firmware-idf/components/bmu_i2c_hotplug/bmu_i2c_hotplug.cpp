#include "bmu_i2c_hotplug.h"
#include "bmu_i2c.h"
#include "bmu_config.h"
#include "bmu_types.h"
#ifdef CONFIG_BMU_BLE_ENABLED
#include "bmu_ble.h"
#endif
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstring>

static const char *TAG = "HOTPLUG";

static bmu_hotplug_cfg_t   s_cfg = {};
static bmu_hotplug_stats_t s_stats = {};
static TaskHandle_t        s_task = NULL;
static bool                s_initialized = false;
static uint8_t             s_ina_miss[BMU_MAX_BATTERIES];
static uint8_t             s_tca_miss[BMU_MAX_TCA];
/* Configuration relue fausse : voie tenue coupée jusqu'à une relecture juste. */
static bool                s_ina_cfg_bad[BMU_MAX_BATTERIES];
static bool                s_tca_cfg_bad[BMU_MAX_TCA];

esp_err_t bmu_hotplug_init(const bmu_hotplug_cfg_t *cfg)
{
    if (cfg == NULL || cfg->bus == NULL) return ESP_ERR_INVALID_ARG;
    s_cfg = *cfg;
    memset(&s_stats, 0, sizeof(s_stats));
    memset(s_ina_miss, 0, sizeof(s_ina_miss));
    memset(s_tca_miss, 0, sizeof(s_tca_miss));
    memset(s_ina_cfg_bad, 0, sizeof(s_ina_cfg_bad));
    memset(s_tca_cfg_bad, 0, sizeof(s_tca_cfg_bad));
    s_initialized = true;
    ESP_LOGI(TAG, "Hotplug initialized — interval %ds", CONFIG_BMU_I2C_HOTPLUG_INTERVAL_S);
    return ESP_OK;
}

static void hotplug_task(void *pv);

esp_err_t bmu_hotplug_start(void)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;
    if (s_task != NULL) return ESP_ERR_INVALID_STATE;

    BaseType_t ret = xTaskCreate(hotplug_task, "hotplug",
                                 CONFIG_BMU_I2C_HOTPLUG_STACK_SIZE,
                                 NULL, CONFIG_BMU_I2C_HOTPLUG_TASK_PRIORITY,
                                 &s_task);
    return (ret == pdPASS) ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t bmu_hotplug_stop(void)
{
    if (s_task != NULL) {
        vTaskDelete(s_task);
        s_task = NULL;
    }
    return ESP_OK;
}

void bmu_hotplug_get_stats(bmu_hotplug_stats_t *stats)
{
    if (stats) *stats = s_stats;
}

/* ── Differential scan helpers ───────────────────────────────────────
 * Les tableaux sont indexés par adresse (voir bmu_protection.h) : rien n'est
 * jamais tassé. Un sondage raté coupe aussitôt la ou les voies concernées ; le
 * composant n'est déclaré retiré qu'après HOTPLUG_MISS_CONFIRM sondages ratés
 * consécutifs (30 s à l'intervalle par défaut de 10 s), ce qui évite qu'un
 * parasite ne rende la topologie incomplète et ne coupe toutes les voies. */
#define HOTPLUG_MISS_CONFIRM 3
#define INA_SLOTS (INA237_ADDR_MAX - INA237_ADDR_MIN + 1)

static bool probe(uint8_t addr)
{
    return bmu_i2c_probe(s_cfg.bus, addr, 20) == ESP_OK;
}

static bool ina_known(int i)
{
    return i < *s_cfg.nb_ina && s_cfg.ina_devices[i].ready;
}

static bool tca_known(int b)
{
    return b < *s_cfg.nb_tca && s_cfg.tca_devices[b].dev != NULL && !s_cfg.tca_devices[b].lost;
}

/**
 * @brief Probe every known device and update the miss counters.
 * @return false when no device at all answers (bus error: change nothing).
 */
static bool probe_known_devices(void)
{
    bool ina_ok[BMU_MAX_BATTERIES] = {};
    bool tca_ok[BMU_MAX_TCA] = {};
    int total = 0, fails = 0;

    for (int i = 0; i < INA_SLOTS; i++) {
        if (!ina_known(i)) continue;
        /* Yield avant chaque probe pour laisser la boucle protection lire le bus */
        vTaskDelay(pdMS_TO_TICKS(2));
        ina_ok[i] = probe(s_cfg.ina_devices[i].addr);
        total++;
        if (!ina_ok[i]) fails++;
    }
    for (int b = 0; b < BMU_MAX_TCA; b++) {
        if (!tca_known(b)) continue;
        vTaskDelay(pdMS_TO_TICKS(2));
        tca_ok[b] = probe(s_cfg.tca_devices[b].addr);
        total++;
        if (!tca_ok[b]) fails++;
    }

    if (fails > 0 && fails == total) {
        ESP_LOGW(TAG, "ALL %d devices unresponsive — bus error suspected, resetting", total);
        bmu_i2c_record_failure();
        return false;
    }

    for (int i = 0; i < INA_SLOTS; i++) {
        if (!ina_known(i)) continue;
        if (ina_ok[i]) {
            s_ina_miss[i] = 0;
            bmu_i2c_record_success();
        } else if (s_ina_miss[i] < HOTPLUG_MISS_CONFIRM) {
            s_ina_miss[i]++;
            ESP_LOGW(TAG, "INA237 @ 0x%02X: sondage rate %d/%d", s_cfg.ina_devices[i].addr,
                     s_ina_miss[i], HOTPLUG_MISS_CONFIRM);
        }
    }
    for (int b = 0; b < BMU_MAX_TCA; b++) {
        if (!tca_known(b)) continue;
        if (tca_ok[b]) {
            s_tca_miss[b] = 0;
        } else if (s_tca_miss[b] < HOTPLUG_MISS_CONFIRM) {
            s_tca_miss[b]++;
            ESP_LOGW(TAG, "TCA9535 @ 0x%02X: sondage rate %d/%d", s_cfg.tca_devices[b].addr,
                     s_tca_miss[b], HOTPLUG_MISS_CONFIRM);
        }
    }
    return true;
}

/** Cut a channel as soon as its sensor or expander misses one probe or reads
 *  back a wrong configuration. */
static void apply_holds(void)
{
    for (int i = 0; i < *s_cfg.nb_ina; i++) {
        bmu_protection_set_channel_hold(s_cfg.prot, i,
                                        s_ina_miss[i] > 0 || s_tca_miss[i / 4] > 0 ||
                                        s_ina_cfg_bad[i] || s_tca_cfg_bad[i / 4]);
    }
}

/** Seul un écart (ESP_ERR_INVALID_RESPONSE) confirmé par une relecture
 *  immédiate pose le maintien, seule une relecture juste le lève. Une lecture
 *  ratée ne change rien : sondages et santé INA traitent la communication. */
template <typename Verify>
static void judge_config(bool *cfg_bad, Verify verify)
{
    const esp_err_t ret = verify();
    if (ret == ESP_OK) {
        *cfg_bad = false;
    } else if (ret == ESP_ERR_INVALID_RESPONSE && verify() == ESP_ERR_INVALID_RESPONSE) {
        *cfg_bad = true;
    }
}

/** Relit la configuration des composants qui répondent. */
static void verify_known_devices(void)
{
    for (int i = 0; i < INA_SLOTS; i++) {
        if (!ina_known(i) || s_ina_miss[i] > 0) continue;
        vTaskDelay(pdMS_TO_TICKS(2));
        judge_config(&s_ina_cfg_bad[i], [i] { return bmu_ina237_verify_config(&s_cfg.ina_devices[i]); });
    }
    for (int b = 0; b < BMU_MAX_TCA; b++) {
        if (!tca_known(b) || s_tca_miss[b] > 0) continue;
        vTaskDelay(pdMS_TO_TICKS(2));
        judge_config(&s_tca_cfg_bad[b], [b] { return bmu_tca9535_verify_config(&s_cfg.tca_devices[b]); });
    }
}

/** Réécrit la configuration des composants fautifs, voies déjà coupées. La
 *  levée attend la relecture du balayage suivant : l'INA237 a alors refait une
 *  conversion à la bonne échelle. */
static void reconfigure_bad_devices(void)
{
    for (int i = 0; i < INA_SLOTS; i++) {
        if (!s_ina_cfg_bad[i] || !ina_known(i)) continue;
        ESP_LOGE(TAG, "INA237 @ 0x%02X: configuration perdue — voie %d coupée",
                 s_cfg.ina_devices[i].addr, i + 1);
        if (bmu_ina237_reconfigure(&s_cfg.ina_devices[i]) != ESP_OK) {
            ESP_LOGE(TAG, "INA237 @ 0x%02X: reconfiguration refusée", s_cfg.ina_devices[i].addr);
        }
    }
    for (int b = 0; b < BMU_MAX_TCA; b++) {
        if (!s_tca_cfg_bad[b] || !tca_known(b)) continue;
        ESP_LOGE(TAG, "TCA9535 @ 0x%02X: configuration ou sorties fausses — carte %d coupée",
                 s_cfg.tca_devices[b].addr, b);
        if (bmu_tca9535_reconfigure(&s_cfg.tca_devices[b]) != ESP_OK) {
            ESP_LOGE(TAG, "TCA9535 @ 0x%02X: réinitialisation refusée", s_cfg.tca_devices[b].addr);
        }
    }
}

static int remove_gone_ina(void)
{
    int removed = 0;
    for (int i = 0; i < INA_SLOTS; i++) {
        if (s_ina_miss[i] < HOTPLUG_MISS_CONFIRM || !ina_known(i)) continue;
        bmu_ina237_t *slot = &s_cfg.ina_devices[i];
        ESP_LOGW(TAG, "INA237 @ 0x%02X GONE — slot %d left empty", slot->addr, i);
        if (bmu_i2c_lock() != ESP_OK) continue; /* next cycle */
        slot->ready = false;
        if (slot->dev) i2c_master_bus_rm_device(slot->dev);
        memset(slot, 0, sizeof(*slot));
        bmu_i2c_unlock();
        s_ina_miss[i] = 0;
        s_ina_cfg_bad[i] = false;
        bmu_protection_channel_changed(s_cfg.prot, i);
        removed++;
    }
    return removed;
}

/* The handle is kept: a channel whose OFF order was not acknowledged keeps
 * being retried on it. */
static int remove_gone_tca(void)
{
    int removed = 0;
    for (int b = 0; b < BMU_MAX_TCA; b++) {
        if (s_tca_miss[b] < HOTPLUG_MISS_CONFIRM || !tca_known(b)) continue;
        ESP_LOGW(TAG, "TCA9535 @ 0x%02X GONE — board %d lost switch control",
                 s_cfg.tca_devices[b].addr, b);
        s_cfg.tca_devices[b].lost = true;
        s_tca_miss[b] = 0;
        s_tca_cfg_bad[b] = false; /* réinitialisé à son retour */
        for (int ch = 0; ch < BMU_TCA_CHANNELS_PER_DEVICE; ch++) {
            bmu_protection_channel_changed(s_cfg.prot, b * BMU_TCA_CHANNELS_PER_DEVICE + ch);
        }
        removed++;
    }
    return removed;
}

/* Slot counts only grow: an emptied slot stays visible as disconnected. */
static void grow_boards(int boards)
{
    if (boards <= *s_cfg.nb_tca) return;
    const uint8_t nb_tca = (uint8_t)boards;
    const uint8_t nb_ina = (uint8_t)(boards * 4);
    if (s_cfg.nb_ina_mutex && xSemaphoreTake(s_cfg.nb_ina_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        *s_cfg.nb_ina = nb_ina;
        xSemaphoreGive(s_cfg.nb_ina_mutex);
    } else {
        *s_cfg.nb_ina = nb_ina;  /* Fallback si mutex absent (backward compat) */
    }
    *s_cfg.nb_tca = nb_tca;
    bmu_protection_update_topology(s_cfg.prot, nb_ina, nb_tca);
}

/**
 * @brief Scan for INA237 devices on the empty slots.
 */
static int scan_new_ina(void)
{
    int added = 0;

    for (int i = 0; i < INA_SLOTS; i++) {
        if (ina_known(i)) continue;
        const uint8_t addr = (uint8_t)(INA237_ADDR_MIN + i);
        if (!probe(addr)) continue;

        /* Double-probe pour confirmer (eviter faux positifs bruit I2C) */
        vTaskDelay(pdMS_TO_TICKS(50));
        if (!probe(addr)) {
            ESP_LOGD(TAG, "INA237 @ 0x%02X: 1er probe OK, 2e echec — ignore", addr);
            continue;
        }

        bmu_ina237_t dev = {};
        esp_err_t ret = bmu_ina237_init(s_cfg.bus, addr,
                                         INA237_SHUNT_RESISTANCE_UOHM,
                                         INA237_CURRENT_FULL_SCALE_A, &dev);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "INA237 @ 0x%02X probe OK but init failed: %s",
                     addr, esp_err_to_name(ret));
            continue;
        }
        ESP_LOGI(TAG, "NEW INA237 @ 0x%02X → slot %d", addr, i);
        grow_boards(i / 4 + 1);
        /* Voie tenue coupée jusqu'à la fin du balayage : sa carte n'est peut-être
         * pas encore complète. */
        s_cfg.prot->channel_hold[i] = true;
        /* ready en dernier : la tâche de protection lit l'emplacement */
        dev.ready = false;
        s_cfg.ina_devices[i] = dev;
        s_cfg.ina_devices[i].ready = true;
        s_ina_miss[i] = 0;
        bmu_protection_channel_changed(s_cfg.prot, i);
        added++;
    }
    return added;
}

/**
 * @brief Scan for TCA9535 devices on the empty or lost boards.
 */
static int scan_new_tca(void)
{
    int added = 0;

    for (int b = 0; b < BMU_MAX_TCA; b++) {
        if (tca_known(b)) continue;
        const uint8_t addr = (uint8_t)(TCA9535_BASE_ADDR + b);
        if (!probe(addr)) continue;

        /* Double-probe pour confirmer */
        vTaskDelay(pdMS_TO_TICKS(50));
        if (!probe(addr)) {
            ESP_LOGD(TAG, "TCA9535 @ 0x%02X: 1er probe OK, 2e echec — ignore", addr);
            continue;
        }

        bmu_tca9535_handle_t dev = {};
        esp_err_t ret = bmu_tca9535_init(s_cfg.bus, addr, &dev); /* sorties à 0 */
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "TCA9535 @ 0x%02X probe OK but init failed: %s",
                     addr, esp_err_to_name(ret));
            continue;
        }
        if (bmu_i2c_lock() != ESP_OK) {
            i2c_master_bus_rm_device(dev.dev);
            continue;
        }
        if (s_cfg.tca_devices[b].dev) i2c_master_bus_rm_device(s_cfg.tca_devices[b].dev);
        s_cfg.tca_devices[b] = dev;
        bmu_i2c_unlock();
        ESP_LOGI(TAG, "NEW TCA9535 @ 0x%02X → board %d", addr, b);
        grow_boards(b + 1);
        s_tca_miss[b] = 0;
        for (int ch = 0; ch < BMU_TCA_CHANNELS_PER_DEVICE; ch++) {
            bmu_protection_channel_changed(s_cfg.prot, b * BMU_TCA_CHANNELS_PER_DEVICE + ch);
        }
        added++;
    }
    return added;
}

/**
 * @brief Propagate topology change to all dependent subsystems.
 */
static void propagate_topology(uint8_t new_nb_ina, uint8_t new_nb_tca)
{
    bmu_protection_update_topology(s_cfg.prot, new_nb_ina, new_nb_tca);
    bmu_battery_manager_update_nb_ina(s_cfg.mgr, new_nb_ina);

    // Also notify via cmd queue for future decoupling
    if (s_cfg.q_cmd) {
        bmu_cmd_t cmd = {};
        cmd.type = CMD_TOPOLOGY_CHANGED;
        cmd.payload.topology.nb_ina = new_nb_ina;
        cmd.payload.topology.nb_tca = new_nb_tca;
        xQueueSend(s_cfg.q_cmd, &cmd, pdMS_TO_TICKS(100));
    }

#ifdef CONFIG_BMU_BLE_ENABLED
    bmu_ble_set_nb_ina(new_nb_ina);
#endif
}

/* ── One scan cycle ──────────────────────────────────────────────── */
void bmu_hotplug_scan_once(void)
{
    if (!s_initialized) return;

    if (!probe_known_devices()) {
        s_stats.scan_count++;
        return; /* retry next cycle */
    }

    /* Phase 1: cut, then remove devices that stopped responding */
    verify_known_devices();
    apply_holds();
    reconfigure_bad_devices();
    /* Une carte retirée ou revenue est publiée d'un bloc : la validité de la
     * topologie n'est réévaluée qu'à la fin de chaque phase. */
    bmu_protection_topology_update_begin(s_cfg.prot);
    int rm_ina = remove_gone_ina();
    int rm_tca = remove_gone_tca();
    bmu_protection_topology_update_end(s_cfg.prot);

    /* Phase 2: Discover new or returning devices */
    bmu_protection_topology_update_begin(s_cfg.prot);
    int add_tca = scan_new_tca();
    int add_ina = scan_new_ina();
    bmu_protection_topology_update_end(s_cfg.prot);
    apply_holds(); /* libère les voies arrivées pendant ce balayage */

    uint8_t nb_ina = *s_cfg.nb_ina;
    uint8_t nb_tca = *s_cfg.nb_tca;
    const bool topo_ok = bmu_protection_topology_ok(s_cfg.prot);

    /* Phase 3: Propagate any presence change, even with identical counts */
    if (rm_ina + rm_tca + add_ina + add_tca > 0) {
        s_stats.topo_changes++;
        ESP_LOGI(TAG, "Topology change: INA -%d +%d, TCA -%d +%d, valid=%s",
                 rm_ina, add_ina, rm_tca, add_tca, topo_ok ? "YES" : "NO");
        propagate_topology(nb_ina, nb_tca);
    }

    *s_cfg.topology_ok = topo_ok;

    uint8_t present_ina = 0, present_tca = 0;
    for (int i = 0; i < nb_ina; i++) if (ina_known(i)) present_ina++;
    for (int b = 0; b < nb_tca; b++) if (tca_known(b)) present_tca++;
    s_stats.scan_count++;
    s_stats.last_nb_ina = present_ina;
    s_stats.last_nb_tca = present_tca;

    ESP_LOGD(TAG, "Scan #%lu: %d INA, %d TCA (rm=%d+%d, add=%d+%d)",
             (unsigned long)s_stats.scan_count, present_ina, present_tca,
             rm_ina, rm_tca, add_ina, add_tca);
}

/* ── Main hotplug task ───────────────────────────────────────────── */
static void hotplug_task(void *pv)
{
    const TickType_t period = pdMS_TO_TICKS(CONFIG_BMU_I2C_HOTPLUG_INTERVAL_S * 1000);

    ESP_LOGI(TAG, "Hotplug task started — period %ds", CONFIG_BMU_I2C_HOTPLUG_INTERVAL_S);

    for (;;) {
        vTaskDelay(period);
        bmu_hotplug_scan_once();
    }
}
