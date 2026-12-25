/**
 * @file bmu_ble.cpp
 * @brief NimBLE BLE init, GAP advertising, pairing/bonding — Phase 9.
 *
 * Initialise le stack NimBLE, configure 3 services GATT (Battery, System, Control),
 * demarre l'advertising BLE connectable.
 *
 * Appairage : Secure Connections avec code à 6 chiffres affiché sur l'écran,
 * seulement pendant une fenêtre ouverte depuis l'écran tactile.
 */
#include "sdkconfig.h"

#if CONFIG_BMU_BLE_ENABLED

#include "bmu_ble.h"
#include "bmu_ble_internal.h"
#include "bmu_ble_logic.h"

#include "esp_log.h"
#include "esp_nimble_hci.h"
#include "esp_random.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"

#include "bmu_ble_victron_gatt.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>

#if defined(CONFIG_BT_NIMBLE_SM_LEGACY)
#error "CONFIG_BT_NIMBLE_SM_LEGACY doit rester désactivé (sdkconfig à régénérer)"
#endif
#if !defined(CONFIG_BT_NIMBLE_NVS_PERSIST)
#error "CONFIG_BT_NIMBLE_NVS_PERSIST doit être activé (sdkconfig à régénérer)"
#endif

/* Défini pour tout le build par firmware-idf/CMakeLists.txt */
static_assert(MYNEWT_VAL(BLE_SM_MAX_PROCS) >= CONFIG_BT_NIMBLE_MAX_CONNECTIONS &&
              MYNEWT_VAL(BLE_SM_MAX_PROCS) >= CONFIG_BMU_BLE_MAX_CONNECTIONS,
              "une procédure de sécurité par connexion attendue");

/* Déclarée par aucun en-tête public (cf. exemple bleprph de l'IDF). */
extern "C" void ble_store_config_init(void);

static_assert(CONFIG_BMU_BLE_MAX_CONNECTIONS <= BLE_LOGIC_MAX_LINKS,
              "table des liens trop petite");

#define PAIRING_WINDOW_MS    (CONFIG_BMU_BLE_PAIRING_WINDOW_S * 1000LL)
#define UNPAIRED_TIMEOUT_MS  (CONFIG_BMU_BLE_UNPAIRED_TIMEOUT_S * 1000LL)
#define UNPAIRED_SHORT_MS    (CONFIG_BMU_BLE_UNPAIRED_SHORT_S * 1000LL)

static const char *TAG = "BLE";

/* ── Contexte global (accessible par les fichiers service) ───────── */
static bmu_protection_ctx_t  *s_prot   = NULL;
static bmu_battery_manager_t *s_mgr    = NULL;
static uint8_t                s_nb_ina = 0;
static std::atomic<int>       s_connected_count{0};

/* Appairage et liens : partagés entre la tâche NimBLE, le timer de
 * surveillance et l'écran. Aucun appel NimBLE ni journal sous le verrou. */
static portMUX_TYPE         s_sec_mux = portMUX_INITIALIZER_UNLOCKED;
static ble_pairing_window_t s_window = {};
static ble_passkey_t        s_passkey = {};
static ble_links_t          s_links = {};
static std::atomic<bool>    s_started{false};
static esp_timer_handle_t   s_sec_timer = NULL;
static ble_store_write_fn  *s_store_write = NULL;
static ble_store_read_fn   *s_store_read = NULL;
static ble_store_delete_fn *s_store_delete = NULL;
static std::atomic<int>     s_forget{BMU_BLE_FORGET_IDLE};
/* Caractéristique Service Changed ; 0 : inconnue, rien n'est filtré pour elle */
static std::atomic<uint16_t> s_svc_changed_handle{0};

/* Liaison retirée pour un réappairage, rendue s'il n'aboutit pas. */
typedef struct {
    bool     has_our, has_peer, has_rpa;
    ble_addr_t addr;
    struct ble_store_value_sec our, peer;
    struct ble_store_value_rpa_rec rpa;
} saved_bond_t;
static saved_bond_t s_saved = {};
static ble_aside_t  s_aside = {};

static bool forgetting(void) { return s_forget.load() == BMU_BLE_FORGET_RUNNING; }

static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

static void drop_link(uint16_t conn)
{
    const int rc = ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    if (rc != 0 && rc != BLE_HS_ENOTCONN && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "ble_gap_terminate conn=%d rc=%d", conn, rc);
    }
}

static bool addr_is_zero(const ble_addr_t *a)
{
    static const uint8_t zero[6] = {};
    return memcmp(a->val, zero, sizeof(zero)) == 0;
}

static bool peer_is_bonded(const ble_addr_t *peer_id_addr)
{
    if (addr_is_zero(peer_id_addr)) return false; /* joker du stockage */
    struct ble_store_key_sec key = {};
    struct ble_store_value_sec value = {};
    key.peer_addr = *peer_id_addr;
    return ble_store_read_peer_sec(&key, &value) == 0;
}

static uint8_t bond_count(void)
{
    ble_addr_t peers[CONFIG_BT_NIMBLE_MAX_BONDS];
    int n = 0;
    if (ble_store_util_bonded_peers(peers, &n, CONFIG_BT_NIMBLE_MAX_BONDS) != 0) return 0;
    return (uint8_t)n;
}

