/**
 * Victron Instant Readout emission: compiles the production
 * bmu_ble_victron.cpp, drives its rotation timer and reads the advertising
 * fields it sets. AES is replaced (stubs_io/mbedtls).
 */
#include <unity.h>
#include <cstring>

static const char *s_key_hex = "000102030405060708090a0b0c0d0e0f";
#define CONFIG_BMU_VICTRON_BLE_ENABLED     1
#define CONFIG_BMU_VICTRON_BLE_KEY         s_key_hex
#define CONFIG_BMU_VICTRON_ADV_INTERVAL_MS 500
#define ESP_ERROR_CHECK(x)                 ((void)(x))

#include "../../../components/bmu_ble_victron/bmu_ble_victron.cpp"
#include "../../../components/bmu_ble/bmu_ble_name.cpp"

/* ── Fakes ─────────────────────────────────────────────────────────── */
static void (*s_timer_cb)(void *);
int64_t esp_timer_get_time(void) { return 0; }
int esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    static int t;
    s_timer_cb = args->callback;
    *out = &t;
    return 0;
}
int esp_timer_start_periodic(esp_timer_handle_t, uint64_t) { return 0; }

static float s_avg_mv, s_total_a, s_ah_c, s_ah_d;
esp_err_t bmu_battery_manager_get_summary(bmu_battery_manager_t *, float *avg, float *total, uint8_t *)
{
    *avg = s_avg_mv;
    *total = s_total_a;
    return ESP_OK;
}
float bmu_battery_manager_get_ah_charge(bmu_battery_manager_t *, int) { return s_ah_c; }
float bmu_battery_manager_get_ah_discharge(bmu_battery_manager_t *, int) { return s_ah_d; }

static bool s_solar;
static bmu_vedirect_data_t s_solar_data;
bool bmu_vedirect_is_connected(void) { return s_solar; }
const bmu_vedirect_data_t *bmu_vedirect_get_data(void) { return &s_solar_data; }
const char *bmu_config_get_device_name(void) { return "kxkm-bmu"; }

esp_err_t esp_read_mac(uint8_t *mac, esp_mac_type_t type)
{
    const uint8_t a[6] = {0x34, 0x85, 0x18, 0x00, 0xD4, 0xE2};
    memcpy(mac, a, 6);
    return type == ESP_MAC_BT ? ESP_OK : ESP_FAIL;
}

static int s_sets;
static uint8_t s_mfr[31], s_mfr_len, s_name_len;
static char s_name[32];
int ble_gap_adv_set_fields(const struct ble_hs_adv_fields *f)
{
    s_sets++;
    s_mfr_len = f->mfg_data_len;
    s_name_len = f->name_len;
    memset(s_name, 0, sizeof(s_name));
    memcpy(s_name, f->name, f->name_len);
    if (f->mfg_data_len) memcpy(s_mfr, f->mfg_data, f->mfg_data_len);
    return 0;
}

/* ── Helpers ───────────────────────────────────────────────────────── */
static void start(uint8_t nb_ina)
{
    static bmu_battery_manager_t mgr;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_ble_victron_init(NULL, &mgr, nb_ina));
}
static uint8_t plain[10];
static void decrypt(void)
{
    mbedtls_aes_context c;
    mbedtls_aes_init(&c);
    uint8_t key[16];
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)i;
    mbedtls_aes_setkey_enc(&c, key, 128);
    uint8_t nonce[16] = {s_mfr[6], s_mfr[7]}, stream[16];
    size_t off = 0;
    mbedtls_aes_crypt_ctr(&c, 10, &off, nonce, stream, s_mfr + 8, plain);
}
static uint16_t word(int off) { return (uint16_t)(plain[off] | (plain[off + 1] << 8)); }
static void battery_slot(void) { s_adv_slot = 0; s_timer_cb(NULL); decrypt(); }
static void solar_slot(void)   { s_adv_slot = 1; s_timer_cb(NULL); decrypt(); }

void setUp(void)
{
    s_key_hex = "000102030405060708090a0b0c0d0e0f";
    s_avg_mv = 26400.0f; s_total_a = -4.1f; s_ah_c = 1.5f; s_ah_d = 2.0f;
    s_solar = false;
    memset(&s_solar_data, 0, sizeof(s_solar_data));
    s_adv_slot = 0; s_adv_counter = 0; s_sets = 0;
    start(4);
}
void tearDown(void) {}

/* ── Tests ─────────────────────────────────────────────────────────── */
void test_key_of_wrong_length_is_refused(void)
{
    s_key_hex = "0011";
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, bmu_ble_victron_init(NULL, NULL, 4));
}
void test_battery_advertisement_header(void)
{
    battery_slot();
    const uint8_t header[8] = {0xE1, 0x02, 0x10, 0x89, 0xA3, 0x02, 0x00, 0x00};
    TEST_ASSERT_EQUAL_UINT8(18, s_mfr_len);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(header, s_mfr, 8);
}
void test_battery_voltage_current_and_ah_are_scaled(void)
{
    battery_slot();
    TEST_ASSERT_EQUAL_UINT16(2640, word(2));            /* 0.01 V */
    TEST_ASSERT_EQUAL_INT16(-41, (int16_t)word(4));     /* 0.1 A */
    TEST_ASSERT_EQUAL_UINT16(80, word(8));              /* 4 x 2.0 Ah consumed */
}
/* Aucune capacité connue du firmware : « non disponible », et surtout pas les
 * Ah chargés. */
