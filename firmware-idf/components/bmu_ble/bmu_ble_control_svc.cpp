/**
 * @file bmu_ble_control_svc.cpp
 * @brief Service GATT Control — switch, reset, config (WRITE + appairage requis).
 *
 * Toutes les ecritures necessitent un lien authentifie (appairage par code,
 * BLE_GATT_CHR_F_WRITE_AUTHEN) et une cle de 16 octets.
 * UUIDs : Service 0x0003, Chars 0x0030..0x0038.
 */
#include "sdkconfig.h"

#if CONFIG_BMU_BLE_ENABLED

#include "bmu_ble_internal.h"
#include "bmu_ble_logic.h"
#include "bmu_ble_wire.h"
#include "bmu_protection.h"
#include "bmu_config.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/ble_gatt.h"
#include "os/os_mbuf.h"

#include <cstring>

static const char *TAG = "BLE_CTRL";

/* ── Struct status/response (3 octets) ───────────────────────────── */
typedef struct __attribute__((packed)) {
    uint8_t last_cmd;      /* 0=switch, 1=reset, 2=config */
    uint8_t battery_idx;   /* 0xFF si N/A (config) */
    uint8_t result;        /* 0=OK, 1=invalid_idx, 2=locked, 3=error, 4=en attente */
} ble_control_status_t;

static ble_control_status_t s_last_status = { 0, 0xFF, 0 };
static uint16_t s_status_val_handle = 0;

/* Attente du résultat : deux cycles de protection et de la marge. */
#define CTRL_CMD_TIMEOUT_MS 1000

/* Une demande différée par voie, et de la marge pour celles qu'une suivante
 * remplace : chacune reçoit son résultat. */
#define CTRL_PENDING_MAX BMU_MAX_BATTERIES

typedef struct {
    bool     used;
    uint16_t conn;   /**< Émetteur ; BLE_HS_CONN_HANDLE_NONE s'il est parti */
    uint32_t ticket;
    uint8_t  idx;
    uint32_t order;
} ctrl_pending_t;

/* Partagés entre la tâche NimBLE et le timer d'attente. Aucun appel NimBLE
 * sous le verrou. */
static portMUX_TYPE   s_ctrl_mux = portMUX_INITIALIZER_UNLOCKED;
static ble_subs_t     s_status_subs = {};
static ctrl_pending_t s_pending[CTRL_PENDING_MAX] = {};
static uint32_t       s_pending_order = 0;
static esp_timer_handle_t s_pending_timer = NULL;
static bmu_ble_refusal_t s_refusal = { 0, 0xFF, BMU_WIRE_NO_CHANNEL, BMU_WIRE_REFUSAL_NONE };

/* ── Dernier refus : publié par l'état du parc (0x003E) ──────────── */
static void record_refusal(uint8_t cmd, uint8_t channel, bmu_refusal_t cause)
{
    portENTER_CRITICAL(&s_ctrl_mux);
    s_refusal.count = s_refusal.count == 255 ? 1 : (uint8_t)(s_refusal.count + 1);
    s_refusal.cmd = cmd;
    s_refusal.channel = channel;
    s_refusal.cause = bmu_wire_refusal(cause);
    portEXIT_CRITICAL(&s_ctrl_mux);
}

/* Refus décidé par la protection : son motif accompagne le ticket. */
static void record_protection_refusal(uint8_t cmd, uint8_t channel, uint32_t ticket)
{
    bmu_refusal_t cause = BMU_REFUSAL_UNKNOWN;
    uint8_t concerned = channel;
    if (ticket == 0 ||
        !bmu_protection_get_refusal(bmu_ble_get_prot(), ticket, &cause, &concerned)) {
        cause = BMU_REFUSAL_UNKNOWN; /* sans réponse ou non postée */
        concerned = channel;
    }
    record_refusal(cmd, concerned, cause);
}

void bmu_ble_control_last_refusal(bmu_ble_refusal_t *out)
{
    portENTER_CRITICAL(&s_ctrl_mux);
    *out = s_refusal;
    portEXIT_CRITICAL(&s_ctrl_mux);
}

