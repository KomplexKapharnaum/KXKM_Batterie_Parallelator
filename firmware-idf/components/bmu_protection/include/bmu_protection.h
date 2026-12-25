#pragma once

#include "bmu_types.h"
#include "bmu_ina237.h"
#include "bmu_tca9535.h"
#include "bmu_config.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

// bmu_battery_state_t now defined in bmu_types.h

// Queue configuration for snapshot distribution
typedef struct {
    QueueHandle_t q_display;
    QueueHandle_t q_ble;
    QueueHandle_t q_cmd;
} bmu_protection_queues_t;

/** Refermeture R_int laissée à la reconnexion du groupe : fin normale. */
#define BMU_ERR_JOINS_GROUP  0x7B01

/** Résultats de commandes gardés pour les appelants. */
#define BMU_CMD_RESULTS 16

typedef struct {
    bmu_ina237_t         *ina_devices;
    bmu_tca9535_handle_t *tca_devices;
    uint8_t               nb_ina;
    uint8_t               nb_tca;

    SemaphoreHandle_t     state_mutex;
    float                 battery_voltages[BMU_MAX_BATTERIES];
    float                 battery_currents[BMU_MAX_BATTERIES]; /**< Cached current (A) */
    int                   nb_switch[BMU_MAX_BATTERIES];
    int64_t               cut_time_ms[BMU_MAX_BATTERIES];   /**< Dernière coupure */
    bool                  cut_seen[BMU_MAX_BATTERIES];
    bool                  closed[BMU_MAX_BATTERIES];        /**< Sortie fermée ou peut-être fermée */
    bool                  off_unconfirmed[BMU_MAX_BATTERIES];
    bool                  meas_ok[BMU_MAX_BATTERIES];       /**< Dernière mesure lue et retenue */
    bool                  error_latched[BMU_MAX_BATTERIES]; /**< Persistant */
    bool                  locked[BMU_MAX_BATTERIES];        /**< Persistant */
    bool                  operator_off[BMU_MAX_BATTERIES];  /**< Persistant */
    bool                  rint_open[BMU_MAX_BATTERIES];     /**< Ouverte pour une mesure R_int */
    bool                  fleet_overload; /**< Persistant : tout reste ouvert */
    bool                  overload_seen;  /**< Une surcharge non confirmée a eu lieu */
    int64_t               overload_ms;    /**< Date de la dernière non confirmée */
    bool                  overload_reclose[BMU_MAX_BATTERIES]; /**< Refermeture non comptée */
    bool                  was_on[BMU_MAX_BATTERIES];   /**< Commandée ON : sa coupure arme le délai */
    int64_t               off_log_ms[BMU_MAX_BATTERIES]; /**< Dernier journal d'OFF en échec */
    bool                  cut_done;       /**< Une voie a été coupée dans ce cycle */
    int8_t                overload_worst; /**< Voie la plus chargée à la surcharge, -1 */
    uint8_t               close_fail[BMU_MAX_BATTERIES]; /**< Fermetures non confirmées de suite */
    uint32_t              failed_mask;    /**< Fermetures refusées dans ce cycle */
    /* Commandes dont le résultat attend la décision de fin de cycle (bus ouvert) */
    uint32_t              pending_mask;
    uint32_t              pending_was_off; /**< Arrêt demandé avant ce ON, à reposer si refus */
    int64_t               pending_since_ms[BMU_MAX_BATTERIES];
    uint32_t              rint_rejoin;    /**< Réservations R_int rendues à la reconnexion */
    uint32_t              pending_ticket[BMU_MAX_BATTERIES];
    int8_t                deferred;       /**< Voie différée par la commande en cours */
    bool                  store_ok;       /**< Faux : verrous illisibles, rien ne se ferme */
    bool                  store_dirty;
    int64_t               store_retry_ms; /**< Pas de nouvel essai d'écriture avant */
    int64_t               connected_since_ms[BMU_MAX_BATTERIES];
    int64_t               rint_open_ms[BMU_MAX_BATTERIES];
    bool                  removal_confirmed[BMU_MAX_BATTERIES]; /**< Carte retirée déclarée */
    uint32_t              next_ticket;
    struct {
        uint32_t          ticket;
        esp_err_t         result;
        int               count;
        uint8_t           refusal;         /**< bmu_refusal_t, diagnostic */
        uint8_t           refusal_channel; /**< BMU_REFUSAL_NO_CHANNEL sinon */
    } results[BMU_CMD_RESULTS];
    bmu_battery_state_t   battery_state[BMU_MAX_BATTERIES];
    uint8_t               imbalance_count[BMU_MAX_BATTERIES]; /**< Consecutive imbalance cycles */
    uint8_t               v_suspect_count[BMU_MAX_BATTERIES]; /**< Tensions suspectes consécutives */
    bool                  channel_hold[BMU_MAX_BATTERIES];  /**< Sondage hotplug raté : voie tenue coupée */
    uint32_t              topology_seq;     /**< Impair : le hotplug modifie la topologie */
    bool                  topology_held_ok; /**< Verdict servi pendant la modification */
    bmu_device_health_t   ina_health[BMU_MAX_BATTERIES];     /**< Per-INA I2C health score */

    uint32_t              off_fail_count[BMU_MAX_BATTERIES]; /**< Ordres OFF non confirmés */

    bmu_cut_cause_t       cut_cause[BMU_MAX_BATTERIES];
    bool                  return_required[BMU_MAX_BATTERIES]; /**< Coupée pour sous-tension : reconnexion
                                                                   automatique au seuil de retour */
    uint32_t              pending_was_return; /**< Exigence à reposer si le ON différé échoue */
    uint32_t              pending_was_ov;     /**< Idem, retour haut */
    bool                  ov_return_required[BMU_MAX_BATTERIES]; /**< Coupée pour surtension :
                                              reconnexion automatique sous le seuil de retour haut */
    bool                  stray_current[BMU_MAX_BATTERIES];   /**< Passante hors commande :
                                              tenue jusqu'à la confirmation à l'écran (RAM) */
    uint8_t               stray_count[BMU_MAX_BATTERIES];
    uint8_t               quiet_count[BMU_MAX_BATTERIES];     /**< Mesures de suite sous le seuil
                                              de retour, depuis la dernière ouverture */
    int64_t               open_since_ms[BMU_MAX_BATTERIES];   /**< Ouverture confirmée */
    bmu_cut_cause_t       error_cause[BMU_MAX_BATTERIES];     /**< Motif du verrou ERROR (RAM) */
    uint8_t               ov_count[BMU_MAX_BATTERIES];        /**< Cycles en surtension de suite */
    int64_t               ov_since_ms[BMU_MAX_BATTERIES];     /**< Premier de ces cycles */
    uint32_t              uv_check_mask;  /**< Sous-tensions à confirmer par relecture */
    uint32_t              ov_check_mask;  /**< Surtensions à confirmer par relecture */
    uint32_t              charge_lifted;  /**< Exigence de retour levée par une mise en charge */
    uint32_t              explicit_mask;  /**< ON opérateur différés (parmi pending_mask) */
    uint32_t              charge_mask;    /**< Voies d'une mise en charge du parc à fermer */
    int64_t               charge_ms;      /**< Date de cette commande */
    int                   command_count;  /**< Voies concernées par la commande en cours */

    // RTOS task + queue infrastructure
    bmu_protection_queues_t queues;
    uint16_t                cycle_count;
    uint32_t                task_period_ms;
    TaskHandle_t            task_handle;
} bmu_protection_ctx_t;

