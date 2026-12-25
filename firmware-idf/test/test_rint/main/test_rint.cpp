/**
 * Internal resistance: the preconditions (guard_check) and the computation
 * (compute_result) are static in bmu_rint.cpp, so the source is included here
 * and left out of the link. The protection harness of test_overcurrent
 * provides a real protection context; its main() is renamed.
 * The measurement sequence itself is covered by test_overcurrent.
 */
#define main overcurrent_suite_main
#include "../../test_overcurrent/main/test_overcurrent.cpp"
#undef main
#define TAG RINT_TAG
#define now_ms rint_now_ms
#include "../../../components/bmu_rint/bmu_rint.cpp"
#undef TAG
#undef now_ms

/* Ready to measure with the first `connected` channels closed. */
static void ready(int connected)
{
    for (int i = connected; i < NB_BAT; i++) chip[i].bus_v = 0.0;
    boot();
    ticks(2);
    bmu_rint_set_ctx(&prot);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_init());
    s_measuring = false;
}
static bmu_rint_result_t compute(float v_load, float i_load, float v_fast, float v_stable)
{
    return compute_result(v_load, i_load, v_fast, v_stable, 9999999LL);
}

void test_guard_accepts_four_connected_channels(void)
{
    ready(4);
    TEST_ASSERT_EQUAL(ESP_OK, guard_check(0));
}
void test_guard_accepts_exactly_two_connected_channels(void)
{
    ready(2);
    TEST_ASSERT_EQUAL(ESP_OK, guard_check(0));
}
void test_guard_refuses_a_single_connected_channel(void)
{
    ready(1);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, guard_check(0));
}
void test_guard_refuses_when_any_channel_is_in_error(void)
{
    ready(4);
    chip[3].current_a = ERROR_A + 0.1;
    tick();
    TEST_ASSERT_EQUAL(BMU_STATE_ERROR, bmu_protection_get_state(&prot, 3));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, guard_check(0));
}
void test_guard_refuses_a_disconnected_target(void)
{
    ready(3);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, guard_check(3));
}
void test_guard_refuses_while_a_measure_is_running(void)
{
    ready(4);
    s_measuring = true;
    const esp_err_t ret = guard_check(0);
    s_measuring = false;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, ret);
}
void test_guard_refuses_an_index_without_sensor(void)
{
    ready(4);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, guard_check(NB_BAT));
}
void test_guard_refuses_without_protection_context(void)
{
    bmu_rint_set_ctx(NULL);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, guard_check(0));
}
void test_resistance_is_voltage_rebound_over_current(void)
{
    const bmu_rint_result_t r = compute(26000, 3.0f, 26045, 26072);
    TEST_ASSERT_TRUE(r.valid);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 15.0f, r.r_ohmic_mohm);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 24.0f, r.r_total_mohm);
}
void test_current_below_minimum_is_invalid(void)
{
    TEST_ASSERT_FALSE(compute(26000, 0.2f, 26045, 26072).valid);
}
void test_current_at_minimum_is_valid(void)
{
    const bmu_rint_result_t r = compute(26000, 0.5f, 26020, 26030);
    TEST_ASSERT_TRUE(r.valid);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 40.0f, r.r_ohmic_mohm);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, 60.0f, r.r_total_mohm);
}
void test_voltage_that_does_not_rebound_is_invalid(void)
{
    TEST_ASSERT_FALSE(compute(26050, 3.0f, 26000, 26072).valid);
}
void test_ohmic_resistance_above_maximum_is_invalid(void)
{
    TEST_ASSERT_FALSE(compute(26000, 3.0f, 27600, 27700).valid);
}
void test_total_below_ohmic_is_invalid(void)
{
    TEST_ASSERT_FALSE(compute(26000, 3.0f, 26072, 26045).valid);
}
void test_current_sign_does_not_change_the_result(void)
{
    const bmu_rint_result_t p = compute(26000, 3.0f, 26045, 26072);
    const bmu_rint_result_t n = compute(26000, -3.0f, 26045, 26072);
    TEST_ASSERT_TRUE(n.valid);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, p.r_ohmic_mohm, n.r_ohmic_mohm);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, p.r_total_mohm, n.r_total_mohm);
}
void test_small_rebound_at_high_current_is_valid(void)
{
    const bmu_rint_result_t r = compute(26000, 10.0f, 26005, 26008);
    TEST_ASSERT_TRUE(r.valid);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.5f, r.r_ohmic_mohm);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 0.8f, r.r_total_mohm);
}
void test_raw_values_are_kept_even_when_invalid(void)
{
    const bmu_rint_result_t r = compute(26000, 0.1f, 26052.5f, 26073);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 26000.0f, r.v_load_mv);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.1f, r.i_load_a);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 26052.5f, r.v_ocv_fast_mv);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 26073.0f, r.v_ocv_stable_mv);
    TEST_ASSERT_EQUAL_INT64(9999999LL, r.timestamp_ms);
}

int main(void)
{
    /* Same preparation as the harness main(). */
    i2c_master_bus_handle_t bus = NULL;
    if (bmu_i2c_init(&bus) != ESP_OK) return 1;
    i2c_mutex = last_mutex;
    UNITY_BEGIN();
    RUN_TEST(test_guard_accepts_four_connected_channels);
    RUN_TEST(test_guard_accepts_exactly_two_connected_channels);
    RUN_TEST(test_guard_refuses_a_single_connected_channel);
    RUN_TEST(test_guard_refuses_when_any_channel_is_in_error);
    RUN_TEST(test_guard_refuses_a_disconnected_target);
    RUN_TEST(test_guard_refuses_while_a_measure_is_running);
    RUN_TEST(test_guard_refuses_an_index_without_sensor);
    RUN_TEST(test_guard_refuses_without_protection_context);
    RUN_TEST(test_resistance_is_voltage_rebound_over_current);
    RUN_TEST(test_current_below_minimum_is_invalid);
    RUN_TEST(test_current_at_minimum_is_valid);
    RUN_TEST(test_voltage_that_does_not_rebound_is_invalid);
    RUN_TEST(test_ohmic_resistance_above_maximum_is_invalid);
    RUN_TEST(test_total_below_ohmic_is_invalid);
    RUN_TEST(test_current_sign_does_not_change_the_result);
    RUN_TEST(test_small_rebound_at_high_current_is_valid);
    RUN_TEST(test_raw_values_are_kept_even_when_invalid);
    return UNITY_END();
}