/* Liaison d'un pair, lue depuis le rappel d'écriture : il est appelé sous le
 * verrou de l'hôte, donc par le rappel de lecture et non par ble_store_read_*. */
static bool bonded_in_store(const ble_addr_t *addr)
{
    union ble_store_key key = {};
    union ble_store_value value;
    key.sec.peer_addr = *addr;
    return s_store_read(BLE_STORE_OBJ_TYPE_PEER_SEC, &key, &value) == 0 ||
           s_store_read(BLE_STORE_OBJ_TYPE_OUR_SEC, &key, &value) == 0;
}

/* L'abonnement enregistré ne diffère-t-il que par la marque « valeur changée » ?
 * Lu par le rappel de lecture, comme bonded_in_store(). */
static bool only_marks_a_change(const struct ble_store_value_cccd *cccd)
{
    const uint16_t changed_handle = s_svc_changed_handle.load();
    if (changed_handle == 0) return false;
    union ble_store_key key = {};
    union ble_store_value value = {};
    key.cccd.peer_addr = cccd->peer_addr;
    key.cccd.chr_val_handle = cccd->chr_val_handle;
    const bool exists = s_store_read(BLE_STORE_OBJ_TYPE_CCCD, &key, &value) == 0;
    return ble_cccd_write_is_change_mark(exists, value.cccd.flags, value.cccd.value_changed,
                                         cccd->flags, cccd->value_changed,
                                         cccd->chr_val_handle == changed_handle);
}

/* Écritures du stockage, filtrées par type (règles : ble_store_verdict). */
static int store_write_filtered(int obj_type, const union ble_store_value *val)
{
    ble_record_t r = {};
    const ble_addr_t *addr = NULL;
    switch (obj_type) {
    case BLE_STORE_OBJ_TYPE_OUR_SEC:
    case BLE_STORE_OBJ_TYPE_PEER_SEC:
        r.kind = BLE_REC_KEY;
        addr = &val->sec.peer_addr;
        r.authenticated = val->sec.authenticated;
        r.sc = val->sec.sc;
        r.key_size = val->sec.key_size;
        break;
    case BLE_STORE_OBJ_TYPE_CCCD:
        r.kind = BLE_REC_CCCD;
        addr = &val->cccd.peer_addr;
        break;
    case BLE_STORE_OBJ_TYPE_PEER_ADDR:
        r.kind = BLE_REC_PEER_ADDR;
        addr = &val->rpa_rec.peer_addr;
        break;
    case BLE_STORE_OBJ_TYPE_LOCAL_IRK:
        r.kind = BLE_REC_LOCAL_IRK;
        break;
    default:
        r.kind = BLE_REC_OTHER;
        break;
    }
    r.forgetting = forgetting();
    portENTER_CRITICAL(&s_sec_mux);
    r.link_rejected = ble_any_rejected(&s_links);
    portEXIT_CRITICAL(&s_sec_mux);
    if (addr != NULL) {
        r.addr_zero = addr_is_zero(addr);
        if (r.kind != BLE_REC_KEY && !r.addr_zero) r.peer_bonded = bonded_in_store(addr);
    }

    switch (ble_store_verdict(&r)) {
    case BLE_STORE_SKIP:   return 0;
    case BLE_STORE_REFUSE: return BLE_HS_EREJECT;
    default:               break;
    }
    if (r.kind == BLE_REC_CCCD && only_marks_a_change(&val->cccd)) return 0;
    if (r.kind == BLE_REC_KEY) {
        /* La pile n'écrit pas en NVS une entrée remplacée (nombre inchangé) :
         * l'ancienne est supprimée d'abord. */
        union ble_store_key old = {};
        old.sec.peer_addr = *addr;
        const int del = s_store_delete(obj_type, &old);
        if (del != 0 && del != BLE_HS_ENOENT) return del;
    }
    const int rc = s_store_write(obj_type, val);
    /* Table des abonnements pleine : non mémorisé, l'abonnement reste valable.
     * Ne pas passer par le rappel de statut : rendre 0 y ferait réessayer
     * sans fin (ble_store_write). */
    if (rc == BLE_HS_ESTORE_CAP && r.kind == BLE_REC_CCCD) return 0;
    return rc;
}

/* Suppressions du stockage (règles : ble_delete_verdict). */
static int store_delete_filtered(int obj_type, const union ble_store_key *key)
{
    ble_record_kind_t kind = BLE_REC_OTHER;
    bool single_cccd = false;
    if (obj_type == BLE_STORE_OBJ_TYPE_CCCD) {
        kind = BLE_REC_CCCD;
        single_cccd = !addr_is_zero(&key->cccd.peer_addr) && key->cccd.chr_val_handle != 0 &&
                      key->cccd.idx == 0;
    } else if (obj_type == BLE_STORE_OBJ_TYPE_PEER_ADDR) {
        kind = BLE_REC_PEER_ADDR;
    }
    portENTER_CRITICAL(&s_sec_mux);
    const bool rejected = ble_any_rejected(&s_links);
    portEXIT_CRITICAL(&s_sec_mux);

    switch (ble_delete_verdict(kind, single_cccd, rejected, forgetting())) {
    case BLE_DELETE_IGNORE: return 0;
    case BLE_DELETE_ABSENT: return BLE_HS_ENOENT;
    default:                break;
    }
    const int rc = s_store_delete(obj_type, key);
    return ble_delete_absent_is_ok(rc == BLE_HS_ENOENT, single_cccd) ? 0 : rc;
}

