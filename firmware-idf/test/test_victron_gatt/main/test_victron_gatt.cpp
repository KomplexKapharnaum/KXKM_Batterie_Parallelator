/**
 * SmartShunt GATT emulation: compiles the production
 * bmu_ble_victron_gatt.cpp and reads each characteristic through the access
 * callbacks of its service table. Protection, Ah counters and climate are fakes.
 */
#include <unity.h>
#include <cstring>

#define CONFIG_BMU_VICTRON_GATT_ENABLED 1

#include "esp_timer.h"
static int s_timer_stops;
int esp_timer_stop(esp_timer_handle_t) { s_timer_stops++; return 0; }
int esp_timer_delete(esp_timer_handle_t) { return 0; }

#include "../../../components/bmu_ble_victron_gatt/bmu_ble_victron_gatt.cpp"

/* ── Fakes ─────────────────────────────────────────────────────────── */
static void (*s_timer_cb)(void *);
static int s_timer_creations;
int64_t esp_timer_get_time(void) { return 0; }
int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    static int t;
    s_timer_cb = args->callback;
    s_timer_creations++;
    *out = &t;
    return 0;
}
int esp_timer_start_periodic(esp_timer_handle_t, uint64_t) { return 0; }

#define NB 4
static bmu_battery_state_t s_state[NB];
static float s_mv[NB], s_ah[NB], s_temp;
static bool s_climate;
static uint16_t s_updated[16];
static int s_nb_updated;
extern "C" bmu_protection_ctx_t *bmu_ble_get_prot(void) { return NULL; }
extern "C" bmu_battery_manager_t *bmu_ble_get_mgr(void) { return NULL; }
extern "C" uint8_t bmu_ble_get_nb_ina(void) { return NB; }
bmu_battery_state_t bmu_protection_get_state(bmu_protection_ctx_t *, int i) { return s_state[i]; }
float bmu_protection_get_voltage(bmu_protection_ctx_t *, int i) { return s_mv[i]; }
float bmu_battery_manager_get_ah_discharge(bmu_battery_manager_t *, int i) { return s_ah[i]; }
bool bmu_climate_is_available(void) { return s_climate; }
float bmu_climate_get_temperature(void) { return s_temp; }
const char *bmu_config_get_device_name(void) { return "k-led1"; }
void bmu_config_get_thresholds(uint16_t *min, uint16_t *max, uint16_t *cur, uint16_t *diff)
{
    *min = BMU_MIN_VOLTAGE_MV;
    *max = BMU_MAX_VOLTAGE_MV;
    *cur = BMU_MAX_CURRENT_MA;
    *diff = BMU_VOLTAGE_DIFF_MV;
}
void ble_gatts_chr_updated(uint16_t h) { s_updated[s_nb_updated++] = h; }

/* ── Helpers ───────────────────────────────────────────────────────── */
static const struct ble_gatt_chr_def *chr(uint8_t suffix)
{
    const struct ble_gatt_chr_def *c = bmu_ble_victron_gatt_svc_defs()[0].characteristics;
    for (; c->uuid; c++) {
        if (reinterpret_cast<const ble_uuid128_t *>(c->uuid)->value[12] == suffix) return c;
    }
    TEST_FAIL_MESSAGE("characteristic missing");
    return NULL;
}
static struct os_mbuf s_om;
static uint16_t read_chr(uint8_t suffix)
{
    s_om.len = 0;
    struct ble_gatt_access_ctxt ctxt = {BLE_GATT_ACCESS_OP_READ_CHR, &s_om};
    const struct ble_gatt_chr_def *c = chr(suffix);
    TEST_ASSERT_EQUAL(0, c->access_cb(0, 0, &ctxt, c->arg));
    return (uint16_t)(s_om.data[0] | (s_om.data[1] << 8));
}