/** Durée connectée sans coupure qui remet le compteur de reconnexions à zéro. */
#define BMU_SWITCH_COUNT_RESET_MS  (CONFIG_BMU_SWITCH_COUNT_RESET_S * 1000LL)
#define BMU_IMBALANCE_CUT_MV       CONFIG_BMU_IMBALANCE_CUT_MV
#define BMU_DOWNSTREAM_MOHM        CONFIG_BMU_DOWNSTREAM_RESISTANCE_MOHM
#define BMU_OVERLOAD_REPEAT_MS     (CONFIG_BMU_OVERLOAD_REPEAT_S * 1000LL)
#define BMU_CLOSE_FAIL_MAX         3     /**< Au-delà, voie écartée de la sélection */
#define BMU_OFF_LOG_PERIOD_MS      10000 /**< Journal d'un OFF qui échoue toujours */
#define BMU_RINT_OPEN_MAX_MS       20000 /**< Réservation R_int au plus */
#define BMU_RINT_TRANSFER_RATIO    0.8f  /**< Part du seuil réversible après report */
#define BMU_STORE_RETRY_MS         10000 /**< Écart entre essais d'écriture en échec */
#define BMU_CMD_TTL_MS             1000  /**< Échéance d'une commande postée */
#define BMU_STRAY_CURRENT_MA       CONFIG_BMU_STRAY_CURRENT_MA
#define BMU_STRAY_RELEASE_MA       CONFIG_BMU_STRAY_RELEASE_MA
#define BMU_STRAY_CONFIRM_CYCLES   CONFIG_BMU_STRAY_CONFIRM_CYCLES
/** Après une ouverture confirmée, le registre CURRENT peut encore dater
 *  d'avant : une conversion dure 64 × (540 + 540) µs = 69 ms (ADC_CONFIG
 *  0xB903, bmu_ina237.h), il en faut deux. L'ouverture du MOSFET (quelques ms)
 *  est couverte par la marge. */