/* Retire la liaison d'une adresse en la gardant de côté. */
static bool bond_set_aside(uint16_t conn, const ble_addr_t *addr)
{
    saved_bond_t b = {};
    struct ble_store_key_sec key = {};
    key.peer_addr = *addr;
    b.addr = *addr;
    b.has_our = ble_store_read_our_sec(&key, &b.our) == 0;
    b.has_peer = ble_store_read_peer_sec(&key, &b.peer) == 0;
    struct ble_store_key_rpa_rec rpa_key = {};
    rpa_key.peer_rpa_addr = *addr;
    b.has_rpa = ble_store_read_rpa_rec(&rpa_key, &b.rpa) == 0;
    if (!b.has_our && !b.has_peer) return false;

    portENTER_CRITICAL(&s_sec_mux);
    const bool ok = ble_aside_may_take(&s_aside, &s_passkey, forgetting(), conn, now_ms());
    if (ok) {
        ble_aside_take(&s_aside, conn);
        s_saved = b;
    }
    portEXIT_CRITICAL(&s_sec_mux);
    return ok;
}

/* La liaison rendue est-elle bien celle du stockage ? */
static bool bond_read_back(const saved_bond_t *b)
{
    struct ble_store_key_sec key = {};
    struct ble_store_value_sec v = {};
    key.peer_addr = b->addr;
    if (b->has_our && (ble_store_read_our_sec(&key, &v) != 0 ||
                       memcmp(v.ltk, b->our.ltk, sizeof(v.ltk)) != 0)) {
        return false;
    }
    if (b->has_peer && (ble_store_read_peer_sec(&key, &v) != 0 ||
                        memcmp(v.ltk, b->peer.ltk, sizeof(v.ltk)) != 0)) {
        return false;
    }
    return true;
}

/* Fin du réappairage de ce lien : liaison rendue ou oubliée. */
static void bond_settle(uint16_t conn, bool failed)
{
    /* Seule la tâche NimBLE appelle : la liaison ne change pas entre les deux
     * prises du verrou, sinon par un oubli, qui l'emporte. */
    portENTER_CRITICAL(&s_sec_mux);
    const bool mine = s_aside.active && s_aside.conn == conn;
    const saved_bond_t b = s_saved;
    portEXIT_CRITICAL(&s_sec_mux);
    if (!mine) return;

    const bool has_bond = peer_is_bonded(&b.addr);

    portENTER_CRITICAL(&s_sec_mux);
    const ble_aside_end_t end = ble_aside_settle(&s_aside, conn, failed, has_bond,
                                                 forgetting());
    if (end != BLE_ASIDE_NOT_MINE) s_saved = {};
    portEXIT_CRITICAL(&s_sec_mux);
    if (end != BLE_ASIDE_RESTORE) return;

    /* Les codes de retour ne disent pas tout : le stockage est relu */
    if (b.has_our) ble_store_write_our_sec(&b.our);
    if (b.has_peer) ble_store_write_peer_sec(&b.peer);
    if (b.has_rpa) ble_store_write_rpa_rec(&b.rpa);
    ESP_LOGW(TAG, "Réappairage non abouti : ancienne liaison %s",
             bond_read_back(&b) ? "rendue" : "NON rendue");
}

/* Table pleine : le nouvel appareil est refusé, aucun ancien n'est évincé. */
static int store_status_cb(struct ble_store_status_event *event, void *arg)
{
    (void)arg;
    if (event->event_code == BLE_STORE_EVENT_FULL) {
        const int type = event->full.obj_type;
        if (type != BLE_STORE_OBJ_TYPE_OUR_SEC && type != BLE_STORE_OBJ_TYPE_PEER_SEC) {
            return 0;
        }
        /* La pile compte les procédures en cours comme des liaisons : seules
         * les liaisons enregistrées décident. L'écriture reste bornée par la
         * table (ESTORE_CAP). */
        int ours = 0, peers = 0;
        if (ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &ours) == 0 &&
            ble_store_util_count(BLE_STORE_OBJ_TYPE_PEER_SEC, &peers) == 0 &&
            ours < CONFIG_BT_NIMBLE_MAX_BONDS && peers < CONFIG_BT_NIMBLE_MAX_BONDS) {
            return 0;
        }
        struct ble_gap_conn_desc desc;
        if (ble_gap_conn_find(event->full.conn_handle, &desc) == 0 &&
            peer_is_bonded(&desc.peer_id_addr)) {
            return 0; /* réappairage d'un appareil connu : sa place est prise */
        }
        ESP_LOGW(TAG, "Table des liaisons pleine : appairage refusé "
                 "(« oublier tous les appareils » à l'écran)");
    }
    return BLE_HS_ESTORE_CAP;
}

