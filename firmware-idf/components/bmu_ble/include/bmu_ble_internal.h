#pragma once

/**
 * @file bmu_ble_internal.h
 * @brief Declarations internes partagees entre les fichiers .cpp du composant bmu_ble.
 *        Ne pas inclure depuis l'exterieur du composant.
 */

#include "bmu_protection.h"
#include "bmu_battery_manager.h"
#include "host/ble_gatt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── Accesseurs contexte (definis dans bmu_ble.cpp) ──────────────── */
bmu_protection_ctx_t    *bmu_ble_get_prot(void);
bmu_battery_manager_t   *bmu_ble_get_mgr(void);
uint8_t                  bmu_ble_get_nb_ina(void);

/** Limite de débit des commutations de ce lien (un ON par intervalle). */
bool bmu_ble_switch_rate_ok(uint16_t conn_handle, bool on);

/** Ce qui est publié de l'appairage, lisible sans appairage : ni le code ni
 *  aucune adresse. */
typedef struct {
    bool     window_open;
    uint16_t window_remaining_s;
    uint8_t  failures;  /**< Codes présentés sans succès, dernière fenêtre */
    uint8_t  bonds;     /**< Appareils liés */
    uint8_t  capacity;  /**< Appareils liés au plus */
} bmu_ble_pairing_public_t;

void bmu_ble_get_pairing_public(bmu_ble_pairing_public_t *out);

/** Dernière commande refusée, tous liens confondus. */
typedef struct {
    uint8_t count;   /**< 0 : aucun refus depuis le démarrage ; 255 puis 1 */
    uint8_t cmd;     /**< last_cmd du statut 0x0033, 0xFF si aucune */
    uint8_t channel; /**< 0xFF si aucune */
    uint8_t cause;   /**< BMU_WIRE_REFUSAL_* */
} bmu_ble_refusal_t;

void bmu_ble_control_last_refusal(bmu_ble_refusal_t *out);

/* ── UUID base personnalise KXKM-BMU ─────────────────────────────── */
/* 4b584b4d-xxxx-4b4d-424d-55424c450000
 * Octets en little-endian pour NimBLE ble_uuid128_t                  */
#define BMU_BLE_UUID128_BASE \
    0x00, 0x00, 0x45, 0x4c, 0x42, 0x55, 0x4d, 0x42, \
    0x4d, 0x4b, 0x00, 0x00, 0x4d, 0x4b, 0x58, 0x4b

/* Macro pour construire un UUID 128-bit avec un suffix 16-bit */
#define BMU_BLE_UUID128_DECLARE(suffix_lo, suffix_hi) \
    BLE_UUID128_INIT( \
        0x00, 0x00, 0x45, 0x4c, 0x42, 0x55, 0x4d, 0x42, \
        0x4d, 0x4b, suffix_lo, suffix_hi, 0x4d, 0x4b, 0x58, 0x4b \
    )

/* ── Services GATT (definis dans chaque *_svc.cpp) ───────────────── */
const struct ble_gatt_svc_def *bmu_ble_battery_svc_defs(void);
const struct ble_gatt_svc_def *bmu_ble_system_svc_defs(void);
const struct ble_gatt_svc_def *bmu_ble_control_svc_defs(void);
/** Enregistré après tous les autres : aucun handle existant ne bouge. */
const struct ble_gatt_svc_def *bmu_ble_park_svc_defs(void);

/* ── Timers de notification (demarrage/arret) ────────────────────── */
void bmu_ble_battery_notify_start(void);
void bmu_ble_battery_notify_stop(void);
void bmu_ble_system_notify_start(void);
void bmu_ble_system_notify_stop(void);
void bmu_ble_control_on_subscribe(uint16_t conn, uint16_t attr_handle, bool notify);
void bmu_ble_control_on_disconnect(uint16_t conn);
void bmu_ble_park_notify_start(void);
void bmu_ble_park_notify_stop(void);
/** 0x003E n'est notifiée qu'aux liens authentifiés, par envoi explicite. */
void bmu_ble_park_on_subscribe(uint16_t conn, uint16_t attr_handle, bool notify);
void bmu_ble_park_on_disconnect(uint16_t conn);

#ifdef __cplusplus
}
#endif
