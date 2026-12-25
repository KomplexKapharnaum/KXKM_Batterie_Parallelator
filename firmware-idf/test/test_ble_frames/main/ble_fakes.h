/**
 * Everything the production BLE services call, faked: protection accessors read
 * a context filled by the test, NimBLE records what is sent. Shared by
 * test_ble_notify and test_ble_frames; include it in one translation unit.
 */
#pragma once
#include <cstring>
#include <cstdio>

#include "bmu_ble_internal.h"
#include "bmu_ble_victron_gatt.h"
#include "bmu_ble_victron_scan.h"
#include "bmu_climate.h"
#include "bmu_config.h"
#include "bmu_rint.h"
#include "bmu_soh.h"
#include "bmu_vedirect.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "host/ble_hs.h"

/* ── Parc ──────────────────────────────────────────────────────────── */
static bmu_protection_ctx_t f_prot;
static bmu_battery_manager_t f_mgr;
static bmu_ina237_t f_ina[BMU_MAX_BATTERIES];
static bmu_tca9535_handle_t f_tca[BMU_MAX_TCA];
static bool f_topology_ok;
static float f_ah_d[BMU_MAX_BATTERIES], f_ah_c[BMU_MAX_BATTERIES];
static bmu_rint_result_t f_rint[BMU_MAX_BATTERIES];
static float f_soh[BMU_MAX_BATTERIES];
static char f_label[BMU_MAX_BATTERIES][BMU_CONFIG_BATLABEL_MAX];
static char f_name[33];
static bmu_vedirect_data_t f_solar;
static bool f_solar_on;
static bmu_vic_device_t f_vic[4];
static int f_nb_vic;
static bool f_climate_on;
static float f_temp;
static uint32_t f_heap;
static int64_t f_now_us;
static bmu_ble_pairing_public_t f_pairing;
static bmu_refusal_t f_refusal;
static uint8_t f_refusal_channel;
static bool f_rate_ok;
static struct ble_gap_sec_state f_link[16]; /* sécurité de chaque lien */

/* Commandes : la protection répond ce que le test a choisi. */
static esp_err_t f_wait_ret;
static int f_charge_count;
static uint32_t f_next_ticket;
static struct { bool done; esp_err_t result; } f_result[64];

static void fakes_reset(int nb)
{
    memset(&f_prot, 0, sizeof(f_prot));
    memset(f_ina, 0, sizeof(f_ina));
    memset(f_tca, 0, sizeof(f_tca));
    memset(f_ah_d, 0, sizeof(f_ah_d));
    memset(f_ah_c, 0, sizeof(f_ah_c));
    memset(f_rint, 0, sizeof(f_rint));
    memset(f_label, 0, sizeof(f_label));
    memset(&f_solar, 0, sizeof(f_solar));
    memset(f_vic, 0, sizeof(f_vic));
    memset(f_result, 0, sizeof(f_result));
    f_prot.ina_devices = f_ina;
    f_prot.tca_devices = f_tca;
    f_prot.nb_ina = (uint8_t)nb;
    f_prot.nb_tca = (uint8_t)((nb + 3) / 4);
    f_prot.store_ok = true;
    f_prot.overload_worst = -1;
    for (int b = 0; b < f_prot.nb_tca; b++) {
        f_tca[b].dev = reinterpret_cast<i2c_master_dev_handle_t>(&f_tca[b]);
    }
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) f_soh[i] = -1.0f;
    for (int i = 0; i < nb; i++) {
        f_ina[i].ready = true;
        f_prot.battery_state[i] = BMU_STATE_CONNECTED;
        f_prot.closed[i] = true;
        f_prot.battery_voltages[i] = 26000;
        f_prot.battery_currents[i] = 1.0f;
        snprintf(f_label[i], sizeof(f_label[i]), "B%d", i + 1);
    }
    snprintf(f_name, sizeof(f_name), "k-led1");
    f_topology_ok = true;
    f_solar_on = false;
    f_nb_vic = 0;
    f_climate_on = true;
    f_temp = 25.0f;
    f_heap = 150000;
    f_now_us = 3600LL * 1000000;
    f_pairing = {false, 0, 0, 0, 3};
    f_refusal = BMU_REFUSAL_UNKNOWN;
    f_refusal_channel = BMU_REFUSAL_NO_CHANNEL;
    f_rate_ok = true;
    memset(f_link, 0, sizeof(f_link));
    f_wait_ret = ESP_OK;
    f_charge_count = 0;
}