/* Liens non appairés et code affiché : bornés dans le temps. */
static void security_timer_cb(void *arg)
{
    (void)arg;
    uint16_t drop[BLE_LOGIC_MAX_LINKS + 1];
    int n = 0;

    portENTER_CRITICAL(&s_sec_mux);
    const int64_t now = now_ms();
    if (ble_passkey_expired(&s_passkey, now)) {
        drop[n++] = s_passkey.conn;
        ble_pairing_failed(&s_window, &s_passkey, s_passkey.conn, now);
    }
    const bool open = ble_window_is_open(&s_window, now);
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        const int64_t timeout = ble_unpaired_timeout_ms(&s_links, &s_links.link[i], open,
                                                        UNPAIRED_TIMEOUT_MS, UNPAIRED_SHORT_MS);
        if (ble_link_unpaired_expired(&s_links.link[i], &s_passkey, now, timeout)) {
            drop[n++] = s_links.link[i].conn;
        }
    }
    portEXIT_CRITICAL(&s_sec_mux);

    for (int i = 0; i < n; i++) {
        ESP_LOGW(TAG, "Lien conn=%d non appairé à temps : déconnexion", drop[i]);
        drop_link(drop[i]);
    }
}

esp_err_t bmu_ble_open_pairing_window(void)
{
    if (!s_started.load()) return ESP_ERR_INVALID_STATE;
    portENTER_CRITICAL(&s_sec_mux);
    ble_window_open(&s_window, now_ms(), PAIRING_WINDOW_MS);
    portEXIT_CRITICAL(&s_sec_mux);
    ESP_LOGW(TAG, "Fenêtre d'appairage ouverte %d s", CONFIG_BMU_BLE_PAIRING_WINDOW_S);
    return ESP_OK;
}

void bmu_ble_get_pairing_status(bmu_ble_pairing_status_t *out)
{
    if (out == NULL) return;
    *out = {};
    if (!s_started.load()) return;
    portENTER_CRITICAL(&s_sec_mux);
    const int64_t now = now_ms();
    out->window_open = ble_window_is_open(&s_window, now);
    out->window_remaining_s = ble_window_remaining_s(&s_window, now);
    out->code_visible = s_passkey.active && !ble_passkey_expired(&s_passkey, now);
    out->code = out->code_visible ? s_passkey.code : 0;
    out->failures = s_window.failures;
    out->blocked = ble_window_blocked(&s_window, now);
    out->refused_other = out->window_open && s_window.refused_other;
    portEXIT_CRITICAL(&s_sec_mux);
    out->bonds = bond_count();
    out->forget = (bmu_ble_forget_state_t)s_forget.load();
}

static bool links_empty(void)
{
    portENTER_CRITICAL(&s_sec_mux);
    const bool empty = ble_links_empty(&s_links);
    portEXIT_CRITICAL(&s_sec_mux);
    return empty;
}

/* Exécutée avec s_forget à RUNNING : le filtre refuse toute nouvelle clé, aucun
 * code ni mise de côté n'est accepté et les connexions entrantes sont coupées. */
static bool forget_all(void)
{
    /* La liaison mise de côté ne doit pas revenir */
    uint16_t conns[BLE_LOGIC_MAX_LINKS];
    int nc = 0;
    portENTER_CRITICAL(&s_sec_mux);
    s_aside = {};
    s_saved = {};
    ble_window_close(&s_window);
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (s_links.link[i].used) conns[nc++] = s_links.link[i].conn;
    }
    portEXIT_CRITICAL(&s_sec_mux);
    for (int i = 0; i < nc; i++) drop_link(conns[i]);

    /* Attente bornée de la fin des liens (5 s) */
    for (int i = 0; i < 100 && !links_empty(); i++) vTaskDelay(pdMS_TO_TICKS(50));
    const bool closed = links_empty();
    if (!closed) ESP_LOGE(TAG, "Liens encore ouverts avant l'effacement");

    ble_addr_t peers[CONFIG_BT_NIMBLE_MAX_BONDS];
    int n = 0;
    bool ok = ble_store_util_bonded_peers(peers, &n, CONFIG_BT_NIMBLE_MAX_BONDS) == 0;
    for (int i = 0; ok && i < n; i++) {
        const int rc = ble_gap_unpair(&peers[i]); /* coupe aussi le lien */
        if (rc != 0) ESP_LOGE(TAG, "ble_gap_unpair rc=%d", rc);
    }

    /* Restes et orphelins. Une clé nulle vaut joker pour les clés et les
     * abonnements ; pour les adresses elle ne retrouve que celles à champ nul,
     * les autres partant avec leur liaison (ble_gap_unpair). */
    union ble_store_key any;
    memset(&any, 0, sizeof(any));
    static const int TYPES[] = {
        BLE_STORE_OBJ_TYPE_OUR_SEC, BLE_STORE_OBJ_TYPE_PEER_SEC,
        BLE_STORE_OBJ_TYPE_CCCD, BLE_STORE_OBJ_TYPE_PEER_ADDR,
    };
    for (const int type : TYPES) {
        const int rc = ble_store_util_delete_all(type, &any);
        if (rc != 0) {
            ESP_LOGE(TAG, "Effacement type %d : rc=%d", type, rc);
            ok = false;
        }
    }

    return ok && closed && bond_count() == 0;
}

static void forget_task(void *arg)
{
    (void)arg;
    const bool ok = forget_all();
    ESP_LOGW(TAG, "Liaisons effacées : %s", ok ? "OK" : "échec");
    s_forget.store(ok ? BMU_BLE_FORGET_DONE : BMU_BLE_FORGET_FAILED);
    vTaskDelete(NULL);
}