/* ── Statut : mémorisé, puis notifié au seul lien qui a écrit ────── */
static void publish_status(uint16_t conn, uint8_t cmd, uint8_t idx, uint8_t result)
{
    const ble_control_status_t status = { cmd, idx, result };
    portENTER_CRITICAL(&s_ctrl_mux);
    s_last_status = status;
    const bool subscribed = ble_subs_has(&s_status_subs, conn);
    portEXIT_CRITICAL(&s_ctrl_mux);
    if (!subscribed || s_status_val_handle == 0) return;

    struct os_mbuf *om = ble_hs_mbuf_from_flat(&status, sizeof(status));
    if (om) {
        ble_gatts_notify_custom(conn, s_status_val_handle, om);
    }
}

void bmu_ble_control_on_subscribe(uint16_t conn, uint16_t attr_handle, bool notify)
{
    if (s_status_val_handle == 0 || attr_handle != s_status_val_handle) return;
    portENTER_CRITICAL(&s_ctrl_mux);
    ble_subs_set(&s_status_subs, conn, notify);
    portEXIT_CRITICAL(&s_ctrl_mux);
}

/* Le numéro de lien sera réattribué : ni abonnement ni résultat différé ne
 * doit le suivre. */
void bmu_ble_control_on_disconnect(uint16_t conn)
{
    portENTER_CRITICAL(&s_ctrl_mux);
    ble_subs_set(&s_status_subs, conn, false);
    for (ctrl_pending_t &p : s_pending) {
        if (p.used && p.conn == conn) p.conn = BLE_HS_CONN_HANDLE_NONE;
    }
    portEXIT_CRITICAL(&s_ctrl_mux);
}

/* ── Demandes en attente : leur résultat est notifié quand il tombe ─ */
static void pending_watch_cb(void *arg)
{
    (void)arg;
    for (ctrl_pending_t &slot : s_pending) {
        portENTER_CRITICAL(&s_ctrl_mux);
        const ctrl_pending_t p = slot;
        portEXIT_CRITICAL(&s_ctrl_mux);
        esp_err_t ret = ESP_FAIL;
        if (!p.used || !bmu_protection_get_result(bmu_ble_get_prot(), p.ticket, &ret)) continue;

        portENTER_CRITICAL(&s_ctrl_mux);
        const bool still = slot.used && slot.ticket == p.ticket;
        const uint16_t conn = slot.conn;
        if (still) slot.used = false;
        portEXIT_CRITICAL(&s_ctrl_mux);
        if (!still) continue;
        if (ret != ESP_OK) record_protection_refusal(0, p.idx, p.ticket);
        publish_status(conn, 0, p.idx,
                       (uint8_t)(ret == ESP_OK ? 0 : ret == ESP_ERR_NOT_ALLOWED ? 2 : 3));
    }
}

static void pending_watch_add(uint16_t conn, uint32_t ticket, uint8_t battery_idx)
{
    if (s_pending_timer == NULL) {
        const esp_timer_create_args_t args = {
            .callback = pending_watch_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "ble_cmd_wait",
            .skip_unhandled_events = true,
        };
        if (esp_timer_create(&args, &s_pending_timer) != ESP_OK) {
            ESP_LOGE(TAG, "esp_timer_create (attente commande) échec");
            s_pending_timer = NULL;
            return;
        }
    }
    portENTER_CRITICAL(&s_ctrl_mux);
    ctrl_pending_t *slot = &s_pending[0];
    for (ctrl_pending_t &p : s_pending) {
        if (!p.used) { slot = &p; break; }
        if (p.order < slot->order) slot = &p;
    }
    *slot = { true, conn, ticket, battery_idx, ++s_pending_order };
    portEXIT_CRITICAL(&s_ctrl_mux);
    /* Jamais arrêté ensuite (une demande pourrait arriver pendant l'arrêt) ;
     * déjà démarré : erreur sans effet. */
    esp_timer_start_periodic(s_pending_timer, 500000); /* 500 ms */
}