bmu_protection_ctx_t *bmu_ble_get_prot(void) { return &f_prot; }
bmu_battery_manager_t *bmu_ble_get_mgr(void) { return &f_mgr; }
uint8_t bmu_ble_get_nb_ina(void) { return f_prot.nb_ina; }
bool bmu_ble_switch_rate_ok(uint16_t, bool) { return f_rate_ok; }
void bmu_ble_get_pairing_public(bmu_ble_pairing_public_t *out) { *out = f_pairing; }
bool bmu_protection_get_refusal(bmu_protection_ctx_t *, uint32_t, bmu_refusal_t *cause,
                                uint8_t *channel)
{
    *cause = f_refusal;
    *channel = f_refusal_channel;
    return true;
}

bmu_battery_state_t bmu_protection_get_state(bmu_protection_ctx_t *c, int i) { return c->battery_state[i]; }
float bmu_protection_get_voltage(bmu_protection_ctx_t *c, int i) { return c->battery_voltages[i]; }
float bmu_protection_get_current(bmu_protection_ctx_t *c, int i) { return c->battery_currents[i]; }
esp_err_t bmu_protection_get_switch_count(bmu_protection_ctx_t *c, int i, int *n)
{
    if (c->nb_switch[i] < 0) return ESP_ERR_TIMEOUT; /* lecture impossible */
    *n = c->nb_switch[i];
    return ESP_OK;
}
bool bmu_protection_topology_ok(const bmu_protection_ctx_t *) { return f_topology_ok; }
bool bmu_protection_channel_present(const bmu_protection_ctx_t *c, int i)
{
    return i < c->nb_ina && c->ina_devices[i].ready && c->tca_devices[i / 4].dev != NULL &&
           !c->tca_devices[i / 4].lost;
}
esp_err_t bmu_protection_post(bmu_protection_ctx_t *, bmu_cmd_type_t, uint8_t, bool, uint32_t *ticket)
{
    if (ticket) *ticket = ++f_next_ticket;
    return ESP_OK;
}
esp_err_t bmu_protection_wait(bmu_protection_ctx_t *, uint32_t, uint32_t) { return f_wait_ret; }
bool bmu_protection_get_result(bmu_protection_ctx_t *, uint32_t ticket, esp_err_t *out)
{
    if (!f_result[ticket % 64].done) return false;
    *out = f_result[ticket % 64].result;
    return true;
}
bool bmu_protection_get_count(bmu_protection_ctx_t *, uint32_t, int *count)
{
    *count = f_charge_count;
    return true;
}
float bmu_battery_manager_get_last_current_a(bmu_battery_manager_t *, int i) { return f_prot.battery_currents[i]; }
float bmu_battery_manager_get_ah_discharge(bmu_battery_manager_t *, int i) { return f_ah_d[i]; }
float bmu_battery_manager_get_ah_charge(bmu_battery_manager_t *, int i) { return f_ah_c[i]; }
float bmu_soh_get_cached(int i) { return f_soh[i]; }
bmu_rint_result_t bmu_rint_get_cached(uint8_t i) { return f_rint[i]; }
esp_err_t bmu_rint_request(uint8_t) { return ESP_OK; }

const char *bmu_config_get_battery_label(int i) { return f_label[i]; }
esp_err_t bmu_config_set_battery_label(int i, const char *l)
{
    snprintf(f_label[i], sizeof(f_label[i]), "%s", l);
    return ESP_OK;
}
esp_err_t bmu_config_save_battery_labels(void) { return ESP_OK; }
const char *bmu_config_get_device_name(void) { return f_name; }
esp_err_t bmu_config_set_device_name(const char *n)
{
    snprintf(f_name, sizeof(f_name), "%s", n);
    return ESP_OK;
}
void bmu_config_get_thresholds(uint16_t *min, uint16_t *max, uint16_t *cur, uint16_t *diff)
{
    *min = BMU_MIN_VOLTAGE_MV;
    *max = BMU_MAX_VOLTAGE_MV;
    *cur = BMU_MAX_CURRENT_MA;
    *diff = BMU_VOLTAGE_DIFF_MV;
}
const bmu_vedirect_data_t *bmu_vedirect_get_data(void) { return &f_solar; }
bool bmu_vedirect_is_connected(void) { return f_solar_on; }
int bmu_vic_scan_get_devices(bmu_vic_device_t *out, int max)
{
    const int n = f_nb_vic < max ? f_nb_vic : max;
    memcpy(out, f_vic, n * sizeof(*out));
    return n;
}
bool bmu_climate_is_available(void) { return f_climate_on; }
float bmu_climate_get_temperature(void) { return f_temp; }
uint32_t esp_get_free_heap_size(void) { return f_heap; }

int ble_gap_conn_find(uint16_t conn, struct ble_gap_conn_desc *out)
{
    if (conn >= 16) return 1;
    *out = {};
    out->conn_handle = conn;
    out->sec_state = f_link[conn];
    return 0;
}