esp_err_t bmu_ble_forget_all_start(void)
{
    if (!s_started.load()) return ESP_ERR_INVALID_STATE;
    if (s_forget.exchange(BMU_BLE_FORGET_RUNNING) == BMU_BLE_FORGET_RUNNING) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskCreate(forget_task, "ble_forget", 4096, NULL, 2, NULL) != pdPASS) {
        s_forget.store(BMU_BLE_FORGET_FAILED);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* Lecture seule, publiée sans appairage : ni code, ni adresse. */
void bmu_ble_get_pairing_public(bmu_ble_pairing_public_t *out)
{
    *out = {};
    out->capacity = CONFIG_BT_NIMBLE_MAX_BONDS;
    if (!s_started.load()) return;
    portENTER_CRITICAL(&s_sec_mux);
    const int64_t now = now_ms();
    out->window_open = ble_window_is_open(&s_window, now);
    out->window_remaining_s = (uint16_t)ble_window_remaining_s(&s_window, now);
    out->failures = s_window.failures;
    portEXIT_CRITICAL(&s_sec_mux);
    out->bonds = bond_count();
}

bool bmu_ble_switch_rate_ok(uint16_t conn_handle, bool on)
{
    portENTER_CRITICAL(&s_sec_mux);
    const bool ok = ble_switch_allowed(ble_link_find(&s_links, conn_handle), on, now_ms(),
                                       CONFIG_BMU_BLE_SWITCH_MIN_INTERVAL_MS);
    portEXIT_CRITICAL(&s_sec_mux);
    return ok;
}

/* ── Appairage : saisie de code et résultat ──────────────────────── */

static void on_passkey_action(uint16_t conn, uint8_t action)
{
    ble_code_verdict_t verdict = BLE_CODE_REFUSE;
    uint16_t holder = 0;
    struct ble_sm_io io = {};
    io.action = action;

    if (action == BLE_SM_IOACT_DISP) {
        uint32_t code = 0;
        while (!ble_passkey_from_random(esp_random(), &code)) { }
        portENTER_CRITICAL(&s_sec_mux);
        verdict = ble_code_request(&s_window, &s_passkey, &s_aside, forgetting(), conn,
                                   code, now_ms());
        holder = s_aside.conn;
        portEXIT_CRITICAL(&s_sec_mux);
        io.passkey = code;
    }

    if (verdict != BLE_CODE_ACCEPT) {
        ESP_LOGW(TAG, "Appairage refusé conn=%d action=%d (fenêtre fermée ou occupée)",
                 conn, action);
        if (verdict == BLE_CODE_REFUSE_DROP_HOLDER) drop_link(holder);
        drop_link(conn);
        return;
    }

    const int rc = ble_sm_inject_io(conn, &io);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_sm_inject_io conn=%d rc=%d", conn, rc);
        portENTER_CRITICAL(&s_sec_mux);
        ble_passkey_clear(&s_passkey, conn);
        portEXIT_CRITICAL(&s_sec_mux);
        drop_link(conn);
    }
}

static void on_encryption_change(uint16_t conn, int status)
{
    struct ble_gap_conn_desc desc;
    const bool found = ble_gap_conn_find(conn, &desc) == 0;
    const ble_enc_action_t action =
        ble_enc_action(status, found && desc.sec_state.encrypted,
                       found && desc.sec_state.authenticated);
    const bool secured = action == BLE_ENC_ACCEPT;

    portENTER_CRITICAL(&s_sec_mux);
    ble_link_t *link = ble_link_find(&s_links, conn);
    if (link) {
        link->secured = secured;
        if (action == BLE_ENC_DROP) link->rejected = true;
    }
    if (secured) {
        if (ble_passkey_clear(&s_passkey, conn)) ble_window_close(&s_window);
    } else {
        ble_pairing_failed(&s_window, &s_passkey, conn, now_ms());
    }
    portEXIT_CRITICAL(&s_sec_mux);

    ESP_LOGI(TAG, "Chiffrement conn=%d status=%d authentifié=%d", conn, status, secured);
    bond_settle(conn, !secured);

    /* Lien chiffré sans code : coupé, et rien n'est effacé. Rien n'a été
     * écrit, et l'adresse du lien est celle que le pair a annoncée. */
    if (action == BLE_ENC_DROP) drop_link(conn);
}

bmu_protection_ctx_t  *bmu_ble_get_prot(void)   { return s_prot; }
bmu_battery_manager_t *bmu_ble_get_mgr(void)    { return s_mgr; }
uint8_t                bmu_ble_get_nb_ina(void)  { return s_nb_ina; }
void                   bmu_ble_set_nb_ina(uint8_t n) { s_nb_ina = n; }

/* ── Forward declarations ────────────────────────────────────────── */
static void start_advertising(void);
static void on_sync(void);
static void on_reset(int reason);
static int  ble_gap_event_handler(struct ble_gap_event *event, void *arg);
static void nimble_host_task(void *param);