#define BMU_STRAY_SETTLE_MS        500

/** Au-delà, ERROR sur relecture immédiate, quel que soit le profil : le seuil
 *  unique d'avant les profils de chimie. */
#define BMU_ABS_MAX_VOLTAGE_MV     30000
/** Cycles consécutifs en surtension du profil avant ERROR : une conversion dure
 *  69 ms, chaque cycle de 200 ms en lit une nouvelle. */
#define BMU_OVERVOLTAGE_CONFIRM_CYCLES CONFIG_BMU_OVERVOLTAGE_CONFIRM_CYCLES

/** Durée pendant laquelle les voies d'une mise en charge du parc restent
 *  demandées (délai de reconnexion et attente du groupe). */
#define BMU_CHARGE_WAIT_MS         (2LL * BMU_RECONNECT_DELAY_MS)

#define BMU_IMBALANCE_CONFIRM_CYCLES 3  /**< Cycles d'imbalance avant disconnect */
/** Lectures consécutives avant de croire une tension suspecte : un parasite
 *  observé est isolé, et à 200 ms par cycle la coupure reste sous 0,6 s. */
#define BMU_V_SUSPECT_CONFIRM_CYCLES 3

/*
 * Association capteur ↔ voie, par adresse et non par rang (« adresse
 * TCA_INA.xlsx », specs/03_plan.md:39, hardware/CLAUDE.md) :
 *   emplacement i = INA237 à l'adresse 0x40 + i
 *   carte         = i / 4 = TCA9535 à l'adresse 0x20 + i / 4
 *   voie          = i % 4 (colonne « 1..16 » du tableur)
 * Les tableaux sont indexés par emplacement ; un composant absent laisse le
 * sien vide (INA : ready=false ; TCA : dev=NULL ou lost). nb_tca est le nombre
 * d'emplacements de carte et nb_ina vaut 4 x nb_tca (32 au plus).
 */

/** Range par adresse les composants trouvés (triés, tassés) par les scans. */
void bmu_protection_place_by_address(bmu_ina237_t ina[BMU_MAX_BATTERIES], uint8_t *nb_ina,
                                     bmu_tca9535_handle_t tca[BMU_MAX_TCA], uint8_t *nb_tca);

/** Vrai si chaque carte dont un composant répond a son TCA9535 et ses 4 INA237. */
bool bmu_protection_topology_complete(const bmu_ina237_t *ina, uint8_t nb_ina,
                                      const bmu_tca9535_handle_t *tca, uint8_t nb_tca);
