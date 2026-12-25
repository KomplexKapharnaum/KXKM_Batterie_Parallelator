/**
 * Victron scanner: compiles the production bmu_ble_victron_scan.cpp and feeds
 * advertisements to its GAP callback. AES is replaced (stubs_io/mbedtls), and
 * NimBLE's AD parsing is replaced: the payload given to the callback is the
 * manufacturer data field itself. These cases pin the layout the firmware
 * expects, not interoperability with a Victron device.
 */
#include <unity.h>
#include <cstdio>
#include <cstring>
#include <vector>

#define CONFIG_BMU_VIC_SCAN_ENABLED     1
#define CONFIG_BMU_VIC_SCAN_DURATION_S  5
#define CONFIG_BMU_VIC_SCAN_PERIOD_S    30
#define CONFIG_BMU_VIC_SCAN_MAX_DEVICES 8

#include "esp_timer.h"
int esp_timer_stop(esp_timer_handle_t) { return 0; }
int esp_timer_delete(esp_timer_handle_t) { return 0; }

#include "../../../components/bmu_ble_victron_scan/bmu_ble_victron_scan.cpp"

/* ── Fakes ─────────────────────────────────────────────────────────── */
static int64_t s_now_us;
int64_t esp_timer_get_time(void) { return s_now_us; }
int esp_timer_create(const esp_timer_create_args_t *, esp_timer_handle_t *out)
{
    static int t;
    *out = &t;
    return 0;
}
int esp_timer_start_periodic(esp_timer_handle_t, uint64_t) { return 0; }

static ble_gap_event_fn *s_cb;
int ble_gap_disc(uint8_t, int32_t, const struct ble_gap_disc_params *, ble_gap_event_fn *cb, void *)
{
    s_cb = cb;
    return 0;
}
int ble_hs_adv_parse_fields(struct ble_hs_adv_fields *f, const uint8_t *src, uint8_t len)
{
    memset(f, 0, sizeof(*f));
    if (len) { f->mfg_data = src; f->mfg_data_len = len; }
    return 0;
}

static const uint8_t KEY[16] = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff};
static bool s_has_key;
esp_err_t bmu_config_get_victron_device_key(const uint8_t[6], char *hex, size_t len)
{
    if (!s_has_key || len < 33) return ESP_ERR_NOT_FOUND;
    for (int i = 0; i < 16; i++) snprintf(hex + 2 * i, 3, "%02x", KEY[i]);
    return ESP_OK;
}
esp_err_t bmu_config_get_victron_device_label(const uint8_t mac[6], char *label, size_t len)
{
    snprintf(label, len, "dev%u", mac[0]);
    return ESP_OK;
}

/* ── Helpers ───────────────────────────────────────────────────────── */
typedef std::vector<uint8_t> bytes;

static bytes encrypted(const bytes &plain, uint16_t counter)
{
    mbedtls_aes_context c;
    mbedtls_aes_init(&c);
    mbedtls_aes_setkey_enc(&c, KEY, 128);
    uint8_t nonce[16] = {(uint8_t)counter, (uint8_t)(counter >> 8)}, stream[16];
    size_t off = 0;
    bytes out(plain.size());
    mbedtls_aes_crypt_ctr(&c, plain.size(), &off, nonce, stream, plain.data(), out.data());
    return out;
}
static bytes adv_with_pid(uint8_t record, uint16_t counter, const bytes &plain)
{
    bytes a = {0xE1, 0x02, 0x10, 0x89, 0xA3, record, (uint8_t)counter, (uint8_t)(counter >> 8)};
    bytes c = encrypted(plain, counter);
    a.insert(a.end(), c.begin(), c.end());
    return a;
}
static bytes adv_legacy(uint8_t record, uint16_t counter, const bytes &plain)
{
    bytes a = {0xE1, 0x02, record, (uint8_t)counter, (uint8_t)(counter >> 8)};
    bytes c = encrypted(plain, counter);
    a.insert(a.end(), c.begin(), c.end());
    return a;
}
static bytes words(uint16_t a, uint16_t b, uint16_t c, uint16_t d, uint16_t e)
{
    bytes out;
    for (uint16_t w : {a, b, c, d, e}) { out.push_back((uint8_t)w); out.push_back((uint8_t)(w >> 8)); }
    return out;
}
static void receive(uint8_t mac0, const bytes &mfg, uint8_t type = BLE_GAP_EVENT_DISC)
{
    struct ble_gap_event ev = {};
    ev.type = type;
    ev.disc.addr.val[0] = mac0;
    ev.disc.data = mfg.data();
    ev.disc.length_data = (uint8_t)mfg.size();
    s_cb(&ev, NULL);
}
static const bmu_vic_device_t *device(uint8_t mac0)
{
    const uint8_t mac[6] = {mac0};
    return bmu_vic_scan_get_device_by_mac(mac);
}

