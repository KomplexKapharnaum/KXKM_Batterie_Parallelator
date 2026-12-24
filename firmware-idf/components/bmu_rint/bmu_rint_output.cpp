/**
 * @file bmu_rint_output.cpp
 * @brief Routage de sortie des mesures R_int — journal et NVS.
 *
 * Fonctions publiques (linkées depuis bmu_rint.cpp) :
 *   rint_output_route()       — point d'entrée principal
 *   bmu_rint_nvs_load_cache() — chargement NVS au boot
 *
 * NVS namespace "bmu_rint", clés "rint_0".."rint_N" (blob bmu_rint_result_t).
 */

#include "bmu_rint.h"
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <cstdio>
#include <cstring>

static const char *TAG = "RINT_OUT";

/* ── Constantes ─────────────────────────────────────────────────────────── */
#define NVS_NS_RINT     "bmu_rint"
#define NVS_KEY_FMT     "rint_%u"
#define NVS_KEY_MAX_LEN 16   /* "rint_31\0" */

/* ── Noms des triggers ───────────────────────────────────────────────────── */
static const char *trigger_str(bmu_rint_trigger_t t)
{
    switch (t) {
        case BMU_RINT_TRIGGER_ON_DEMAND:     return "on_demand";
        default:                             return "unknown";
    }
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Persistance NVS
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Sauvegarde un résultat R_int en NVS (blob).
 *
 * Namespace "bmu_rint", clé "rint_N".
 *
 * @param idx    Index batterie.
 * @param result Résultat à sauvegarder.
 */
static void nvs_save_result(uint8_t idx, const bmu_rint_result_t *result)
{
    char key[NVS_KEY_MAX_LEN];
    snprintf(key, sizeof(key), NVS_KEY_FMT, (unsigned)idx);

    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NS_RINT, NVS_READWRITE, &h);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open '%s' failed: %s", NVS_NS_RINT, esp_err_to_name(ret));
        return;
    }

    ret = nvs_set_blob(h, key, result, sizeof(bmu_rint_result_t));
    if (ret == ESP_OK) {
        ret = nvs_commit(h);
    }
    nvs_close(h);

    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS save '%s' failed: %s", key, esp_err_to_name(ret));
    } else {
        ESP_LOGD(TAG, "NVS sauvegarde bat %u OK", (unsigned)idx);
    }
}

/**
 * @brief Charge tous les résultats R_int depuis NVS dans le cache fourni.
 *
 * Appelé au boot avant bmu_rint_init() pour restaurer les dernières mesures.
 *
 * @param cache Tableau de bmu_rint_result_t (taille nb).
 * @param nb    Nombre d'entrées dans le tableau (BMU_MAX_BATTERIES max).
 */
extern "C" void bmu_rint_nvs_load_cache(bmu_rint_result_t *cache, uint8_t nb)
{
    if (cache == NULL || nb == 0) return;

    nvs_handle_t h;
    esp_err_t ret = nvs_open(NVS_NS_RINT, NVS_READONLY, &h);
    if (ret == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "NVS namespace '%s' vide — cache R_int reset", NVS_NS_RINT);
        return;
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open '%s' failed: %s", NVS_NS_RINT, esp_err_to_name(ret));
        return;
    }

    int loaded = 0;
    for (uint8_t i = 0; i < nb; i++) {
        char key[NVS_KEY_MAX_LEN];
        snprintf(key, sizeof(key), NVS_KEY_FMT, (unsigned)i);

        size_t sz = sizeof(bmu_rint_result_t);
        esp_err_t r = nvs_get_blob(h, key, &cache[i], &sz);
        if (r == ESP_OK && sz == sizeof(bmu_rint_result_t)) {
            loaded++;
            ESP_LOGD(TAG, "NVS restore bat %u : R_ohmic=%.1f mΩ valid=%d",
                     (unsigned)i, cache[i].r_ohmic_mohm, (int)cache[i].valid);
        }
        /* Si absent ou taille incorrecte, on laisse l'entrée à zéro (initialisée par memset) */
    }

    nvs_close(h);
    ESP_LOGI(TAG, "NVS R_int : %d/%d entrées restaurées", loaded, (int)nb);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Point d'entrée principal
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * @brief Journalise une mesure R_int et la sauvegarde si elle est valide.
 *
 * L'écran et le BLE lisent le cache via bmu_rint_get_cached().
 */
extern "C" void rint_output_route(uint8_t idx, bmu_rint_trigger_t trigger,
                                  const bmu_rint_result_t *res)
{
    if (res == NULL) return;

    ESP_LOGI(TAG, "Bat %u [%s] R_ohmic=%.1f mΩ R_total=%.1f mΩ valid=%d",
             (unsigned)idx, trigger_str(trigger),
             res->r_ohmic_mohm, res->r_total_mohm, (int)res->valid);

    if (res->valid) nvs_save_result(idx, res);
}