bool bmu_protection_topology_ok(const bmu_protection_ctx_t *ctx);

/** Encadrent une modification des tableaux par le hotplug (seul appelant) :
 *  entre les deux, bmu_protection_topology_ok() rend le verdict d'avant, pour
 *  qu'une carte à moitié publiée ou retirée ne coupe pas les autres. */
void bmu_protection_topology_update_begin(bmu_protection_ctx_t *ctx);
void bmu_protection_topology_update_end(bmu_protection_ctx_t *ctx);

/** Vrai si la voie a son capteur et son TCA9535. */
bool bmu_protection_channel_present(const bmu_protection_ctx_t *ctx, int battery_idx);

/** Tient la voie coupée tant que le hotplug doute de son capteur ou de son TCA. */
void bmu_protection_set_channel_hold(bmu_protection_ctx_t *ctx, int battery_idx, bool hold);

/** Retrait ou retour d'un composant de la voie : coupure et remise à zéro des
 *  mesures. Le compteur de reconnexions et le verrouillage sont conservés. */
void bmu_protection_channel_changed(bmu_protection_ctx_t *ctx, int battery_idx);

/** Fonction « fermeture autorisée » vue d'une reconnexion automatique. */
bool bmu_protection_may_close(bmu_protection_ctx_t *ctx, int battery_idx);

esp_err_t bmu_protection_init(bmu_protection_ctx_t *ctx,
                               bmu_ina237_t *ina, uint8_t nb_ina,
                               bmu_tca9535_handle_t *tca, uint8_t nb_tca);

esp_err_t bmu_protection_all_off(bmu_protection_ctx_t *ctx);

bmu_battery_state_t bmu_protection_get_state(bmu_protection_ctx_t *ctx, int battery_idx);

/** Nombre d'ordres OFF refusés par le TCA9535 sur cette voie depuis le démarrage. */
uint32_t bmu_protection_get_off_fail_count(const bmu_protection_ctx_t *ctx, int battery_idx);

float bmu_protection_get_voltage(bmu_protection_ctx_t *ctx, int battery_idx);
float bmu_protection_get_current(bmu_protection_ctx_t *ctx, int battery_idx);
esp_err_t bmu_protection_get_switch_count(bmu_protection_ctx_t *ctx, int battery_idx,
                                          int *switch_count_out);

/**
 * @brief Update topology counts after hotplug re-scan.
 * Resets state of new battery slots to DISCONNECTED.
 * Must be called with valid nb_ina <= BMU_MAX_BATTERIES and nb_tca <= BMU_MAX_TCA.
 */
esp_err_t bmu_protection_update_topology(bmu_protection_ctx_t *ctx,
                                          uint8_t new_nb_ina,
                                          uint8_t new_nb_tca);

/*
 * La tâche de protection décide seule d'ouvrir ou de fermer un MOSFET. Les
 * trois fonctions qui suivent s'exécutent dans cette tâche : les autres tâches
 * (écran, BLE, R_int) passent par bmu_protection_request() ou _post().
 */

/** ON ou OFF demandé par l'opérateur. OFF persiste jusqu'à un ON accepté. */
esp_err_t bmu_protection_web_switch(bmu_protection_ctx_t *ctx, int battery_idx, bool on);

/** Remise à zéro du compteur et levée de LOCKED (cause disparue). N'acquitte
 *  jamais un ERROR. */
esp_err_t bmu_protection_reset_switch_count(bmu_protection_ctx_t *ctx, int battery_idx);

/** Acquittement d'un ERROR, à l'écran seulement ; refusé si la cause est là. */
esp_err_t bmu_protection_ack_error(bmu_protection_ctx_t *ctx, int battery_idx);

/** Lève tous les LOCKED dont la cause a disparu (ESP_ERR_INVALID_STATE s'il
 *  en reste). Les ERROR ne sont pas concernés. */
esp_err_t bmu_protection_unlock_all(bmu_protection_ctx_t *ctx);

