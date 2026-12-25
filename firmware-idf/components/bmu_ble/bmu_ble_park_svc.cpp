/**
 * @file bmu_ble_park_svc.cpp
 * @brief Service GATT « parc » : ce que l'écran affiche et que les autres
 *        services ne disent pas. Lecture et notification ; 0x003C et 0x003D
 *        sans appairage (seul « fenêtre ouverte » y dit l'appairage), 0x003E
 *        sur un lien authentifié.
 *
 * UUIDs : service 0x0004, résumé 0x003C (18 octets), voies 0x003D (2 + 5 x
 * nombre de voies), dernier refus et appairage 0x003E (11 octets). 0x003C et
 * 0x003E tiennent dans le MTU par défaut. Format : docs/ble-protocol.md.
 *
 * Service à part, enregistré après tous les autres : une caractéristique
 * ajoutée au service Batterie ou Système décalerait les handles des services
 * suivants, que les téléphones et les abonnements mémorisés désignent.
 */
#include "sdkconfig.h"

#if CONFIG_BMU_BLE_ENABLED

#include "bmu_ble_internal.h"
#include "bmu_ble_logic.h"
#include "bmu_ble_wire.h"
#include "bmu_config.h"
#include "bmu_protection.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/ble_gatt.h"
#include "os/os_mbuf.h"

#include <cstring>

static const char *TAG = "BLE_PARK";

typedef struct __attribute__((packed)) {
    uint8_t  version;
    uint8_t  flags;            /* BMU_WIRE_PARK_* */
    uint8_t  lost_boards;      /* un bit par carte à confirmer */
    uint8_t  overload_worst;   /* voie, BMU_WIRE_NO_CHANNEL sinon */
    uint8_t  chemistry;
    uint16_t low_cut_mv;
    uint16_t high_cut_mv;
    uint16_t return_mv;
    uint16_t reversible_ma;
    uint16_t error_ma;
    uint8_t  nb_channels;
    uint16_t channels_crc;     /* CRC-16/CCITT-FALSE de la valeur 0x003D */
} park_summary_t;
static_assert(sizeof(park_summary_t) == 18, "format 0x003C");

typedef struct __attribute__((packed)) {
    uint8_t state;       /* BMU_WIRE_STATE_* */
    uint8_t flags;       /* BMU_WIRE_CH_* */
    uint8_t cut_cause;   /* BMU_WIRE_CUT_* */
    uint8_t error_cause; /* BMU_WIRE_CUT_*, NONE hors ERROR */
    uint8_t reconnects;  /* saturé à 255 */
} park_channel_t;
static_assert(sizeof(park_channel_t) == 5, "format 0x003D");

typedef struct __attribute__((packed)) {
    uint8_t        version;
    uint8_t        nb_channels;
    park_channel_t channel[BMU_MAX_BATTERIES];
} park_channels_t;

static_assert(BMU_MAX_VOLTAGE_MV <= UINT16_MAX &&
              (long long)BMU_OVERCURRENT_FACTOR * BMU_MAX_CURRENT_MA / 1000 <= UINT16_MAX,
              "seuils hors du format 16 bits");
static_assert(BMU_MAX_TCA <= 8, "un bit par carte dans un octet");

typedef struct __attribute__((packed)) {
    uint8_t  version;
    uint8_t  refusal_count;    /* bmu_ble_refusal_t */
    uint8_t  refusal_cmd;
    uint8_t  refusal_channel;
    uint8_t  refusal_cause;
    uint8_t  window_open;
    uint16_t window_remaining_s;
    uint8_t  code_failures;
    uint8_t  bonds;
    uint8_t  bond_capacity;
} park_session_t;
static_assert(sizeof(park_session_t) == 11, "format 0x003E");

static void build_session(park_session_t *out)
{
    bmu_ble_refusal_t refusal;
    bmu_ble_control_last_refusal(&refusal);
    bmu_ble_pairing_public_t pairing;
    bmu_ble_get_pairing_public(&pairing);
    memset(out, 0, sizeof(*out));
    out->version = BMU_WIRE_PARK_VERSION;
    out->refusal_count = refusal.count;
    out->refusal_cmd = refusal.cmd;
    out->refusal_channel = refusal.channel;
    out->refusal_cause = refusal.cause;
    out->window_open = pairing.window_open ? 1 : 0;
    out->window_remaining_s = pairing.window_remaining_s;
    out->code_failures = pairing.failures;
    out->bonds = pairing.bonds;
    out->bond_capacity = pairing.capacity;
}

