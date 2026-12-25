/**
 * Bit-bang I2C (bus 2): compiles the production bmu_i2c_bitbang.c against a
 * slave simulated on the two wires, which decodes START, STOP, bytes and ACKs
 * from the GPIO levels the driver writes.
 */
#include <unity.h>
#include <cstring>
#include <string>
#include <vector>
#include "bmu_i2c_bitbang.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/semphr.h"

#define SDA 4
#define SCL 5
#define SLAVE 0x40

static int m_sda, m_scl, sl_sda;       /* master levels, slave open drain */
static int bits;                       /* rising edges in the current byte */
static uint8_t shift;
static bool addressed, reading, first_byte, master_ack;
static int nack_data_from;             /* index of the first data byte refused */
static std::vector<uint8_t> rx, to_send;
static size_t tx_pos;
static std::string trace;              /* S start, P stop, A/N master ack */
static uint32_t last_delay_us;
static int held;                       /* mutex takes minus gives */
static gpio_config_t io;

static int sda_line(void) { return m_sda & sl_sda; }
static void drive_bit(int i) { sl_sda = (to_send.at(tx_pos) >> i) & 1; }

static void scl_rise(void)
{
    bits++;
    if (!reading && bits <= 8) shift = (uint8_t)((shift << 1) | sda_line());
    if (reading && bits == 9) {
        master_ack = sda_line() == 0;
        trace += master_ack ? 'A' : 'N';
    }
}
static void scl_fall(void)
{
    if (!addressed && !first_byte) return;
    if (!reading) {
        if (bits == 8) {
            bool ack;
            if (first_byte) {
                rx.push_back(shift);
                ack = (shift >> 1) == SLAVE;
                addressed = ack;
            } else {
                ack = (int)rx.size() - 1 < nack_data_from;
                rx.push_back(shift);
            }
            sl_sda = ack ? 0 : 1;
        } else if (bits == 9) {
            sl_sda = 1;
            bits = 0;
            if (first_byte) {
                first_byte = false;
                if (addressed && (shift & 1)) { reading = true; drive_bit(7); }
            }
        }
    } else if (bits < 8) {
        if (bits > 0) drive_bit(7 - bits);
    } else if (bits == 8) {
        sl_sda = 1;
    } else {
        bits = 0;
        tx_pos++;
        if (master_ack) drive_bit(7); else reading = false, addressed = false;
    }
}

extern "C" {
esp_err_t gpio_config(const gpio_config_t *c) { io = *c; return ESP_OK; }
int gpio_set_level(int pin, uint32_t level)
{
    if (pin == SDA) {
        const int before = sda_line();
        m_sda = (int)level;
        if (m_scl && before && !sda_line()) {
            trace += 'S';
            first_byte = true;
            addressed = reading = false;
            bits = 0;
        } else if (m_scl && !before && sda_line()) {
            trace += 'P';
            first_byte = addressed = reading = false;
        }
    } else if (pin == SCL && (int)level != m_scl) {
        m_scl = (int)level;
        if (m_scl) scl_rise(); else scl_fall();
    }
    return 0;
}
int gpio_get_level(int pin) { return pin == SDA ? sda_line() : m_scl; }
void esp_rom_delay_us(uint32_t us) { last_delay_us = us; }
}
SemaphoreHandle_t xSemaphoreCreateMutex(void) { static int m; return &m; }
BaseType_t xSemaphoreTake(SemaphoreHandle_t, TickType_t) { held++; return pdTRUE; }
BaseType_t xSemaphoreGive(SemaphoreHandle_t) { held--; return pdTRUE; }

static bmu_i2c_bb_handle_t bus;

void setUp(void)
{
    m_sda = m_scl = sl_sda = 1;
    addressed = reading = first_byte = false;
    nack_data_from = 1000;
    rx.clear();
    to_send.assign(8, 0xFF);
    tx_pos = 0;
    trace.clear();
    held = 0;
    const bmu_i2c_bb_config_t cfg = {SDA, SCL, 50000};
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_bb_init(&cfg, &bus));
}
void tearDown(void) { TEST_ASSERT_EQUAL_MESSAGE(0, held, "bus mutex not released"); }

