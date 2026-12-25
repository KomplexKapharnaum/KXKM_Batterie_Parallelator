/**
 * Snapshot published by the protection to the screen and BLE: runs the
 * production protection through the harness of test_overcurrent (whose main()
 * is renamed and whose cases are not run here).
 */
#define main overcurrent_suite_main
#include "../../test_overcurrent/main/test_overcurrent.cpp"
#undef main

static bmu_snapshot_t published(void)
{
    bmu_snapshot_t snap;
    tick();
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    return snap;
}

void test_snapshot_has_one_entry_per_sensor_with_its_measures(void)
{
    chip[2].bus_v = 27.2;
    boot();
    wire_queues();
    tick();
    chip[2].current_a = 3.5;
    const bmu_snapshot_t s = published();
    TEST_ASSERT_EQUAL_UINT8(NB_BAT, s.nb_batteries);
    TEST_ASSERT_TRUE(s.topology_ok);
    TEST_ASSERT_TRUE(s.store_ok);
    TEST_ASSERT_FLOAT_WITHIN(4.0f, 27200.0f, s.battery[2].voltage_mv);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.5f, s.battery[2].current_a);
    TEST_ASSERT_EQUAL(BMU_STATE_CONNECTED, s.battery[2].state);
}
void test_fleet_max_and_mean_ignore_an_open_channel(void)
{
    chip[2].bus_v = 27.3;
    boot();
    wire_queues();
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 1, false));
    chip[1].bus_v = 27.4;
    const bmu_snapshot_t s = published();
    TEST_ASSERT_NOT_EQUAL(BMU_STATE_CONNECTED, s.battery[1].state);
    TEST_ASSERT_FLOAT_WITHIN(4.0f, 27300.0f, s.fleet_max_mv);
    TEST_ASSERT_FLOAT_WITHIN(4.0f, 27100.0f, s.fleet_mean_mv);
}
void test_fleet_max_and_mean_are_zero_when_nothing_is_connected(void)
{
    for (int i = 0; i < NB_BAT; i++) chip[i].bus_v = 10.0;
    boot();
    wire_queues();
    const bmu_snapshot_t s = published();
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, s.fleet_max_mv);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.0f, s.fleet_mean_mv);
}
void test_sensor_read_error_lowers_its_published_health_score(void)
{
    boot();
    wire_queues();
    TEST_ASSERT_EQUAL_UINT8(100, published().battery[0].health_score);
    chip[0].read_errors = 1;
    chip[0].read_error = ESP_FAIL;
    const bmu_snapshot_t s = published();
    TEST_ASSERT_LESS_THAN_UINT8(100, s.battery[0].health_score);
    TEST_ASSERT_EQUAL_UINT8(100, s.battery[1].health_score);
}

int main(void)
{
    /* Same preparation as the harness main(). */
    i2c_master_bus_handle_t bus = NULL;
    if (bmu_i2c_init(&bus) != ESP_OK) return 1;
    i2c_mutex = last_mutex;
    UNITY_BEGIN();
    RUN_TEST(test_snapshot_has_one_entry_per_sensor_with_its_measures);
    RUN_TEST(test_fleet_max_and_mean_ignore_an_open_channel);
    RUN_TEST(test_fleet_max_and_mean_are_zero_when_nothing_is_connected);
    RUN_TEST(test_sensor_read_error_lowers_its_published_health_score);
    return UNITY_END();
}
