#pragma once

/**
 * @file bmu_ble.h
 * @brief NimBLE BLE — 3 services GATT (Battery, System, Control) pour BMU.
 *
 * Phase 9 : monitoring temps reel + controle securise via BLE.
 * Les ecritures de controle exigent un appairage par code (lien authentifie).
 */

#include "bmu_protection.h"
#include "bmu_battery_manager.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialise NimBLE, enregistre les 3 services GATT, demarre l'advertising.
 *        Doit etre appele apres bmu_protection_init et bmu_battery_manager_init.
 *
 * @param prot   Contexte protection (pour switch/reset/state)
 * @param mgr    Battery manager (pour Ah, courants)
 * @param nb_ina Nombre de batteries detectees
 * @return ESP_OK ou code erreur
 */
esp_err_t bmu_ble_init(bmu_protection_ctx_t *prot,
                        bmu_battery_manager_t *mgr,
                        uint8_t nb_ina);

/**
 * @brief Nom Bluetooth de ce boîtier, « KXKM-BMU-<nom>-XXXX » (XXXX : adresse
 *        de la puce), au plus max_len caractères. Le nom d'appareil et
 *        l'adresse sont relevés au premier appel : un renommage prend effet au
 *        redémarrage, à l'écran comme dans l'annonce.
 */
void bmu_ble_compose_name(char *out, size_t size, size_t max_len);

/** @brief Met a jour le nombre de batteries apres le scan I2C. */
void bmu_ble_set_nb_ina(uint8_t nb_ina);

/** @brief Retourne true si au moins un client BLE est connecte. */
bool bmu_ble_is_connected(void);

/** @brief Nombre de clients BLE actuellement connectes. */
int bmu_ble_connected_count(void);

/** Avancement de « oublier tous les appareils ». */
typedef enum {
    BMU_BLE_FORGET_IDLE = 0,
    BMU_BLE_FORGET_RUNNING,
    BMU_BLE_FORGET_DONE,
    BMU_BLE_FORGET_FAILED,
} bmu_ble_forget_state_t;

/** État de l'appairage, lu par l'écran. */
typedef struct {
    bool     window_open;
    uint32_t window_remaining_s;
    bool     code_visible; /**< Un code est à saisir sur le téléphone */
    uint32_t code;         /**< 0..999999, à afficher sur 6 chiffres */
    uint8_t  bonds;        /**< Appareils appairés mémorisés */
    uint8_t  failures;     /**< Codes présentés sans succès */
    bool     blocked;      /**< Fenêtre fermée après trop d'échecs */
    bool     refused_other;/**< Une autre demande a été refusée */
    bmu_ble_forget_state_t forget;
} bmu_ble_pairing_status_t;

/**
 * @brief Ouvre la fenêtre d'appairage (CONFIG_BMU_BLE_PAIRING_WINDOW_S).
 *        Hors fenêtre, aucun nouvel appairage ni réappairage n'est accepté.
 *        Appelé depuis l'écran tactile seulement.
 */
esp_err_t bmu_ble_open_pairing_window(void);

void bmu_ble_get_pairing_status(bmu_ble_pairing_status_t *out);

/**
 * @brief Efface toutes les liaisons et coupe les liens en cours, dans une tâche
 *        à part. Avancement dans bmu_ble_pairing_status_t::forget.
 */
esp_err_t bmu_ble_forget_all_start(void);

#ifdef __cplusplus
}
#endif