void setUp(void)
{
    for (int i = 0; i < NB; i++) { s_state[i] = BMU_STATE_CONNECTED; s_mv[i] = 26000; s_ah[i] = 0; }
    s_climate = true;
    s_temp = 25.0f;
    s_nb_updated = s_timer_creations = s_timer_stops = 0;
}
void tearDown(void) { bmu_ble_victron_gatt_notify_stop(); }

/* ── Tests ─────────────────────────────────────────────────────────── */
void test_no_characteristic_is_writable(void)
{
    const struct ble_gatt_chr_def *c = bmu_ble_victron_gatt_svc_defs()[0].characteristics;
    int n = 0;
    for (; c->uuid; c++, n++) TEST_ASSERT_BITS(BLE_GATT_CHR_F_WRITE, 0, c->flags);
    TEST_ASSERT_EQUAL(9, n);
}
void test_voltage_averages_connected_channels_only(void)
{
    s_mv[0] = 27000; s_mv[1] = 28000; s_mv[2] = 10000; s_mv[3] = 10000;
    s_state[2] = BMU_STATE_DISCONNECTED;
    s_state[3] = BMU_STATE_ERROR;
    TEST_ASSERT_EQUAL_UINT16(2750, read_chr(0x11));
}
void test_voltage_is_zero_when_nothing_is_connected(void)
{
    for (int i = 0; i < NB; i++) s_state[i] = BMU_STATE_DISCONNECTED;
    TEST_ASSERT_EQUAL_UINT16(0, read_chr(0x11));
}
void test_current_is_not_provided_and_reads_zero(void) { TEST_ASSERT_EQUAL_UINT16(0, read_chr(0x12)); }
void test_state_of_charge_spans_the_profile_window(void)
{
    for (int i = 0; i < NB; i++) s_mv[i] = (BMU_MIN_VOLTAGE_MV + BMU_MAX_VOLTAGE_MV) / 2.0f;
    TEST_ASSERT_UINT16_WITHIN(1, 5000, read_chr(0x13));
}
void test_state_of_charge_is_clamped(void)
{
    for (int i = 0; i < NB; i++) s_mv[i] = 32000;
    TEST_ASSERT_EQUAL_UINT16(10000, read_chr(0x13));
    for (int i = 0; i < NB; i++) s_mv[i] = 20000;
    TEST_ASSERT_EQUAL_UINT16(0, read_chr(0x13));
}
void test_consumed_ah_is_summed_over_all_channels(void)
{
    for (int i = 0; i < NB; i++) s_ah[i] = 1.5f;
    read_chr(0x14);
    TEST_ASSERT_EQUAL(4, s_om.len);
    TEST_ASSERT_EQUAL_UINT8(60, s_om.data[0]);
}
void test_time_to_go_reads_unknown(void) { TEST_ASSERT_EQUAL_UINT16(0xFFFF, read_chr(0x15)); }
void test_temperature_is_in_centikelvin(void) { TEST_ASSERT_EQUAL_UINT16(29815, read_chr(0x16)); }
/* La caractéristique est un int16 en 0,01 K : saturée à 32767 (54,52 °C). */
void test_temperature_saturates_above_the_field(void)
{
    s_temp = 54.0f;
    TEST_ASSERT_EQUAL_INT16(32715, (int16_t)read_chr(0x16));
    const float hot[4] = {54.6f, 60.0f, 85.0f, 125.0f};
    for (float t : hot) {
        s_temp = t;
        TEST_ASSERT_EQUAL_INT16_MESSAGE(32767, (int16_t)read_chr(0x16), "débordement");
    }
    s_temp = 60.5f;
    TEST_ASSERT_EQUAL_HEX16(0x08, read_chr(0x17)); /* l'alarme reste levée */
}
void test_temperature_without_sensor_reads_zero(void)
{
    s_climate = false;
    TEST_ASSERT_EQUAL_UINT16(0, read_chr(0x16));
}
void test_no_alarm_in_nominal_state(void) { TEST_ASSERT_EQUAL_HEX16(0, read_chr(0x17)); }
void test_low_voltage_raises_bit_0(void)
{
    for (int i = 0; i < NB; i++) s_mv[i] = BMU_MIN_VOLTAGE_MV - 100;
    TEST_ASSERT_EQUAL_HEX16(0x01, read_chr(0x17));
}
void test_high_voltage_raises_bit_1(void)
{
    for (int i = 0; i < NB; i++) s_mv[i] = BMU_MAX_VOLTAGE_MV + 100;
    TEST_ASSERT_EQUAL_HEX16(0x02, read_chr(0x17));
}
void test_error_and_locked_channels_raise_bits_4_and_5(void)
{
    s_state[0] = BMU_STATE_ERROR;
    TEST_ASSERT_EQUAL_HEX16(0x10, read_chr(0x17));
    s_state[1] = BMU_STATE_LOCKED;
    TEST_ASSERT_EQUAL_HEX16(0x30, read_chr(0x17));
}
void test_over_temperature_raises_bit_3(void)
{
    s_temp = 61.0f;
    TEST_ASSERT_EQUAL_HEX16(0x08, read_chr(0x17));
}
void test_model_and_serial_strings(void)
{
    read_chr(0x20);
    TEST_ASSERT_EQUAL_MEMORY("KXKM BMU", s_om.data, 8);
    TEST_ASSERT_EQUAL(8, s_om.len);
    read_chr(0x21);
    TEST_ASSERT_EQUAL_MEMORY("k-led1", s_om.data, 6);
    TEST_ASSERT_EQUAL(6, s_om.len);
}
void test_notification_timer_is_started_once_and_stopped(void)
{
    bmu_ble_victron_gatt_notify_start();
    bmu_ble_victron_gatt_notify_start();
    TEST_ASSERT_EQUAL(1, s_timer_creations);
    bmu_ble_victron_gatt_notify_stop();
    bmu_ble_victron_gatt_notify_stop();
    TEST_ASSERT_EQUAL(1, s_timer_stops);
}
void test_notification_updates_the_five_live_values(void)
{
    const uint8_t live[5] = {0x11, 0x12, 0x13, 0x14, 0x17};
    for (int i = 0; i < 5; i++) *chr(live[i])->val_handle = (uint16_t)(10 + i);
    bmu_ble_victron_gatt_notify_start();
    s_timer_cb(NULL);
    const uint16_t expected[5] = {10, 11, 12, 13, 14};
    TEST_ASSERT_EQUAL(5, s_nb_updated);
    TEST_ASSERT_EQUAL_UINT16_ARRAY(expected, s_updated, 5);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_no_characteristic_is_writable);
    RUN_TEST(test_voltage_averages_connected_channels_only);
    RUN_TEST(test_voltage_is_zero_when_nothing_is_connected);
    RUN_TEST(test_current_is_not_provided_and_reads_zero);
    RUN_TEST(test_state_of_charge_spans_the_profile_window);
    RUN_TEST(test_state_of_charge_is_clamped);
    RUN_TEST(test_consumed_ah_is_summed_over_all_channels);
    RUN_TEST(test_time_to_go_reads_unknown);
    RUN_TEST(test_temperature_is_in_centikelvin);
    RUN_TEST(test_temperature_saturates_above_the_field);
    RUN_TEST(test_temperature_without_sensor_reads_zero);
    RUN_TEST(test_no_alarm_in_nominal_state);
    RUN_TEST(test_low_voltage_raises_bit_0);
    RUN_TEST(test_high_voltage_raises_bit_1);
    RUN_TEST(test_error_and_locked_channels_raise_bits_4_and_5);
    RUN_TEST(test_over_temperature_raises_bit_3);
    RUN_TEST(test_model_and_serial_strings);
    RUN_TEST(test_notification_timer_is_started_once_and_stopped);
    RUN_TEST(test_notification_updates_the_five_live_values);
    return UNITY_END();
}