/* ── Advertising ─────────────────────────────────────────────────── */
static void start_advertising(void)
{
    /* Advertise uniquement si on n'a pas atteint le max de connexions */
    if (s_connected_count.load() >= CONFIG_BMU_BLE_MAX_CONNECTIONS) {
        ESP_LOGI(TAG, "Max connections atteint (%d), advertising stoppe",
                 CONFIG_BMU_BLE_MAX_CONNECTIONS);
        return;
    }

    struct ble_gap_adv_params adv_params = {};
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;   /* Connectable undirected */
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;   /* General discoverable */
    adv_params.itvl_min  = BLE_GAP_ADV_ITVL_MS(50); /* 50 ms */
    adv_params.itvl_max  = BLE_GAP_ADV_ITVL_MS(100);/* 100 ms */

    /* Advertising data : flags + nom (inclut le device name pour multi-BMU) */
    static char ble_name[BLE_NAME_SIZE];
    bmu_ble_compose_name(ble_name, sizeof(ble_name), BLE_NAME_MAX);
    struct ble_hs_adv_fields fields = {};
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.name = (const uint8_t *)ble_name;
    fields.name_len = strlen(ble_name);
    fields.name_is_complete = 1;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields: rc=%d", rc);
        return;
    }

    /* Scan response : UUID 128-bit du service Battery */
    struct ble_hs_adv_fields rsp_fields = {};
    static ble_uuid128_t batt_svc_uuid = BMU_BLE_UUID128_DECLARE(0x01, 0x00);
    rsp_fields.uuids128 = &batt_svc_uuid;
    rsp_fields.num_uuids128 = 1;
    rsp_fields.uuids128_is_complete = 1;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_rsp_set_fields: rc=%d", rc);
        /* Pas fatal — on continue sans scan response */
    }

    rc = ble_gap_adv_start(BLE_OWN_ADDR_PUBLIC, NULL, BLE_HS_FOREVER,
                           &adv_params, ble_gap_event_handler, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "ble_gap_adv_start: rc=%d", rc);
    } else {
        ESP_LOGI(TAG, "Advertising demarre: '%s'", ble_name);
    }
}