void setUp(void)
{
    s_now_us = 1000000;
    s_has_key = true;
    bmu_vic_scan_stop();
    bmu_vic_scan_init();
    bmu_vic_scan_start();
}
void tearDown(void) {}

/* ── Tests ─────────────────────────────────────────────────────────── */
void test_battery_record_is_decrypted_and_decoded(void)
{
    receive(1, adv_with_pid(0x02, 0x1234, words(955, 2720, (uint16_t)-32, 980, 45)));
    const bmu_vic_device_t *d = device(1);
    TEST_ASSERT_NOT_NULL(d);
    TEST_ASSERT_TRUE(d->decrypted);
    TEST_ASSERT_EQUAL_UINT8(0x02, d->record_type);
    TEST_ASSERT_EQUAL_UINT16(955, d->battery.rem_ah_dah);
    TEST_ASSERT_EQUAL_UINT16(2720, d->battery.v_cv);
    TEST_ASSERT_EQUAL_INT16(-32, d->battery.i_da);
    TEST_ASSERT_EQUAL_UINT16(980, d->battery.soc_pm);
    TEST_ASSERT_EQUAL_UINT16(45, d->battery.cons_dah);
}
void test_solar_record_in_the_short_layout_is_decoded(void)
{
    receive(1, adv_legacy(0x01, 7, words(0x0003, 125, 350, 123, 2750)));
    const bmu_vic_device_t *d = device(1);
    TEST_ASSERT_EQUAL_UINT8(3, d->solar.cs);
    TEST_ASSERT_EQUAL_UINT8(0, d->solar.err);
    TEST_ASSERT_EQUAL_UINT16(125, d->solar.yield_wh);
    TEST_ASSERT_EQUAL_UINT16(350, d->solar.ppv_w);
    TEST_ASSERT_EQUAL_INT16(123, d->solar.ibat_da);
    TEST_ASSERT_EQUAL_UINT16(2750, d->solar.vbat_cv);
}
void test_inverter_record_is_decoded(void)
{
    receive(1, adv_with_pid(0x03, 1, words(23000, 15, 9, 0, 0)));
    TEST_ASSERT_EQUAL_UINT16(23000, device(1)->inverter.vac_cv);
    TEST_ASSERT_EQUAL_UINT16(15, device(1)->inverter.iac_da);
    TEST_ASSERT_EQUAL_UINT8(9, device(1)->inverter.state);
}
void test_dcdc_record_is_decoded(void)
{
    receive(1, adv_with_pid(0x04, 1, words(2700, 1200, 4, 0, 0)));
    TEST_ASSERT_EQUAL_UINT16(2700, device(1)->dcdc.vin_cv);
    TEST_ASSERT_EQUAL_UINT16(1200, device(1)->dcdc.vout_cv);
    TEST_ASSERT_EQUAL_UINT8(4, device(1)->dcdc.state);
}
void test_other_company_is_ignored(void)
{
    bytes a = adv_with_pid(0x02, 1, words(1, 2, 3, 4, 5));
    a[0] = 0x4C;
    a[1] = 0x00;
    receive(1, a);
    TEST_ASSERT_EQUAL(0, bmu_vic_scan_count());
}
void test_truncated_advertisement_is_ignored(void)
{
    bytes a = adv_legacy(0x02, 1, words(1, 2, 3, 4, 5));
    a.resize(14);
    receive(1, a);
    TEST_ASSERT_EQUAL(0, bmu_vic_scan_count());
}
void test_advertisement_without_manufacturer_data_is_ignored(void)
{
    receive(1, bytes());
    TEST_ASSERT_EQUAL(0, bmu_vic_scan_count());
}
void test_other_gap_event_is_ignored(void)
{
    receive(1, adv_with_pid(0x02, 1, words(1, 2, 3, 4, 5)), 0);
    TEST_ASSERT_EQUAL(0, bmu_vic_scan_count());
}
void test_device_without_key_is_listed_but_not_decoded(void)
{
    s_has_key = false;
    receive(1, adv_with_pid(0x02, 1, words(955, 2720, 0, 0, 0)));
    TEST_ASSERT_EQUAL(1, bmu_vic_scan_count());
    TEST_ASSERT_FALSE(device(1)->key_configured);
    TEST_ASSERT_FALSE(device(1)->decrypted);
    TEST_ASSERT_EQUAL_UINT16(0, device(1)->battery.v_cv);
}
void test_repeated_advertisements_update_one_entry_with_its_label(void)
{
    receive(5, adv_with_pid(0x02, 1, words(0, 2700, 0, 0, 0)));
    receive(5, adv_with_pid(0x02, 2, words(0, 2710, 0, 0, 0)));
    TEST_ASSERT_EQUAL(1, bmu_vic_scan_count());
    TEST_ASSERT_EQUAL_UINT16(2710, device(5)->battery.v_cv);
    TEST_ASSERT_EQUAL_STRING("dev5", device(5)->label);
}
void test_device_expires_after_five_minutes(void)
{
    receive(1, adv_with_pid(0x02, 1, words(1, 2, 3, 4, 5)));
    bmu_vic_device_t out[8];
    s_now_us += 299999000LL;
    TEST_ASSERT_EQUAL(1, bmu_vic_scan_count());
    TEST_ASSERT_EQUAL(1, bmu_vic_scan_get_devices(out, 8));
    s_now_us += 1000;
    TEST_ASSERT_EQUAL(0, bmu_vic_scan_count());
    TEST_ASSERT_EQUAL(0, bmu_vic_scan_get_devices(out, 8));
}
void test_ninth_device_evicts_the_oldest_and_the_table_stays_bounded(void)
{
    for (uint8_t i = 1; i <= 9; i++) {
        s_now_us += 1000000;
        receive(i, adv_with_pid(0x02, i, words(1, 2, 3, 4, 5)));
    }
    TEST_ASSERT_EQUAL(8, bmu_vic_scan_count());
    TEST_ASSERT_NULL(device(1));
    TEST_ASSERT_NOT_NULL(device(9));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_battery_record_is_decrypted_and_decoded);
    RUN_TEST(test_solar_record_in_the_short_layout_is_decoded);
    RUN_TEST(test_inverter_record_is_decoded);
    RUN_TEST(test_dcdc_record_is_decoded);
    RUN_TEST(test_other_company_is_ignored);
    RUN_TEST(test_truncated_advertisement_is_ignored);
    RUN_TEST(test_advertisement_without_manufacturer_data_is_ignored);
    RUN_TEST(test_other_gap_event_is_ignored);
    RUN_TEST(test_device_without_key_is_listed_but_not_decoded);
    RUN_TEST(test_repeated_advertisements_update_one_entry_with_its_label);
    RUN_TEST(test_device_expires_after_five_minutes);
    RUN_TEST(test_ninth_device_evicts_the_oldest_and_the_table_stays_bounded);
    return UNITY_END();
}
