/**
 * VE.Direct input: compiles the production bmu_vedirect.cpp and runs its UART
 * task on a byte stream. The task never returns, so the fake uart_read_bytes
 * throws once the stream is consumed. Each feed() is one run of the task.
 */
#include <unity.h>
#include <cstring>
#include <string>

#include "driver/uart.h"
#include "freertos/task.h"

/* Real values: bmu_vedirect/Kconfig defaults, enabled by sdkconfig.defaults. */
#define CONFIG_BMU_VEDIRECT_ENABLED       1
#define CONFIG_BMU_VEDIRECT_UART_NUM      2
#define CONFIG_BMU_VEDIRECT_TX_GPIO       (-1)
#define CONFIG_BMU_VEDIRECT_RX_GPIO       21
#define CONFIG_BMU_VEDIRECT_BAUD          19200
#define CONFIG_BMU_VEDIRECT_TASK_STACK    4096
#define CONFIG_BMU_VEDIRECT_TASK_PRIORITY 5

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m) ((void)(m))
#define portEXIT_CRITICAL(m)  ((void)(m))

static void (*s_task_fn)(void *);
static BaseType_t capture_task(void (*f)(void *), const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *)
{
    s_task_fn = f;
    return pdPASS;
}
#define xTaskCreate capture_task

#include "../../../components/bmu_vedirect/bmu_vedirect.cpp"

/* ── Fakes ─────────────────────────────────────────────────────────── */
static int64_t s_now_us;
int64_t esp_timer_get_time(void) { return s_now_us; }

static uart_config_t s_cfg;
static int s_tx_pin, s_rx_pin;
esp_err_t uart_param_config(uart_port_t, const uart_config_t *cfg) { s_cfg = *cfg; return ESP_OK; }
esp_err_t uart_set_pin(uart_port_t, int tx, int rx, int, int) { s_tx_pin = tx; s_rx_pin = rx; return ESP_OK; }
esp_err_t uart_driver_install(uart_port_t, int, int, int, void *, int) { return ESP_OK; }

struct StreamEnd {};
static std::string s_stream;
static size_t s_pos;
int uart_read_bytes(uart_port_t, void *buf, uint32_t, uint32_t)
{
    if (s_pos >= s_stream.size()) throw StreamEnd();
    *static_cast<uint8_t *>(buf) = (uint8_t)s_stream[s_pos++];
    return 1;
}

static void feed(const std::string &bytes)
{
    s_stream = bytes;
    s_pos = 0;
    try { s_task_fn(nullptr); } catch (const StreamEnd &) {}
}

/* A block as sent by the charger: every byte, checksum included, sums to 0. */
static std::string frame(const std::string &fields)
{
    std::string f = fields + "\r\nChecksum\t";
    uint8_t sum = 0;
    for (char c : f) sum = (uint8_t)(sum + (uint8_t)c);
    f.push_back((char)(uint8_t)(0 - sum));
    return f;
}
static const bmu_vedirect_data_t *data(void) { return bmu_vedirect_get_data(); }

void setUp(void)
{
    s_now_us = 1000000;
    memset(&s_public, 0, sizeof(s_public));
}
void tearDown(void) {}