/* ── UUIDs ────────────────────────────────────────────────────────── */
static ble_uuid128_t s_ctrl_svc_uuid     = BMU_BLE_UUID128_DECLARE(0x03, 0x00);
static ble_uuid128_t s_switch_chr_uuid   = BMU_BLE_UUID128_DECLARE(0x30, 0x00);
static ble_uuid128_t s_reset_chr_uuid    = BMU_BLE_UUID128_DECLARE(0x31, 0x00);
static ble_uuid128_t s_config_chr_uuid   = BMU_BLE_UUID128_DECLARE(0x32, 0x00);
static ble_uuid128_t s_status_chr_uuid   = BMU_BLE_UUID128_DECLARE(0x33, 0x00);
static ble_uuid128_t s_wifi_cfg_chr_uuid = BMU_BLE_UUID128_DECLARE(0x34, 0x00);
static ble_uuid128_t s_wifi_sts_chr_uuid = BMU_BLE_UUID128_DECLARE(0x35, 0x00);
static ble_uuid128_t s_bat_label_chr_uuid = BMU_BLE_UUID128_DECLARE(0x36, 0x00);
static ble_uuid128_t s_mqtt_cfg_chr_uuid  = BMU_BLE_UUID128_DECLARE(0x37, 0x00);
static ble_uuid128_t s_dev_name_chr_uuid  = BMU_BLE_UUID128_DECLARE(0x38, 0x00);

static uint16_t s_bat_label_val_handle = 0;

enum ctrl_chr_id {
    CTRL_CHR_SWITCH = 0,
    CTRL_CHR_RESET,
    CTRL_CHR_CONFIG,
    CTRL_CHR_STATUS,
    CTRL_CHR_WIFI_CONFIG,
    CTRL_CHR_WIFI_STATUS,
    CTRL_CHR_BAT_LABEL,
    CTRL_CHR_MQTT_CONFIG,
    CTRL_CHR_DEV_NAME,
};

/* ── Helper : lire le payload d'un write dans un buffer ──────────── */
static int read_write_payload(struct ble_gatt_access_ctxt *ctxt,
                               uint8_t *buf, uint16_t max_len, uint16_t *out_len)
{
    uint16_t len = OS_MBUF_PKTLEN(ctxt->om);
    if (len > max_len) return -1;
    int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, max_len, out_len);
    return rc;
}