void test_init_configures_both_lines_open_drain_with_pull_up(void)
{
    TEST_ASSERT_EQUAL((1 << SDA) | (1 << SCL), io.pin_bit_mask);
    TEST_ASSERT_EQUAL(GPIO_MODE_INPUT_OUTPUT_OD, io.mode);
    TEST_ASSERT_EQUAL(GPIO_PULLUP_ENABLE, io.pull_up_en);
}
void test_half_period_follows_the_frequency(void)
{
    bmu_i2c_bb_probe(bus, SLAVE);
    TEST_ASSERT_EQUAL_UINT32(10, last_delay_us);
}
void test_half_period_is_at_least_one_microsecond(void)
{
    const bmu_i2c_bb_config_t cfg = {SDA, SCL, 1000000};
    bmu_i2c_bb_init(&cfg, &bus);
    bmu_i2c_bb_probe(bus, SLAVE);
    TEST_ASSERT_EQUAL_UINT32(1, last_delay_us);
}
void test_probe_answers_only_for_the_present_address(void)
{
    TEST_ASSERT_TRUE(bmu_i2c_bb_probe(bus, SLAVE));
    TEST_ASSERT_FALSE(bmu_i2c_bb_probe(bus, 0x41));
    TEST_ASSERT_EQUAL_STRING("SPSP", trace.c_str());
}
void test_write_reg16_sends_address_register_then_msb_first(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_bb_write_reg16(bus, SLAVE, 0x05, 0x1234));
    const uint8_t expected[4] = {0x80, 0x05, 0x12, 0x34};
    TEST_ASSERT_EQUAL(4, rx.size());
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, rx.data(), 4);
    TEST_ASSERT_EQUAL_STRING("SP", trace.c_str());
}
void test_read_reg16_uses_a_repeated_start_and_acks_all_but_the_last_byte(void)
{
    to_send = {0xAB, 0xCD};
    to_send.resize(8, 0xFF);
    uint16_t value = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_bb_read_reg16(bus, SLAVE, 0x05, &value));
    TEST_ASSERT_EQUAL_HEX16(0xABCD, value);
    const uint8_t expected[3] = {0x80, 0x05, 0x81};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected, rx.data(), 3);
    TEST_ASSERT_EQUAL_STRING("SSANP", trace.c_str());
}
void test_absent_device_is_reported_and_the_bus_is_stopped(void)
{
    uint16_t value = 0x5555;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, bmu_i2c_bb_read_reg16(bus, 0x41, 0x05, &value));
    TEST_ASSERT_EQUAL_HEX16(0x5555, value);
    TEST_ASSERT_EQUAL_STRING("SP", trace.c_str());
}
void test_refused_data_byte_fails_and_stops_without_sending_the_rest(void)
{
    nack_data_from = 1;
    TEST_ASSERT_EQUAL(ESP_FAIL, bmu_i2c_bb_write_reg16(bus, SLAVE, 0x05, 0x1234));
    TEST_ASSERT_EQUAL(3, rx.size());
    TEST_ASSERT_EQUAL_STRING("SP", trace.c_str());
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_init_configures_both_lines_open_drain_with_pull_up);
    RUN_TEST(test_half_period_follows_the_frequency);
    RUN_TEST(test_half_period_is_at_least_one_microsecond);
    RUN_TEST(test_probe_answers_only_for_the_present_address);
    RUN_TEST(test_write_reg16_sends_address_register_then_msb_first);
    RUN_TEST(test_read_reg16_uses_a_repeated_start_and_acks_all_but_the_last_byte);
    RUN_TEST(test_absent_device_is_reported_and_the_bus_is_stopped);
    RUN_TEST(test_refused_data_byte_fails_and_stops_without_sending_the_rest);
    return UNITY_END();
}