/* ── Timers ────────────────────────────────────────────────────────── */
static struct { const char *name; void (*cb)(void *); bool running; uint64_t period; } f_timer[16];
static int f_nb_timers;
int64_t esp_timer_get_time(void) { return f_now_us; }
int esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out)
{
    f_timer[f_nb_timers] = {a->name, a->callback, false, 0};
    *out = &f_timer[f_nb_timers++];
    return 0;
}
int esp_timer_start_periodic(esp_timer_handle_t h, uint64_t period)
{
    auto *t = static_cast<decltype(&f_timer[0])>(h);
    if (t->running) return 0x103;
    t->running = true;
    t->period = period;
    return 0;
}
int esp_timer_stop(esp_timer_handle_t h)
{
    static_cast<decltype(&f_timer[0])>(h)->running = false;
    return 0;
}
int esp_timer_delete(esp_timer_handle_t) { return 0; }
/* Un passage du timer s'il tourne ; faux sinon. */
__attribute__((unused)) static bool fire(const char *name)
{
    for (int i = 0; i < f_nb_timers; i++) {
        if (strcmp(f_timer[i].name, name) == 0 && f_timer[i].running) {
            f_timer[i].cb(NULL);
            return true;
        }
    }
    return false;
}

/* ── NimBLE : ce qui part ──────────────────────────────────────────── */
static uint16_t f_updated[256];
static int f_nb_updated;
static struct { uint16_t conn, handle, len; uint8_t data[200]; } f_sent[64];
static int f_nb_sent;
void ble_gatts_chr_updated(uint16_t h) { if (f_nb_updated < 256) f_updated[f_nb_updated++] = h; }
static struct os_mbuf f_tx;
struct os_mbuf *ble_hs_mbuf_from_flat(const void *buf, uint16_t len)
{
    f_tx.len = 0;
    if (len) os_mbuf_append(&f_tx, buf, len);
    return &f_tx;
}
int ble_gatts_notify_custom(uint16_t conn, uint16_t handle, struct os_mbuf *om)
{
    if (f_nb_sent < 64 && om->len <= sizeof(f_sent[0].data)) {
        f_sent[f_nb_sent].conn = conn;
        f_sent[f_nb_sent].handle = handle;
        f_sent[f_nb_sent].len = om->len;
        memcpy(f_sent[f_nb_sent].data, om->data, om->len);
        f_nb_sent++;
    }
    return 0;
}
int os_mbuf_free_chain(struct os_mbuf *) { return 0; }
int ble_hs_mbuf_to_flat(const struct os_mbuf *om, void *flat, uint16_t max_len, uint16_t *out_len)
{
    if (om->len > max_len) return 1;
    memcpy(flat, om->data, om->len);
    *out_len = om->len;
    return 0;
}

/* ── Accès aux caractéristiques ────────────────────────────────────── */
/* Attribue les handles comme la pile : dans l'ordre d'enregistrement. */
static void assign_handles(const struct ble_gatt_svc_def *const *svcs, int n)
{
    uint16_t h = 100;
    for (int s = 0; s < n; s++) {
        for (const struct ble_gatt_chr_def *c = svcs[s][0].characteristics; c->uuid; c++, h++) {
            if (c->val_handle) *c->val_handle = h;
        }
    }
}
/* Suffixe 16 bits d'un UUID KXKM. */
static uint16_t suffix_of(const ble_uuid_t *u)
{
    const ble_uuid128_t *u128 = reinterpret_cast<const ble_uuid128_t *>(u);
    return (uint16_t)(u128->value[10] | (u128->value[11] << 8));
}
static const struct ble_gatt_chr_def *find_chr(const struct ble_gatt_svc_def *svc, uint16_t suffix)
{
    for (const struct ble_gatt_chr_def *c = svc[0].characteristics; c->uuid; c++) {
        if (suffix_of(c->uuid) == suffix) return c;
    }
    return NULL;
}
static struct os_mbuf f_om;
static int gatt_read(const struct ble_gatt_chr_def *c)
{
    f_om.len = 0;
    struct ble_gatt_access_ctxt ctxt = {BLE_GATT_ACCESS_OP_READ_CHR, &f_om};
    return c->access_cb(BLE_HS_CONN_HANDLE_NONE, 0, &ctxt, c->arg);
}
static int gatt_write(const struct ble_gatt_chr_def *c, uint16_t conn, const void *data, uint16_t len)
{
    static struct os_mbuf om;
    om.len = 0;
    os_mbuf_append(&om, data, len);
    struct ble_gatt_access_ctxt ctxt = {BLE_GATT_ACCESS_OP_WRITE_CHR, &om};
    return c->access_cb(conn, 0, &ctxt, c->arg);
}