/* ── Callback acces GATT ─────────────────────────────────────────── */
static int control_chr_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                                  struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    int chr_id = (int)(intptr_t)arg;
    bmu_protection_ctx_t *prot = bmu_ble_get_prot();
    uint8_t nb_ina = bmu_ble_get_nb_ina();

    /* Status characteristic : READ seul */
    if (chr_id == CTRL_CHR_STATUS) {
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
            portENTER_CRITICAL(&s_ctrl_mux);
            const ble_control_status_t status = s_last_status;
            portEXIT_CRITICAL(&s_ctrl_mux);
            int rc = os_mbuf_append(ctxt->om, &status, sizeof(status));
            return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return BLE_ATT_ERR_UNLIKELY;
    }

    /* Battery Label — READ returns nb + all labels (9 bytes each) */
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && chr_id == CTRL_CHR_BAT_LABEL) {
        uint8_t nb = bmu_ble_get_nb_ina();
        if (nb > 32) nb = 32;
        os_mbuf_append(ctxt->om, &nb, 1);
        for (int i = 0; i < nb; i++) {
            char lbl[9] = {};
            strncpy(lbl, bmu_config_get_battery_label(i), 8);
            os_mbuf_append(ctxt->om, lbl, 9);
        }
        return 0;
    }

    /* MQTT et WiFi retirés du firmware : les caractéristiques restent dans la
     * table (handles inchangés), lecture neutre de même longueur. */
    if (chr_id == CTRL_CHR_MQTT_CONFIG && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        const uint8_t payload[48] = {};  /* 32 URI + 16 username */
        int rc = os_mbuf_append(ctxt->om, payload, sizeof(payload));
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (chr_id == CTRL_CHR_WIFI_STATUS && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        /* ssid(32) + ip(16) + rssi(1) + connected(1) */
        const uint8_t payload[50] = {};
        int rc = os_mbuf_append(ctxt->om, payload, sizeof(payload));
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    /* Device Name — READ returns current name */
    if (chr_id == CTRL_CHR_DEV_NAME && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        uint8_t payload[32] = {};
        const char *name = bmu_config_get_device_name();
        if (name) {
            size_t nl = strlen(name);
            if (nl > 32) nl = 32;
            memcpy(payload, name, nl);
        }
        int rc = os_mbuf_append(ctxt->om, payload, sizeof(payload));
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    /* Les characteristics de controle : WRITE seul */
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    uint8_t buf[16];
    uint16_t len = 0;

    switch (chr_id) {
    case CTRL_CHR_SWITCH: {
        if (read_write_payload(ctxt, buf, sizeof(buf), &len) != 0 || len != 2) {
            ESP_LOGW(TAG, "Switch: payload invalide (len=%d)", len);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        uint8_t battery_idx = buf[0];
        uint8_t on_off = buf[1];

        if (battery_idx >= nb_ina) {
            ESP_LOGW(TAG, "Switch: index invalide %d (max=%d)", battery_idx, nb_ina);
            record_refusal(0, battery_idx, BMU_REFUSAL_INVALID_REQUEST);
            publish_status(conn_handle, 0, battery_idx, 1); /* invalid_idx */
            return 0;
        }

        if (!bmu_ble_switch_rate_ok(conn_handle, on_off != 0)) {
            ESP_LOGW(TAG, "Switch bat[%d] ignoré : commandes trop rapprochées", battery_idx);
            record_refusal(0, battery_idx, BMU_REFUSAL_RATE_LIMIT);
            publish_status(conn_handle, 0, battery_idx, 3);
            return 0;
        }

        /* Exécutée par la tâche de protection */
        uint32_t ticket = 0;
        esp_err_t ret = bmu_protection_post(prot, CMD_WEB_SWITCH, battery_idx,
                                            on_off != 0, &ticket);
        if (ret == ESP_OK) ret = bmu_protection_wait(prot, ticket, CTRL_CMD_TIMEOUT_MS);
        uint8_t result = 3; /* error */
        if (ret == ESP_OK) {
            result = 0;
            ESP_LOGI(TAG, "Switch bat[%d] -> %s", battery_idx, on_off ? "ON" : "OFF");
        } else if (ret == ESP_ERR_INVALID_ARG) {
            result = 1;
        } else if (ret == ESP_ERR_NOT_ALLOWED) {
            result = 2; /* locked */
        } else if (ret == ESP_ERR_NOT_FINISHED) {
            result = 4; /* en attente : résultat notifié ensuite */
        }
        /* Avant le statut : le motif est lisible quand la notification arrive */
        if (result != 0 && result != 4) record_protection_refusal(0, battery_idx, ticket);
        publish_status(conn_handle, 0, battery_idx, result);
        /* Après le code 4 : le résultat final ne peut pas le précéder */
        if (ret == ESP_ERR_NOT_FINISHED) pending_watch_add(conn_handle, ticket, battery_idx);
        return 0;
    }

    case CTRL_CHR_RESET: {
        /* [voie] : remise à zéro de la voie (lève LOCKED, jamais ERROR).
         * [voie, action] : 1 = lever tous les LOCKED, 2 = carte de la voie
         * retirée, 3 = réinitialiser les verrous perdus, 4 = mise en charge du
         * parc (voie ignorée ; le statut porte le nombre de voies concernées à
         * la place de l'index). */
        if (read_write_payload(ctxt, buf, sizeof(buf), &len) != 0 || len < 1 || len > 2) {
            ESP_LOGW(TAG, "Reset: payload invalide (len=%d)", len);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        uint8_t battery_idx = buf[0];
        const uint8_t action = len == 2 ? buf[1] : 0;

        const bool per_channel = action == 0 || action == 2;
        bmu_cmd_type_t cmd = CMD_RESET;
        if (!ble_reset_action(action, &cmd) || (per_channel && battery_idx >= nb_ina)) {
            ESP_LOGW(TAG, "Reset: index %d ou action %d invalide", battery_idx, action);
            record_refusal(1, battery_idx, BMU_REFUSAL_INVALID_REQUEST);
            publish_status(conn_handle, 1, battery_idx, 1);
            return 0;
        }

        if (cmd == CMD_CHARGE_FLEET) {
            uint32_t ticket = 0;
            int count = 0;
            esp_err_t ret = ESP_FAIL;
            /* Ferme des voies : même limite de débit qu'un ON */
            if (bmu_ble_switch_rate_ok(conn_handle, true)) {
                ret = bmu_protection_post(prot, cmd, 0, true, &ticket);
                if (ret == ESP_OK) ret = bmu_protection_wait(prot, ticket, CTRL_CMD_TIMEOUT_MS);
                if (ret == ESP_OK) bmu_protection_get_count(prot, ticket, &count);
                else record_protection_refusal(1, BMU_WIRE_NO_CHANNEL, ticket);
            } else {
                record_refusal(1, BMU_WIRE_NO_CHANNEL, BMU_REFUSAL_RATE_LIMIT);
            }
            ESP_LOGI(TAG, "Mise en charge du parc -> %s (%d voies)",
                     ret == ESP_OK ? "OK" : esp_err_to_name(ret), count);
            publish_status(conn_handle, 1, (uint8_t)count,
                           (ret == ESP_OK) ? 0 : (ret == ESP_ERR_NOT_ALLOWED) ? 2 : 3);
            return 0;
        }

        /* Posté puis attendu : le ticket donne le motif d'un refus */
        uint32_t ticket = 0;
        esp_err_t ret = bmu_protection_post(prot, cmd, battery_idx, false, &ticket);
        if (ret == ESP_OK) ret = bmu_protection_wait(prot, ticket, CTRL_CMD_TIMEOUT_MS);
        if (ret != ESP_OK) {
            record_protection_refusal(1, per_channel ? battery_idx : BMU_WIRE_NO_CHANNEL,
                                      ticket);
        }
        ESP_LOGI(TAG, "Reset action %d bat[%d] -> %s", action, battery_idx,
                 ret == ESP_OK ? "OK" : esp_err_to_name(ret));
        publish_status(conn_handle, 1, battery_idx,
                       (ret == ESP_OK) ? 0 : (ret == ESP_ERR_NOT_ALLOWED) ? 2 : 3);
        return 0;
    }

    case CTRL_CHR_CONFIG:
        /* Les seuils sont fixés à la compilation : rien n'est enregistré. */
        ESP_LOGW(TAG, "Config: seuils fixés à la compilation, écriture refusée");
        record_refusal(2, BMU_WIRE_NO_CHANNEL, BMU_REFUSAL_INVALID_REQUEST);
        publish_status(conn_handle, 2, 0xFF, 3);
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;

    case CTRL_CHR_WIFI_CONFIG:
    case CTRL_CHR_MQTT_CONFIG:
        /* Plus rien n'est stocké : refus signalé aussi par le statut. */
        record_refusal((uint8_t)(chr_id == CTRL_CHR_WIFI_CONFIG ? 3 : 5), BMU_WIRE_NO_CHANNEL,
                       BMU_REFUSAL_INVALID_REQUEST);
        publish_status(conn_handle, (uint8_t)(chr_id == CTRL_CHR_WIFI_CONFIG ? 3 : 5), 0xFF, 3);
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;

    case CTRL_CHR_BAT_LABEL: { /* BAT_LABEL — set battery label */
        uint8_t label_buf[10];
        uint16_t label_buf_len = 0;
        if (read_write_payload(ctxt, label_buf, sizeof(label_buf), &label_buf_len) != 0
            || label_buf_len < 2) {
            ESP_LOGW(TAG, "BAT_LABEL: payload too short (%d)", label_buf_len);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        uint8_t idx = label_buf[0];
        if (idx >= BMU_MAX_BATTERIES) {
            record_refusal(4, idx, BMU_REFUSAL_INVALID_REQUEST);
            publish_status(conn_handle, 4, idx, 1); /* invalid idx */
            return BLE_ATT_ERR_UNLIKELY;
        }
        char label[BMU_CONFIG_BATLABEL_MAX];
        int label_len = (int)label_buf_len - 1;
        if (label_len > (int)(BMU_CONFIG_BATLABEL_MAX - 1))
            label_len = BMU_CONFIG_BATLABEL_MAX - 1;
        memcpy(label, label_buf + 1, label_len);
        label[label_len] = '\0';
        bmu_config_set_battery_label(idx, label);
        bmu_config_save_battery_labels();
        ESP_LOGI(TAG, "BLE BAT_LABEL[%d] = '%s'", idx, label);
        publish_status(conn_handle, 4, idx, 0);
        return 0;
    }

    case CTRL_CHR_DEV_NAME: { /* Device Name — 32 bytes */
        uint8_t name_buf[32] = {};
        uint16_t name_len = 0;
        ble_hs_mbuf_to_flat(ctxt->om, name_buf, sizeof(name_buf), &name_len);
        if (name_len < 1) {
            ESP_LOGW(TAG, "Device name: payload vide");
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }

        char name[33] = {};
        memcpy(name, name_buf, name_len > 32 ? 32 : name_len);

        bmu_config_set_device_name(name);
        ESP_LOGI(TAG, "Device name via BLE: '%s'", name);

        publish_status(conn_handle, 6, 0xFF, 0);
        return 0;
    }

    default:
        return BLE_ATT_ERR_UNLIKELY;
    }
}

/* ── Definition du service GATT Control ──────────────────────────── */
/* Écriture : lien authentifié. Les lectures restent libres, comme la
 * télémétrie : l'application iOS lit tout à la découverte. */
#define CTRL_F_WRITE \
    (BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN)

static struct ble_gatt_chr_def s_ctrl_chr_defs[] = {
    {
        .uuid       = &s_switch_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_SWITCH,
        .descriptors = nullptr,
        .flags      = CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    {
        .uuid       = &s_reset_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_RESET,
        .descriptors = nullptr,
        .flags      = CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    {
        .uuid       = &s_config_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_CONFIG,
        .descriptors = nullptr,
        .flags      = CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    {
        .uuid       = &s_status_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_STATUS,
        .descriptors = nullptr,
        .flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        .min_key_size = 16,
        .val_handle = &s_status_val_handle,
        .cpfd = nullptr,
    },
    /* WiFi Config — write encrypted */
    {
        .uuid       = &s_wifi_cfg_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_WIFI_CONFIG,
        .descriptors = nullptr,
        .flags      = CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    /* WiFi Status — read + notify (valeur neutre, jamais notifiée) */
    {
        .uuid       = &s_wifi_sts_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_WIFI_STATUS,
        .descriptors = nullptr,
        .flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    /* Battery Label — read + write encrypted */
    {
        .uuid       = &s_bat_label_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_BAT_LABEL,
        .descriptors = nullptr,
        .flags      = BLE_GATT_CHR_F_READ | CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = &s_bat_label_val_handle,
        .cpfd = nullptr,
    },
    /* MQTT Config — read + write encrypted */
    {
        .uuid       = &s_mqtt_cfg_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_MQTT_CONFIG,
        .descriptors = nullptr,
        .flags      = BLE_GATT_CHR_F_READ | CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    /* Device Name — read + write encrypted */
    {
        .uuid       = &s_dev_name_chr_uuid.u,
        .access_cb  = control_chr_access_cb,
        .arg        = (void *)(intptr_t)CTRL_CHR_DEV_NAME,
        .descriptors = nullptr,
        .flags      = BLE_GATT_CHR_F_READ | CTRL_F_WRITE,
        .min_key_size = 16,
        .val_handle = nullptr,
        .cpfd = nullptr,
    },
    {}, /* Terminateur */
};

static struct ble_gatt_svc_def s_ctrl_svc[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_ctrl_svc_uuid.u,
        .includes = nullptr,
        .characteristics = s_ctrl_chr_defs,
    },
    {},
};

const struct ble_gatt_svc_def *bmu_ble_control_svc_defs(void)
{
    return s_ctrl_svc;
}

#endif /* CONFIG_BMU_BLE_ENABLED */