/* ── GAP Event Handler ───────────────────────────────────────────── */
static int ble_gap_event_handler(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            s_connected_count.fetch_add(1);
            ESP_LOGI(TAG, "Client connecte (conn_handle=%d, total=%d)",
                     event->connect.conn_handle, s_connected_count.load());

            /* Demarrer les timers de notification si c'est le premier client */
            if (s_connected_count.load() == 1) {
                bmu_ble_battery_notify_start();
                bmu_ble_system_notify_start();
                bmu_ble_victron_gatt_notify_start();
                bmu_ble_park_notify_start();
            }

            const uint16_t conn = event->connect.conn_handle;
            portENTER_CRITICAL(&s_sec_mux);
            const bool window_open = ble_window_is_open(&s_window, now_ms());
            const bool tracked = ble_link_add(&s_links, conn, now_ms());
            portEXIT_CRITICAL(&s_sec_mux);
            if (!tracked || forgetting()) drop_link(conn);

            struct ble_gap_conn_desc desc;
            const bool found = tracked && ble_gap_conn_find(conn, &desc) == 0;
            const bool bonded = found && peer_is_bonded(&desc.peer_id_addr);
            if (bonded) {
                portENTER_CRITICAL(&s_sec_mux);
                ble_link_t *link = ble_link_find(&s_links, conn);
                if (link) link->bonded = true;
                portEXIT_CRITICAL(&s_sec_mux);
                /* Libère sans attendre la procédure de sécurité d'un inconnu */
                security_timer_cb(NULL);
            }

            /* Sécurité demandée seulement à un appareil déjà lié, ou fenêtre
             * ouverte : un inconnu peut lire la télémétrie sans être invité à
             * s'appairer (il l'est à sa première lecture protégée). */
            if (found && (window_open || bonded)) {
                ble_gap_security_initiate(conn);
            }

            /* Reprendre l'advertising si places restantes */
            start_advertising();
        } else {
            ESP_LOGW(TAG, "Connexion echouee: status=%d", event->connect.status);
            start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        portENTER_CRITICAL(&s_sec_mux);
        ble_pairing_failed(&s_window, &s_passkey, event->disconnect.conn.conn_handle,
                           now_ms());
        ble_link_remove(&s_links, event->disconnect.conn.conn_handle);
        portEXIT_CRITICAL(&s_sec_mux);
        bmu_ble_control_on_disconnect(event->disconnect.conn.conn_handle);
        bmu_ble_park_on_disconnect(event->disconnect.conn.conn_handle);
        bond_settle(event->disconnect.conn.conn_handle, true);
        s_connected_count.fetch_sub(1);
        ESP_LOGI(TAG, "Client deconnecte (reason=0x%02x, total=%d)",
                 event->disconnect.reason, s_connected_count.load());

        /* Stopper les timers si plus aucun client */
        if (s_connected_count.load() <= 0) {
            s_connected_count.store(0);
            bmu_ble_battery_notify_stop();
            bmu_ble_system_notify_stop();
            bmu_ble_victron_gatt_notify_stop();
            bmu_ble_park_notify_stop();
        }

        start_advertising();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGD(TAG, "Advertising termine — redemarrage");
        start_advertising();
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        on_encryption_change(event->enc_change.conn_handle, event->enc_change.status);
        return 0;

    case BLE_GAP_EVENT_PASSKEY_ACTION:
        on_passkey_action(event->passkey.conn_handle, event->passkey.params.action);
        return 0;

    case BLE_GAP_EVENT_PARING_COMPLETE: /* orthographe de NimBLE */
        /* En cas de succès, ENC_CHANGE suit et ferme la fenêtre. Émis avant
         * l'enregistrement des clés et des abonnements : un lien sans code est
         * marqué ici. */
        if (event->pairing_complete.status == 0) {
            struct ble_gap_conn_desc desc;
            if (ble_gap_conn_find(event->pairing_complete.conn_handle, &desc) == 0 &&
                !desc.sec_state.authenticated) {
                portENTER_CRITICAL(&s_sec_mux);
                ble_link_t *link = ble_link_find(&s_links, event->pairing_complete.conn_handle);
                if (link) link->rejected = true;
                portEXIT_CRITICAL(&s_sec_mux);
            }
        } else {
            portENTER_CRITICAL(&s_sec_mux);
            ble_pairing_failed(&s_window, &s_passkey, event->pairing_complete.conn_handle,
                               now_ms());
            portEXIT_CRITICAL(&s_sec_mux);
            bond_settle(event->pairing_complete.conn_handle, true);
            ESP_LOGW(TAG, "Appairage échoué conn=%d status=%d",
                     event->pairing_complete.conn_handle, event->pairing_complete.status);
        }
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* Remplacer une liaison exige la fenêtre et un appairage à code. La
         * demande n'est pas encore prouvée : l'ancienne liaison est gardée de
         * côté et rendue si l'appairage n'aboutit pas. */
        const uint16_t conn = event->repeat_pairing.conn_handle;
        struct ble_gap_conn_desc desc;
        const bool found = ble_gap_conn_find(conn, &desc) == 0;

        ble_repeat_request_t req = {};
        req.authenticated = event->repeat_pairing.new_authenticated;
        req.sc = event->repeat_pairing.new_sc;
        req.bonding = event->repeat_pairing.new_bonding;
        req.key_size = event->repeat_pairing.new_key_size;
        req.addr_zero = !found || addr_is_zero(&desc.peer_id_addr);
        portENTER_CRITICAL(&s_sec_mux);
        req.window_open = ble_window_is_open(&s_window, now_ms());
        const ble_link_t *link = ble_link_find(&s_links, conn);
        req.link_rejected = link == NULL || link->rejected;
        portEXIT_CRITICAL(&s_sec_mux);

        if (!ble_repeat_pairing_allowed(&req) || !bond_set_aside(conn, &desc.peer_id_addr)) {
            ESP_LOGW(TAG, "Réappairage refusé conn=%d", conn);
            return BLE_GAP_REPEAT_PAIRING_IGNORE;
        }
        if (ble_store_util_delete_peer(&desc.peer_id_addr) != 0) {
            bond_settle(conn, true);
            return BLE_GAP_REPEAT_PAIRING_IGNORE;
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }

    case BLE_GAP_EVENT_SUBSCRIBE:
        ESP_LOGD(TAG, "Subscribe: conn=%d attr=%d cur_notify=%d",
                 event->subscribe.conn_handle,
                 event->subscribe.attr_handle,
                 event->subscribe.cur_notify);
        bmu_ble_control_on_subscribe(event->subscribe.conn_handle,
                                     event->subscribe.attr_handle,
                                     event->subscribe.cur_notify);
        bmu_ble_park_on_subscribe(event->subscribe.conn_handle,
                                  event->subscribe.attr_handle,
                                  event->subscribe.cur_notify);
        return 0;

    default:
        return 0;
    }
}

/* La table peut avoir changé avec le firmware : les appareils liés, qui la
 * gardent en mémoire, sont invités à la redécouvrir à leur prochaine
 * connexion. Fait à chaque démarrage, la marque ne tenant qu'en RAM. */
static void announce_service_changed(void)
{
    static const ble_uuid16_t gatt_svc = BLE_UUID16_INIT(0x1801);
    static const ble_uuid16_t changed_chr =
        BLE_UUID16_INIT(BLE_SVC_GATT_CHR_SERVICE_CHANGED_UUID16);
    uint16_t handle = 0;
    const int rc = ble_gatts_find_chr(&gatt_svc.u, &changed_chr.u, NULL, &handle);
    if (rc != 0) {
        ESP_LOGE(TAG, "Service Changed introuvable rc=%d", rc);
        return;
    }
    s_svc_changed_handle.store(handle);
    ble_svc_gatt_changed(0x0001, 0xFFFF);
}

/* ── Callbacks host sync/reset ───────────────────────────────────── */
static void on_sync(void)
{
    /* S'assurer qu'on a une adresse valide */
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_util_ensure_addr: rc=%d", rc);
        return;
    }

    uint8_t addr[6] = {};
    uint8_t addr_type = 0;
    rc = ble_hs_id_infer_auto(0, &addr_type);
    if (rc == 0) {
        ble_hs_id_copy_addr(addr_type, addr, NULL);
        ESP_LOGI(TAG, "Adresse BLE: %02x:%02x:%02x:%02x:%02x:%02x (type=%d)",
                 addr[5], addr[4], addr[3], addr[2], addr[1], addr[0], addr_type);
    }

    announce_service_changed();
    start_advertising();
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset: reason=%d", reason);
}

