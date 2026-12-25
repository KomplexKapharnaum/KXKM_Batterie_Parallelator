/**
 * Device health score: exercises the production functions of bmu_i2c.cpp.
 * The protection harness of test_overcurrent is included for its ESP-IDF
 * fakes; its main() is renamed and its cases are not run here.
 */
#define main overcurrent_suite_main
#include "../../test_overcurrent/main/test_overcurrent.cpp"
#undef main

static bmu_device_health_t health(uint8_t score, uint8_t fails = 0)
{
    bmu_device_health_t h = {score, fails};
    return h;
}

void test_success_adds_five_and_clears_failures(void)
{
    bmu_device_health_t h = health(50, 3);
    bmu_i2c_health_record_success(&h);
    TEST_ASSERT_EQUAL_UINT8(55, h.score);
    TEST_ASSERT_EQUAL_UINT8(0, h.consec_fails);
}
void test_success_caps_at_100(void)
{
    bmu_device_health_t h = health(98);
    bmu_i2c_health_record_success(&h);
    TEST_ASSERT_EQUAL_UINT8(100, h.score);
}
void test_failure_removes_twenty_and_counts(void)
{
    bmu_device_health_t h = health(100);
    bmu_i2c_health_record_failure(&h);
    TEST_ASSERT_EQUAL_UINT8(80, h.score);
    TEST_ASSERT_EQUAL_UINT8(1, h.consec_fails);
}
void test_failure_floors_at_zero(void)
{
    bmu_device_health_t h = health(10);
    bmu_i2c_health_record_failure(&h);
    TEST_ASSERT_EQUAL_UINT8(0, h.score);
}
void test_five_failures_reach_zero(void)
{
    bmu_device_health_t h = health(100);
    for (int i = 0; i < 5; i++) bmu_i2c_health_record_failure(&h);
    TEST_ASSERT_EQUAL_UINT8(0, h.score);
    TEST_ASSERT_EQUAL_UINT8(5, h.consec_fails);
}
void test_twenty_successes_recover_fully(void)
{
    bmu_device_health_t h = health(0, 5);
    for (int i = 0; i < 20; i++) bmu_i2c_health_record_success(&h);
    TEST_ASSERT_EQUAL_UINT8(100, h.score);
}
void test_warning_starts_below_60(void)
{
    bmu_device_health_t h = health(60);
    TEST_ASSERT_FALSE(bmu_i2c_health_is_warn(&h));
    h.score = 59;
    TEST_ASSERT_TRUE(bmu_i2c_health_is_warn(&h));
}
void test_critical_starts_below_30(void)
{
    bmu_device_health_t h = health(30);
    TEST_ASSERT_FALSE(bmu_i2c_health_is_critical(&h));
    h.score = 29;
    TEST_ASSERT_TRUE(bmu_i2c_health_is_critical(&h));
}
void test_reconnection_needs_60_again(void)
{
    bmu_device_health_t h = health(59);
    TEST_ASSERT_FALSE(bmu_i2c_health_can_reconnect(&h));
    h.score = 60;
    TEST_ASSERT_TRUE(bmu_i2c_health_can_reconnect(&h));
}

int main(void)
{
    /* Same preparation as the harness main(). */
    i2c_master_bus_handle_t bus = NULL;
    if (bmu_i2c_init(&bus) != ESP_OK) return 1;
    i2c_mutex = last_mutex;
    UNITY_BEGIN();
    RUN_TEST(test_success_adds_five_and_clears_failures);
    RUN_TEST(test_success_caps_at_100);
    RUN_TEST(test_failure_removes_twenty_and_counts);
    RUN_TEST(test_failure_floors_at_zero);
    RUN_TEST(test_five_failures_reach_zero);
    RUN_TEST(test_twenty_successes_recover_fully);
    RUN_TEST(test_warning_starts_below_60);
    RUN_TEST(test_critical_starts_below_30);
    RUN_TEST(test_reconnection_needs_60_again);
    return UNITY_END();
}