static int channel_count(const bmu_protection_ctx_t *prot)
{
    return prot->nb_ina > BMU_MAX_BATTERIES ? BMU_MAX_BATTERIES : prot->nb_ina;
}

/* Longueur de la valeur 0x003D. */
static uint16_t build_channels(park_channels_t *out)
{
    bmu_protection_ctx_t *prot = bmu_ble_get_prot();
    const int nb = channel_count(prot);
    memset(out, 0, sizeof(*out));
    out->version = BMU_WIRE_PARK_VERSION;
    out->nb_channels = (uint8_t)nb;
    for (int i = 0; i < nb; i++) {
        park_channel_t *c = &out->channel[i];
        const bmu_battery_state_t state = bmu_protection_get_state(prot, i);
        c->state = bmu_wire_state(state);
        uint8_t f = 0;
        if (prot->operator_off[i]) f |= BMU_WIRE_CH_OPERATOR_OFF;
        if (prot->off_unconfirmed[i]) f |= BMU_WIRE_CH_OFF_UNCONFIRMED;
        if (prot->close_fail[i] >= BMU_CLOSE_FAIL_MAX) f |= BMU_WIRE_CH_SET_ASIDE;
        if (prot->stray_current[i]) f |= BMU_WIRE_CH_STRAY;
        /* Même règle que l'écran. Retour bas (cause : sous-tension) ou retour
         * haut (cause : surtension) */
        const float v_mv = bmu_protection_get_voltage(prot, i);
        if ((prot->return_required[i] && v_mv < BMU_RETURN_VOLTAGE_MV) ||
            (prot->ov_return_required[i] && v_mv >= BMU_OV_RETURN_VOLTAGE_MV)) {
            f |= BMU_WIRE_CH_WAITING_RETURN;
        }
        if (prot->pending_mask & (1u << i)) f |= BMU_WIRE_CH_ON_PENDING;
        if (bmu_protection_channel_present(prot, i)) f |= BMU_WIRE_CH_PRESENT;
        if (prot->channel_hold[i]) f |= BMU_WIRE_CH_HELD;
        c->flags = f;
        c->cut_cause = bmu_wire_cut(prot->cut_cause[i]);
        c->error_cause = (prot->error_latched[i] || state == BMU_STATE_ERROR)
                             ? bmu_wire_cut(prot->error_cause[i]) : BMU_WIRE_CUT_NONE;
        const int n = prot->nb_switch[i];
        c->reconnects = (uint8_t)(n < 0 ? 0 : n > 255 ? 255 : n);
    }
    return (uint16_t)(2 + nb * sizeof(park_channel_t));
}

static uint16_t crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

/* Carte perdue en attente de confirmation : TCA9535 muet et une voie peut-être
 * passante. Règle de l'écran (ui_board_pending_removal), parité testée. */
static uint8_t lost_boards(const bmu_protection_ctx_t *prot)
{
    uint8_t mask = 0;
    for (int b = 0; b < prot->nb_tca && b < BMU_MAX_TCA; b++) {
        const bool present = prot->tca_devices[b].dev != NULL && !prot->tca_devices[b].lost;
        bool maybe_on = false;
        for (int ch = 0; ch < 4; ch++) maybe_on |= prot->off_unconfirmed[4 * b + ch];
        if (!present && maybe_on) mask |= (uint8_t)(1u << b);
    }
    return mask;
}