/* ── Tests ─────────────────────────────────────────────────────────── */
void test_init_listens_on_gpio21_at_19200_without_tx(void)
{
    TEST_ASSERT_EQUAL(19200, s_cfg.baud_rate);
    TEST_ASSERT_EQUAL(21, s_rx_pin);
    TEST_ASSERT_EQUAL(UART_PIN_NO_CHANGE, s_tx_pin);
    TEST_ASSERT_NOT_NULL(s_task_fn);
}
void test_no_frame_means_not_connected(void)
{
    TEST_ASSERT_FALSE(bmu_vedirect_is_connected());
    TEST_ASSERT_FALSE(data()->valid);
}
void test_valid_frame_publishes_measures_in_volts_and_amps(void)
{
    feed(frame("\r\nV\t27140\r\nI\t12300\r\nVPV\t45200\r\nPPV\t340"));
    TEST_ASSERT_TRUE(data()->valid);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 27.14f, data()->battery_voltage_v);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 12.3f, data()->battery_current_a);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 45.2f, data()->panel_voltage_v);
    TEST_ASSERT_EQUAL_UINT16(340, data()->panel_power_w);
}
void test_negative_current_keeps_its_sign(void)
{
    feed(frame("\r\nI\t-500"));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -0.5f, data()->battery_current_a);
}
void test_states_and_yields_are_decoded(void)
{
    feed(frame("\r\nCS\t5\r\nMPPT\t2\r\nERR\t17\r\nH19\t1234\r\nH20\t125\r\nH21\t410"));
    TEST_ASSERT_EQUAL_UINT8(5, data()->charge_state);
    TEST_ASSERT_EQUAL_UINT8(2, data()->mppt_state);
    TEST_ASSERT_EQUAL_UINT8(17, data()->error_code);
    TEST_ASSERT_EQUAL_UINT32(12340, data()->yield_total_wh);
    TEST_ASSERT_EQUAL_UINT32(1250, data()->yield_today_wh);
    TEST_ASSERT_EQUAL_UINT16(410, data()->max_power_today_w);
}
void test_identity_fields_are_truncated_and_terminated(void)
{
    feed(frame("\r\nPID\t0xA05312345\r\nSER#\tHQ2112ABCDEFGHIJKLMNOP\r\nFW\t159"));
    TEST_ASSERT_EQUAL_STRING("0xA0531", data()->product_id);
    TEST_ASSERT_EQUAL_STRING("HQ2112ABCDEFGHIJKLM", data()->serial);
    TEST_ASSERT_EQUAL_STRING("159", data()->firmware);
}
void test_load_output_on_and_off(void)
{
    feed(frame("\r\nLOAD\tON"));
    TEST_ASSERT_TRUE(data()->load_on);
    feed(frame("\r\nLOAD\tOFF"));
    TEST_ASSERT_FALSE(data()->load_on);
}
void test_wrong_checksum_is_not_published(void)
{
    std::string f = frame("\r\nV\t27140");
    f.back() = (char)(f.back() + 1);
    feed(f);
    TEST_ASSERT_FALSE(data()->valid);
    TEST_ASSERT_FALSE(bmu_vedirect_is_connected());
}
void test_altered_value_byte_is_rejected_and_keeps_the_last_good_frame(void)
{
    std::string bad = frame("\r\nV\t27140");
    bad[bad.find("27140")] = '9';
    feed(frame("\r\nV\t26000") + bad);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 26.0f, data()->battery_voltage_v);
}
void test_parser_recovers_on_the_frame_after_a_bad_one(void)
{
    std::string bad = frame("\r\nPPV\t999");
    bad.back() = (char)(bad.back() + 1);
    feed(bad + frame("\r\nV\t27000"));
    TEST_ASSERT_TRUE(data()->valid);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 27.0f, data()->battery_voltage_v);
    TEST_ASSERT_EQUAL_UINT16(0, data()->panel_power_w);
}
void test_field_absent_from_a_frame_is_not_carried_over(void)
{
    feed(frame("\r\nPPV\t340") + frame("\r\nV\t27000"));
    TEST_ASSERT_EQUAL_UINT16(0, data()->panel_power_w);
}
void test_overlong_label_and_value_are_bounded(void)
{
    feed(frame("\r\n" + std::string(300, 'A') + "\t1\r\nSER#\t" + std::string(300, '7') + "\r\nV\t27000"));
    TEST_ASSERT_TRUE(data()->valid);
    TEST_ASSERT_EQUAL_UINT32(19, strlen(data()->serial));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 27.0f, data()->battery_voltage_v);
}
void test_link_is_lost_after_five_seconds_of_silence(void)
{
    feed(frame("\r\nV\t27000"));
    s_now_us += 4999000;
    TEST_ASSERT_TRUE(bmu_vedirect_is_connected());
    s_now_us += 1000;
    TEST_ASSERT_FALSE(bmu_vedirect_is_connected());
}
void test_charge_state_names(void)
{
    TEST_ASSERT_EQUAL_STRING("Bulk", bmu_vedirect_cs_name(3));
    TEST_ASSERT_EQUAL_STRING("Float", bmu_vedirect_cs_name(5));
    TEST_ASSERT_EQUAL_STRING("Unknown", bmu_vedirect_cs_name(99));
}

int main(void)
{
    if (bmu_vedirect_init() != ESP_OK) return 1;
    UNITY_BEGIN();
    RUN_TEST(test_init_listens_on_gpio21_at_19200_without_tx);
    RUN_TEST(test_no_frame_means_not_connected);
    RUN_TEST(test_valid_frame_publishes_measures_in_volts_and_amps);
    RUN_TEST(test_negative_current_keeps_its_sign);
    RUN_TEST(test_states_and_yields_are_decoded);
    RUN_TEST(test_identity_fields_are_truncated_and_terminated);
    RUN_TEST(test_load_output_on_and_off);
    RUN_TEST(test_wrong_checksum_is_not_published);
    RUN_TEST(test_altered_value_byte_is_rejected_and_keeps_the_last_good_frame);
    RUN_TEST(test_parser_recovers_on_the_frame_after_a_bad_one);
    RUN_TEST(test_field_absent_from_a_frame_is_not_carried_over);
    RUN_TEST(test_overlong_label_and_value_are_bounded);
    RUN_TEST(test_link_is_lost_after_five_seconds_of_silence);
    RUN_TEST(test_charge_state_names);
    return UNITY_END();
}
