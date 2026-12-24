/* Stockage NVS des verrous de la protection. */
#include "bmu_protection_store.h"
#include "nvs.h"
#include <cstring>

#define STORE_NAMESPACE "bmu_prot"
#define STORE_KEY       "latch"

esp_err_t bmu_protection_store_load(bmu_persist_t *out)
{
    memset(out, 0, sizeof(*out));
    out->version = BMU_PERSIST_VERSION;

    nvs_handle_t h;
    esp_err_t ret = nvs_open(STORE_NAMESPACE, NVS_READONLY, &h);
    if (ret == ESP_ERR_NVS_NOT_FOUND) return bmu_protection_store_save(out); /* premier démarrage */
    if (ret != ESP_OK) return ret;

    bmu_persist_t stored = {};
    size_t len = sizeof(stored);
    ret = nvs_get_blob(h, STORE_KEY, &stored, &len);
    nvs_close(h);
    /* Espace de noms présent sans clé : blob perdu. IDF efface un blob au CRC
     * faux et rend NOT_FOUND (nvs_page.cpp, readItem). */
    if (ret == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_INVALID_STATE;
    if (ret != ESP_OK) return ret;
    if (len != sizeof(stored) || stored.version != BMU_PERSIST_VERSION) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (stored.lost) return ESP_ERR_INVALID_STATE;
    *out = stored;
    return ESP_OK;
}

esp_err_t bmu_protection_store_save(const bmu_persist_t *in)
{
    nvs_handle_t h;
    esp_err_t ret = nvs_open(STORE_NAMESPACE, NVS_READWRITE, &h);
    if (ret != ESP_OK) return ret;
    ret = nvs_set_blob(h, STORE_KEY, in, sizeof(*in));
    if (ret == ESP_OK) ret = nvs_commit(h);
    nvs_close(h);
    return ret;
}

esp_err_t bmu_protection_store_mark_lost(void)
{
    bmu_persist_t p = {};
    p.version = BMU_PERSIST_VERSION;
    p.lost = 1;
    return bmu_protection_store_save(&p);
}