static void build_summary(park_summary_t *out, const park_channels_t *channels, uint16_t len)
{
    const bmu_protection_ctx_t *prot = bmu_ble_get_prot();
    memset(out, 0, sizeof(*out));
    out->version = BMU_WIRE_PARK_VERSION;
    out->lost_boards = lost_boards(prot);

    uint8_t f = 0;
    if (prot->fleet_overload) f |= BMU_WIRE_PARK_OVERLOAD;
    if (!prot->store_ok) f |= BMU_WIRE_PARK_STORE_LOST;
    if (out->lost_boards) f |= BMU_WIRE_PARK_BOARD_LOST;
    for (int i = 0; i < channel_count(prot); i++) {
        if (prot->stray_current[i]) f |= BMU_WIRE_PARK_AUTO_SUSPENDED;
        if (prot->rint_open[i]) f |= BMU_WIRE_PARK_RINT_BUSY;
    }
    bmu_ble_pairing_public_t pairing;
    bmu_ble_get_pairing_public(&pairing);
    if (pairing.window_open) f |= BMU_WIRE_PARK_PAIRING_OPEN;
    out->flags = f;

    const int worst = prot->overload_worst;
    out->overload_worst = (prot->fleet_overload && worst >= 0) ? (uint8_t)worst
                                                               : BMU_WIRE_NO_CHANNEL;
    out->chemistry = (uint8_t)BMU_CHEMISTRY;
    out->low_cut_mv = BMU_MIN_VOLTAGE_MV;
    out->high_cut_mv = BMU_MAX_VOLTAGE_MV;
    out->return_mv = BMU_RETURN_VOLTAGE_MV;
    out->reversible_ma = BMU_MAX_CURRENT_MA;
    out->error_ma = (uint16_t)((long long)BMU_OVERCURRENT_FACTOR * BMU_MAX_CURRENT_MA / 1000);
    out->nb_channels = channels->nb_channels;
    out->channels_crc = crc16_ccitt(reinterpret_cast<const uint8_t *>(channels), len);
}

/* ── Accès GATT ──────────────────────────────────────────────────── */
static ble_uuid128_t s_park_svc_uuid     = BMU_BLE_UUID128_DECLARE(0x04, 0x00);
static ble_uuid128_t s_summary_chr_uuid  = BMU_BLE_UUID128_DECLARE(0x3C, 0x00);
static ble_uuid128_t s_channels_chr_uuid = BMU_BLE_UUID128_DECLARE(0x3D, 0x00);
static ble_uuid128_t s_session_chr_uuid  = BMU_BLE_UUID128_DECLARE(0x3E, 0x00);
static uint16_t s_session_val_handle = 0;
static uint16_t s_summary_val_handle = 0;
static uint16_t s_channels_val_handle = 0;