/* ── NimBLE host task ────────────────────────────────────────────── */
static void nimble_host_task(void *param)
{
    ESP_LOGI(TAG, "NimBLE host task demarree");
    nimble_port_run();              /* Bloque jusqu'a arret */
    nimble_port_freertos_deinit();
}

/* ══════════════════════════════════════════════════════════════════ */
/* ── API publique ─────────────────────────────────────────────────── */
/* ══════════════════════════════════════════════════════════════════ */

esp_err_t bmu_ble_init(bmu_protection_ctx_t *prot,
                        bmu_battery_manager_t *mgr,
                        uint8_t nb_ina)
{
    if (!prot || !mgr) {
        return ESP_ERR_INVALID_ARG;
    }

    s_prot   = prot;
    s_mgr    = mgr;
    s_nb_ina = nb_ina;

    ESP_LOGI(TAG, "Init NimBLE BLE — %d batteries, max %d connexions",
             nb_ina, CONFIG_BMU_BLE_MAX_CONNECTIONS);

    /* 1. Initialiser le stack NimBLE */
    int rc = nimble_port_init();
    if (rc != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init: rc=%d", rc);
        return ESP_FAIL;
    }

    /* 2. Configurer le host */
    ble_hs_cfg.reset_cb  = on_reset;
    ble_hs_cfg.sync_cb   = on_sync;

    /* Liaisons : relues de NVS (CONFIG_BT_NIMBLE_NVS_PERSIST) */
    ble_store_config_init();
    s_store_write = ble_hs_cfg.store_write_cb;
    s_store_read = ble_hs_cfg.store_read_cb;
    s_store_delete = ble_hs_cfg.store_delete_cb;
    if (s_store_write == NULL || s_store_read == NULL || s_store_delete == NULL) {
        ESP_LOGE(TAG, "Stockage des liaisons absent");
        return ESP_FAIL;
    }
    ble_hs_cfg.store_write_cb = store_write_filtered;
    ble_hs_cfg.store_delete_cb = store_delete_filtered;
    ble_hs_cfg.store_status_cb = store_status_cb;

    /* 3. Security Manager : Secure Connections, code affiché (MITM).
     * L'appairage hérité est désactivé par CONFIG_BT_NIMBLE_SM_LEGACY=n. */
    ble_hs_cfg.sm_io_cap        = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding       = 1;
    ble_hs_cfg.sm_mitm          = 1;
    ble_hs_cfg.sm_sc            = 1;
    ble_hs_cfg.sm_our_key_dist  = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    /* 4. Configurer le nom GAP */
    ble_svc_gap_init();
    ble_svc_gatt_init();
    {
        char gap_name[BLE_NAME_SIZE];
        bmu_ble_compose_name(gap_name, sizeof(gap_name), BLE_NAME_MAX);
        ble_svc_gap_device_name_set(gap_name);
    }

    /* 5. Construire et enregistrer la table GATT unifiee */
    /* NimBLE attend un tableau termine par un element {0} */
    static struct ble_gatt_svc_def gatt_svcs[6]; /* 5 services max + terminateur */
    int svc_idx = 0;

    const struct ble_gatt_svc_def *batt_svc = bmu_ble_battery_svc_defs();
    const struct ble_gatt_svc_def *sys_svc  = bmu_ble_system_svc_defs();
    const struct ble_gatt_svc_def *ctrl_svc = bmu_ble_control_svc_defs();

    gatt_svcs[svc_idx++] = batt_svc[0];
    gatt_svcs[svc_idx++] = sys_svc[0];
    gatt_svcs[svc_idx++] = ctrl_svc[0];

#ifdef CONFIG_BMU_VICTRON_GATT_ENABLED
    const struct ble_gatt_svc_def *vic_svc = bmu_ble_victron_gatt_svc_defs();
    if (vic_svc != NULL) {
        gatt_svcs[svc_idx++] = vic_svc[0];
    }
#endif

    /* Toujours en dernier : les handles des services précédents ne bougent pas */
    gatt_svcs[svc_idx++] = bmu_ble_park_svc_defs()[0];

    memset(&gatt_svcs[svc_idx], 0, sizeof(struct ble_gatt_svc_def));

    rc = ble_gatts_count_cfg(gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg: rc=%d", rc);
        return ESP_FAIL;
    }

    rc = ble_gatts_add_svcs(gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs: rc=%d", rc);
        return ESP_FAIL;
    }

    const esp_timer_create_args_t sec_args = {
        .callback = security_timer_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "ble_sec",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&sec_args, &s_sec_timer) != ESP_OK ||
        esp_timer_start_periodic(s_sec_timer, 1000000) != ESP_OK) {
        ESP_LOGE(TAG, "Timer de surveillance BLE non démarré : BLE non lancé");
        return ESP_FAIL;
    }
    s_started.store(true);

    /* 6. Demarrer le host NimBLE dans une tache FreeRTOS */
    nimble_port_freertos_init(nimble_host_task);

    ESP_LOGI(TAG, "NimBLE initialise — services GATT enregistres");
    return ESP_OK;
}

bool bmu_ble_is_connected(void)
{
    return s_connected_count.load() > 0;
}

int bmu_ble_connected_count(void)
{
    return s_connected_count.load();
}

#endif /* CONFIG_BMU_BLE_ENABLED */
