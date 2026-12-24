#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "bmu_config.h"

/*
 * Verrous de la protection conservés d'un démarrage à l'autre, par
 * emplacement (donc par adresse INA237).
 */
#define BMU_PERSIST_VERSION  1
#define BMU_PERSIST_ERROR    0x01  /**< ERROR : acquittement à l'écran */
#define BMU_PERSIST_LOCKED   0x02  /**< Trop de reconnexions */
#define BMU_PERSIST_OFF      0x04  /**< Arrêt demandé par l'opérateur */

typedef struct {
    uint8_t version;
    uint8_t lost;                         /**< NVS effacée : verrous perdus */
    uint8_t fleet_overload;               /**< Surcharge parc non acquittée */
    uint8_t flags[BMU_MAX_BATTERIES];
    uint8_t nb_switch[BMU_MAX_BATTERIES]; /**< Compteur, gardé avec LOCKED */
} bmu_persist_t;

/** ESP_OK : verrous lus. Au tout premier démarrage (espace de noms absent), un
 *  blob vide est écrit comme marqueur. Toute erreur signifie « illisible ou
 *  perdu » : ne rien fermer. */
esp_err_t bmu_protection_store_load(bmu_persist_t *out);
esp_err_t bmu_protection_store_save(const bmu_persist_t *in);

/** La NVS a été effacée : les verrous sont perdus, et le restent au prochain
 *  démarrage tant que bmu_protection_reset_store() n'a pas été demandé. */
esp_err_t bmu_protection_store_mark_lost(void);