static int summary_access_cb(uint16_t conn, uint16_t attr,
                             struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    park_channels_t channels;
    const uint16_t len = build_channels(&channels);
    park_summary_t summary;
    build_summary(&summary, &channels, len);
    return os_mbuf_append(ctxt->om, &summary, sizeof(summary)) == 0
               ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int channels_access_cb(uint16_t conn, uint16_t attr,
                              struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    park_channels_t channels;
    const uint16_t len = build_channels(&channels);
    return os_mbuf_append(ctxt->om, &channels, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int session_access_cb(uint16_t conn, uint16_t attr,
                             struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    park_session_t session;
    build_session(&session);
    return os_mbuf_append(ctxt->om, &session, sizeof(session)) == 0
               ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

/* ── Abonnés de 0x003E ───────────────────────────────────────────── */
/* La pile ne vérifie pas les droits de lecture d'une notification, et
 * l'abonnement s'écrit sans chiffrement : ble_gatts_chr_updated() enverrait la
 * valeur à un inconnu. Envoi explicite aux seuls liens authentifiés. */
static portMUX_TYPE s_session_mux = portMUX_INITIALIZER_UNLOCKED;
static ble_subs_t   s_session_subs = {};

void bmu_ble_park_on_subscribe(uint16_t conn, uint16_t attr_handle, bool notify)
{
    if (s_session_val_handle == 0 || attr_handle != s_session_val_handle) return;
    portENTER_CRITICAL(&s_session_mux);
    ble_subs_set(&s_session_subs, conn, notify);
    portEXIT_CRITICAL(&s_session_mux);
}

void bmu_ble_park_on_disconnect(uint16_t conn)
{
    portENTER_CRITICAL(&s_session_mux);
    ble_subs_set(&s_session_subs, conn, false);
    portEXIT_CRITICAL(&s_session_mux);
}

static bool link_authenticated(uint16_t conn)
{
    struct ble_gap_conn_desc desc;
    return ble_gap_conn_find(conn, &desc) == 0 && desc.sec_state.encrypted &&
           desc.sec_state.authenticated && desc.sec_state.key_size >= BLE_KEY_SIZE;
}

static void send_session(const park_session_t *session)
{
    portENTER_CRITICAL(&s_session_mux);
    const ble_subs_t subs = s_session_subs;
    portEXIT_CRITICAL(&s_session_mux);
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (!subs.used[i] || !link_authenticated(subs.conn[i])) continue;
        struct os_mbuf *om = ble_hs_mbuf_from_flat(session, sizeof(*session));
        if (om) ble_gatts_notify_custom(subs.conn[i], s_session_val_handle, om);
    }
}

/* ── Notification sur changement, au plus une par seconde ────────── */
/* Dernières valeurs annoncées ; touchées par le seul timer (et au démarrage,
 * timer arrêté). */
static park_summary_t  s_last_summary;
static park_channels_t s_last_channels;
static park_session_t  s_last_session;
static bool            s_last_valid = false;
static esp_timer_handle_t s_notify_timer = NULL;

static void notify_timer_cb(void *arg)
{
    (void)arg;
    park_channels_t channels;
    const uint16_t len = build_channels(&channels);
    park_summary_t summary;
    build_summary(&summary, &channels, len);

    /* Les voies non utilisées sont à zéro : la structure entière se compare */
    if (!s_last_valid || memcmp(&channels, &s_last_channels, sizeof(channels)) != 0) {
        if (s_channels_val_handle != 0) ble_gatts_chr_updated(s_channels_val_handle);
    }
    if (!s_last_valid || memcmp(&summary, &s_last_summary, sizeof(summary)) != 0) {
        if (s_summary_val_handle != 0) ble_gatts_chr_updated(s_summary_val_handle);
    }
    park_session_t session; /* change chaque seconde fenêtre ouverte */
    build_session(&session);
    if (!s_last_valid || memcmp(&session, &s_last_session, sizeof(session)) != 0) {
        if (s_session_val_handle != 0) send_session(&session);
    }
    s_last_session = session;
    s_last_channels = channels;
    s_last_summary = summary;
    s_last_valid = true;
}

void bmu_ble_park_notify_start(void)
{
    if (s_notify_timer == NULL) return;
    s_last_valid = false;
    esp_timer_start_periodic(s_notify_timer, 1000000); /* 1s */
}

void bmu_ble_park_notify_stop(void)
{
    if (s_notify_timer) esp_timer_stop(s_notify_timer);
}

/* ── Définition du service ───────────────────────────────────────── */
static struct ble_gatt_chr_def s_park_chr_defs[4];
static struct ble_gatt_svc_def s_park_svc[2];
static bool s_inited = false;

const struct ble_gatt_svc_def *bmu_ble_park_svc_defs(void)
{
    if (!s_inited) {
        s_park_chr_defs[0].uuid       = &s_summary_chr_uuid.u;
        s_park_chr_defs[0].access_cb  = summary_access_cb;
        s_park_chr_defs[0].flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY;
        s_park_chr_defs[0].val_handle = &s_summary_val_handle;
        s_park_chr_defs[1].uuid       = &s_channels_chr_uuid.u;
        s_park_chr_defs[1].access_cb  = channels_access_cb;
        s_park_chr_defs[1].flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY;
        s_park_chr_defs[1].val_handle = &s_channels_val_handle;
        s_park_chr_defs[2].uuid       = &s_session_chr_uuid.u;
        s_park_chr_defs[2].access_cb  = session_access_cb;
        s_park_chr_defs[2].flags      = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC |
                                        BLE_GATT_CHR_F_READ_AUTHEN | BLE_GATT_CHR_F_NOTIFY;
        s_park_chr_defs[2].min_key_size = 16;
        s_park_chr_defs[2].val_handle = &s_session_val_handle;

        s_park_svc[0].type            = BLE_GATT_SVC_TYPE_PRIMARY;
        s_park_svc[0].uuid            = &s_park_svc_uuid.u;
        s_park_svc[0].characteristics = s_park_chr_defs;

        const esp_timer_create_args_t timer_args = {
            .callback = notify_timer_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "ble_park",
            .skip_unhandled_events = true,
        };
        if (esp_timer_create(&timer_args, &s_notify_timer) != ESP_OK) {
            ESP_LOGE(TAG, "esp_timer_create (parc) échec");
            s_notify_timer = NULL;
        }
        s_inited = true;
    }
    return s_park_svc;
}

#endif /* CONFIG_BMU_BLE_ENABLED */