/** La carte de la voie désignée a été retirée : ses voies ne sont plus tenues
 *  pour passantes. Refusé si son TCA9535 ou un de ses INA237 répond. */
esp_err_t bmu_protection_confirm_board_removed(bmu_protection_ctx_t *ctx, int battery_idx);

/** Repart d'une mémoire des verrous saine quand elle est illisible ou perdue. */
esp_err_t bmu_protection_reset_store(bmu_protection_ctx_t *ctx);

/** Acquittement de la surcharge parc, à l'écran seulement. */
esp_err_t bmu_protection_ack_overload(bmu_protection_ctx_t *ctx);
bool bmu_protection_fleet_overload(const bmu_protection_ctx_t *ctx);

/** « Marche forcée terminée », à l'écran seulement : lève les alertes « voie
 *  passante hors commande ». ESP_ERR_INVALID_STATE : aucune alerte, ou une voie
 *  concernée non mesurée ou encore sous courant. */
esp_err_t bmu_protection_end_forced(bmu_protection_ctx_t *ctx);

/** Mise en charge du parc : lève l'exigence du seuil de retour des voies
 *  coupées pour sous-tension et revenues au-dessus de la coupure basse ; la
 *  reconnexion du même cycle ferme le plus grand groupe compatible. *count :
 *  voies concernées. ESP_ERR_NOT_FOUND : aucune ; ESP_ERR_NOT_ALLOWED :
 *  surcharge parc ; ESP_ERR_INVALID_STATE : verrous perdus ou topologie. */
esp_err_t bmu_protection_charge_fleet(bmu_protection_ctx_t *ctx, int *count);

/** Voies concernées par la commande exécutée (mise en charge du parc). */
bool bmu_protection_get_count(bmu_protection_ctx_t *ctx, uint32_t ticket, int *count);

/** Poste une commande ; *ticket (facultatif) sert à lire son résultat. */
esp_err_t bmu_protection_post(bmu_protection_ctx_t *ctx, bmu_cmd_type_t type,
                              uint8_t battery_idx, bool on, uint32_t *ticket);

/** Vrai quand la commande a été exécutée ; son résultat est dans *out. */
bool bmu_protection_get_result(bmu_protection_ctx_t *ctx, uint32_t ticket, esp_err_t *out);

/** Motif du refus d'une commande exécutée et voie concernée, relevés au
 *  moment de la réponse. N'entre dans aucune décision. */
bool bmu_protection_get_refusal(bmu_protection_ctx_t *ctx, uint32_t ticket,
                                bmu_refusal_t *cause, uint8_t *channel);

/** Attend le résultat d'un ticket. ESP_ERR_NOT_FINISHED si la demande est
 *  toujours en attente (bus ouvert), ESP_ERR_TIMEOUT sinon. */
esp_err_t bmu_protection_wait(bmu_protection_ctx_t *ctx, uint32_t ticket, uint32_t timeout_ms);

/** Poste une commande et attend son résultat (ESP_ERR_TIMEOUT sinon ; la
 *  commande reste en file). Jamais depuis la tâche de protection. */
esp_err_t bmu_protection_request(bmu_protection_ctx_t *ctx, bmu_cmd_type_t type,
                                 uint8_t battery_idx, bool on, uint32_t timeout_ms);

/** Un cycle complet : commandes, évaluation de chaque voie, publication. */
void bmu_protection_run_cycle(bmu_protection_ctx_t *ctx);

// ── RTOS queue / task API (Phase 2) ──

esp_err_t bmu_protection_set_queues(bmu_protection_ctx_t *ctx,
                                     const bmu_protection_queues_t *queues);

void bmu_protection_publish_snapshot(bmu_protection_ctx_t *ctx);

void bmu_protection_process_commands(bmu_protection_ctx_t *ctx);

esp_err_t bmu_protection_start_task(bmu_protection_ctx_t *ctx,
                                     uint32_t period_ms,
                                     UBaseType_t priority,
                                     uint32_t stack_size);

#ifdef __cplusplus
}
#endif
