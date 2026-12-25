/**
 * BLE SOH characteristic (0x003A): compiles the production
 * bmu_ble_battery_svc.cpp and reads the characteristic through the access
 * callback of its service table. The byte layout is the contract with the app.
 */
#include <unity.h>
#include <cstring>

#define CONFIG_BMU_BLE_ENABLED             1
#define CONFIG_BMU_BLE_SOH_ENABLED         1
#define CONFIG_BMU_RINT_ENABLED            1
#define CONFIG_BMU_BLE_RINT_MIN_INTERVAL_S 10

#include "esp_timer.h"
int esp_timer_stop(esp_timer_handle_t) { return 0; }

#include "../../../components/bmu_ble/bmu_ble_battery_svc.cpp"

/* ── Fakes ─────────────────────────────────────────────────────────── */
int64_t esp_timer_get_time(void) { return 0; }
int esp_timer_create(const esp_timer_create_args_t *, esp_timer_handle_t *out) { *out = NULL; return 0; }
int esp_timer_start_periodic(esp_timer_handle_t, uint64_t) { return 0; }

static uint8_t s_nb;
static float s_soh[BMU_MAX_BATTERIES];
static bmu_rint_result_t s_rint[BMU_MAX_BATTERIES];
extern "C" bmu_protection_ctx_t *bmu_ble_get_prot(void) { return NULL; }
extern "C" bmu_battery_manager_t *bmu_ble_get_mgr(void) { return NULL; }
extern "C" uint8_t bmu_ble_get_nb_ina(void) { return s_nb; }
float bmu_soh_get_cached(int i) { return s_soh[i]; }
bmu_rint_result_t bmu_rint_get_cached(uint8_t i) { return s_rint[i]; }
esp_err_t bmu_rint_request(uint8_t) { return ESP_OK; }
bmu_battery_state_t bmu_protection_get_state(bmu_protection_ctx_t *, int) { return BMU_STATE_DISCONNECTED; }
float bmu_protection_get_voltage(bmu_protection_ctx_t *, int) { return 0; }
esp_err_t bmu_protection_get_switch_count(bmu_protection_ctx_t *, int, int *n) { *n = 0; return ESP_OK; }
float bmu_battery_manager_get_last_current_a(bmu_battery_manager_t *, int) { return 0; }
float bmu_battery_manager_get_ah_discharge(bmu_battery_manager_t *, int) { return 0; }
float bmu_battery_manager_get_ah_charge(bmu_battery_manager_t *, int) { return 0; }
void ble_gatts_chr_updated(uint16_t) {}
int ble_gatts_notify_custom(uint16_t, uint16_t, struct os_mbuf *) { return 0; }
struct os_mbuf *ble_hs_mbuf_from_flat(const void *, uint16_t) { return NULL; }
int os_mbuf_free_chain(struct os_mbuf *) { return 0; }

/* ── Helpers ───────────────────────────────────────────────────────── */
static struct os_mbuf s_om;
static void read_soh(void)
{
    const struct ble_gatt_chr_def *c = bmu_ble_battery_svc_defs()[0].characteristics;
    for (; c->uuid; c++) {
        if (reinterpret_cast<const ble_uuid128_t *>(c->uuid)->value[10] == 0x3A) break;
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(c->uuid, "characteristic 0x003A missing");
    s_om.len = 0;
    struct ble_gatt_access_ctxt ctxt = {BLE_GATT_ACCESS_OP_READ_CHR, &s_om};
    TEST_ASSERT_EQUAL(0, c->access_cb(0, 0, &ctxt, c->arg));
}
static void battery(int i, float soh, float r_ohmic, float r_total, bool valid)
{
    s_soh[i] = soh;
    s_rint[i] = {};
    s_rint[i].r_ohmic_mohm = r_ohmic;
    s_rint[i].r_total_mohm = r_total;
    s_rint[i].valid = valid;
}
static void expect_entry(int i, uint8_t pct, uint16_t ohmic_x10, uint16_t total_x10,
                         uint8_t valid, uint8_t confidence)
{
    const uint8_t e[7] = {pct, (uint8_t)ohmic_x10, (uint8_t)(ohmic_x10 >> 8),
                          (uint8_t)total_x10, (uint8_t)(total_x10 >> 8), valid, confidence};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(e, s_om.data + 7 * i, 7);
}

void setUp(void)
{
    s_nb = 1;
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) battery(i, -1.0f, 0, 0, false);
}
void tearDown(void) {}

/* ── Tests ─────────────────────────────────────────────────────────── */
void test_entry_is_seven_bytes(void)
{
    read_soh();
    TEST_ASSERT_EQUAL(7, s_om.len);
}
void test_healthy_battery_layout(void)
{
    battery(0, 0.925f, 15.25f, 18.5f, true);
    read_soh();
    expect_entry(0, 92, 152, 185, 1, 100);
}
void test_invalid_rint_is_flagged(void)
{
    battery(0, 0.855f, 0, 0, false);
    read_soh();
    expect_entry(0, 85, 0, 0, 0, 100);
}
void test_soh_not_yet_computed_reads_zero_with_no_confidence(void)
{
    read_soh();
    expect_entry(0, 0, 0, 0, 0, 0);
}
void test_full_health_is_100(void)
{
    battery(0, 1.0f, 5.0f, 6.0f, true);
    read_soh();
    expect_entry(0, 100, 50, 60, 1, 100);
}
void test_resistance_above_25_mohm_uses_both_bytes(void)
{
    battery(0, 0.455f, 200.0f, 350.0f, true);
    read_soh();
    expect_entry(0, 45, 2000, 3500, 1, 100);
}
void test_batteries_are_concatenated_in_channel_order(void)
{
    s_nb = 3;
    battery(0, 0.905f, 10.0f, 15.0f, true);
    battery(1, 0.855f, 15.0f, 22.0f, true);
    battery(2, 0.805f, 20.0f, 29.0f, false);
    read_soh();
    TEST_ASSERT_EQUAL(21, s_om.len);
    expect_entry(0, 90, 100, 150, 1, 100);
    expect_entry(1, 85, 150, 220, 1, 100);
    expect_entry(2, 80, 200, 290, 0, 100);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_entry_is_seven_bytes);
    RUN_TEST(test_healthy_battery_layout);
    RUN_TEST(test_invalid_rint_is_flagged);
    RUN_TEST(test_soh_not_yet_computed_reads_zero_with_no_confidence);
    RUN_TEST(test_full_health_is_100);
    RUN_TEST(test_resistance_above_25_mohm_uses_both_bytes);
    RUN_TEST(test_batteries_are_concatenated_in_channel_order);
    return UNITY_END();
}