void test_remaining_ah_is_not_available(void)
{
    battery_slot();
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, word(0));
    s_ah_c = 40.0f;
    battery_slot();
    TEST_ASSERT_EQUAL_HEX16(0xFFFF, word(0));
}
void test_state_of_charge_spans_the_profile_window(void)
{
    s_avg_mv = (BMU_MIN_VOLTAGE_MV + BMU_MAX_VOLTAGE_MV) / 2.0f;
    battery_slot();
    TEST_ASSERT_UINT16_WITHIN(1, 500, word(6)); /* 0.1 % */
    s_avg_mv = 28800.0f; /* plein sur l'ancienne plage en dur */
    battery_slot();
    TEST_ASSERT_LESS_THAN_UINT16(1000, word(6));
}
void test_state_of_charge_is_clamped_to_zero(void)
{
    s_avg_mv = 20000.0f;
    battery_slot();
    TEST_ASSERT_EQUAL_UINT16(0, word(6));
}
void test_state_of_charge_is_clamped_to_full(void)
{
    s_avg_mv = 31000.0f;
    battery_slot();
    TEST_ASSERT_EQUAL_UINT16(1000, word(6));
}
void test_solar_advertisement_carries_the_vedirect_values(void)
{
    s_solar = true;
    s_solar_data.valid = true;
    s_solar_data.charge_state = 5;
    s_solar_data.error_code = 3;
    s_solar_data.yield_today_wh = 1250;
    s_solar_data.panel_power_w = 340;
    s_solar_data.battery_current_a = -5.2f;
    s_solar_data.battery_voltage_v = 27.15f;
    solar_slot();
    TEST_ASSERT_EQUAL_UINT8(0x60, s_mfr[3]);
    TEST_ASSERT_EQUAL_UINT8(0x01, s_mfr[5]);
    TEST_ASSERT_EQUAL_UINT8(5, plain[0]);
    TEST_ASSERT_EQUAL_UINT8(3, plain[1]);
    TEST_ASSERT_EQUAL_UINT16(125, word(2));
    TEST_ASSERT_EQUAL_UINT16(340, word(4));
    TEST_ASSERT_EQUAL_INT16(-52, (int16_t)word(6));
    TEST_ASSERT_UINT16_WITHIN(1, 2715, word(8));
}
void test_without_vedirect_the_solar_slot_sends_an_empty_battery_record(void)
{
    solar_slot();
    const uint8_t zeros[10] = {};
    TEST_ASSERT_EQUAL_UINT8(0x02, s_mfr[5]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, s_mfr + 8, 10);
}
void test_without_sensor_no_measure_is_advertised(void)
{
    start(0);
    s_adv_slot = 0;
    s_timer_cb(NULL);
    const uint8_t zeros[10] = {};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(zeros, s_mfr + 8, 10);
}
void test_first_slot_restores_the_normal_advertisement(void)
{
    battery_slot();
    s_adv_slot = 2;
    s_timer_cb(NULL);
    TEST_ASSERT_EQUAL(2, s_sets);
    TEST_ASSERT_EQUAL_UINT8(0, s_mfr_len);
    TEST_ASSERT_EQUAL_STRING("KXKM-BMU-kxkm-bmu-D4E2", s_name);
}
void test_counter_advances_with_each_advertisement(void)
{
    battery_slot();
    battery_slot();
    TEST_ASSERT_EQUAL_UINT8(1, s_mfr[6]);
    TEST_ASSERT_EQUAL_UINT16(2640, word(2));
}
void test_name_is_shortened_to_fit_the_packet(void)
{
    battery_slot();
    TEST_ASSERT_EQUAL_UINT8(6, s_name_len);
    TEST_ASSERT_EQUAL_STRING("K-D4E2", s_name); /* reste propre au boîtier */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_key_of_wrong_length_is_refused);
    RUN_TEST(test_battery_advertisement_header);
    RUN_TEST(test_battery_voltage_current_and_ah_are_scaled);
    RUN_TEST(test_remaining_ah_is_not_available);
    RUN_TEST(test_state_of_charge_spans_the_profile_window);
    RUN_TEST(test_state_of_charge_is_clamped_to_zero);
    RUN_TEST(test_state_of_charge_is_clamped_to_full);
    RUN_TEST(test_solar_advertisement_carries_the_vedirect_values);
    RUN_TEST(test_without_vedirect_the_solar_slot_sends_an_empty_battery_record);
    RUN_TEST(test_without_sensor_no_measure_is_advertised);
    RUN_TEST(test_first_slot_restores_the_normal_advertisement);
    RUN_TEST(test_counter_advances_with_each_advertisement);
    RUN_TEST(test_name_is_shortened_to_fit_the_packet);
    return UNITY_END();
}
