/**
 * BLE notifications: compiles the production battery, system and control
 * services and records what they hand to NimBLE.
 */
#include <unity.h>
#include "../../test_ble_frames/main/ble_fakes.h"
#include "bmu_ble_wire.h"
#include "bmu_ui_logic.h"

static const struct ble_gatt_svc_def *s_svc[4];
static const struct ble_gatt_chr_def *chr(int s, uint16_t suffix)
{
    const struct ble_gatt_chr_def *c = find_chr(s_svc[s], suffix);
    TEST_ASSERT_NOT_NULL_MESSAGE(c, "characteristic missing");
    return c;
}
enum { BAT, SYS, CTL, PARK };
static uint16_t handle(int s, uint16_t suffix) { return *chr(s, suffix)->val_handle; }
static int updates_of(uint16_t h)
{
    int n = 0;
    for (int i = 0; i < f_nb_updated; i++) n += f_updated[i] == h;
    return n;
}
static void expect_status(int k, uint16_t conn, uint8_t cmd, uint8_t idx, uint8_t result)
{
    const uint8_t e[3] = {cmd, idx, result};
    TEST_ASSERT_GREATER_THAN_MESSAGE(k, f_nb_sent, "notification missing");
    TEST_ASSERT_EQUAL_UINT16(conn, f_sent[k].conn);
    TEST_ASSERT_EQUAL_UINT16(handle(CTL, 0x33), f_sent[k].handle);
    TEST_ASSERT_EQUAL(3, f_sent[k].len);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(e, f_sent[k].data, 3);
}
static void subscribe(uint16_t conn, bool on) { bmu_ble_control_on_subscribe(conn, handle(CTL, 0x33), on); }
static void send_switch(uint16_t conn, uint8_t idx, uint8_t on)
{
    const uint8_t w[2] = {idx, on};
    TEST_ASSERT_EQUAL(0, gatt_write(chr(CTL, 0x30), conn, w, 2));
}
static void finish(uint32_t ticket, esp_err_t r) { f_result[ticket % 64] = {true, r}; }

void setUp(void)
{
    fakes_reset(4);
    f_nb_updated = f_nb_sent = 0;
    bmu_ble_park_notify_stop();
    bmu_ble_park_notify_start();
}
void tearDown(void)
{
    for (uint16_t c = 1; c <= 8; c++) {
        subscribe(c, false);
        bmu_ble_control_on_disconnect(c);
        bmu_ble_park_on_disconnect(c);
    }
    for (int i = 0; i < 64; i++) f_result[i] = {true, ESP_OK};
    fire("ble_cmd_wait");
}

/* ── Télémétrie ────────────────────────────────────────────────────── */
void test_battery_tick_updates_each_present_channel_once(void)
{
    fire("ble_bat_notify");
    for (int i = 0; i < 4; i++) {
        TEST_ASSERT_EQUAL(1, updates_of(handle(BAT, 0x10 + i)));
    }
    TEST_ASSERT_EQUAL(0, updates_of(handle(BAT, 0x14)));
    TEST_ASSERT_EQUAL(1, updates_of(handle(BAT, 0x3A)));
    TEST_ASSERT_EQUAL(1, updates_of(handle(BAT, 0x3B)));
    TEST_ASSERT_EQUAL_MESSAGE(0, f_nb_sent, "sent to a link the stack cannot find");
}
void test_system_tick_updates_heap_and_solar(void)
{
    fire("ble_sys_notify");
    TEST_ASSERT_EQUAL(1, updates_of(handle(SYS, 0x21)));
    TEST_ASSERT_EQUAL(1, updates_of(handle(SYS, 0x25)));
    TEST_ASSERT_EQUAL(2, f_nb_updated);
    TEST_ASSERT_EQUAL(0, f_nb_sent);
}

/* ── Statut de commande ────────────────────────────────────────────── */
void test_status_goes_to_the_link_that_wrote(void)
{
    subscribe(2, true);
    subscribe(3, true);
    send_switch(3, 1, 1);
    TEST_ASSERT_EQUAL(1, f_nb_sent);
    expect_status(0, 3, 0, 1, 0);
}
void test_status_is_not_sent_to_an_unsubscribed_link(void)
{
    subscribe(2, true);
    send_switch(3, 1, 1);
    TEST_ASSERT_EQUAL(0, f_nb_sent);
    subscribe(3, true);
    subscribe(3, false);
    send_switch(3, 1, 0);
    TEST_ASSERT_EQUAL(0, f_nb_sent);
}
void test_subscription_to_another_characteristic_does_not_count(void)
{
    bmu_ble_control_on_subscribe(3, handle(BAT, 0x10), true);
    send_switch(3, 1, 1);
    TEST_ASSERT_EQUAL(0, f_nb_sent);
}
void test_every_write_path_answers_its_link(void)
{
    subscribe(5, true);
    const uint8_t bad[2] = {9, 1}, rst[2] = {0, 0}, label[3] = {1, 'a', 'b'};
    gatt_write(chr(CTL, 0x30), 5, bad, 2);
    f_wait_ret = ESP_ERR_NOT_ALLOWED;
    gatt_write(chr(CTL, 0x31), 5, rst, 2);
    gatt_write(chr(CTL, 0x32), 5, rst, 2);
    gatt_write(chr(CTL, 0x36), 5, label, 3);
    TEST_ASSERT_EQUAL(4, f_nb_sent);
    expect_status(0, 5, 0, 9, 1);
    expect_status(1, 5, 1, 0, 2);
    expect_status(2, 5, 2, 0xFF, 3);
    expect_status(3, 5, 4, 1, 0);
}
void test_deferred_result_follows_the_pending_code(void)
{
    subscribe(2, true);
    f_wait_ret = ESP_ERR_NOT_FINISHED;
    send_switch(2, 1, 1);
    const uint32_t ticket = f_next_ticket;
    expect_status(0, 2, 0, 1, 4);
    fire("ble_cmd_wait");
    TEST_ASSERT_EQUAL(1, f_nb_sent);
    finish(ticket, ESP_OK);
    fire("ble_cmd_wait");
    fire("ble_cmd_wait");
    TEST_ASSERT_EQUAL(2, f_nb_sent);
    expect_status(1, 2, 0, 1, 0);
}
void test_two_deferred_commands_both_get_their_result(void)
{
    subscribe(2, true);
    subscribe(3, true);
    f_wait_ret = ESP_ERR_NOT_FINISHED;
    send_switch(2, 1, 1);
    const uint32_t first = f_next_ticket;
    send_switch(3, 2, 1);
    finish(first, ESP_ERR_TIMEOUT);
    finish(f_next_ticket, ESP_OK);
    fire("ble_cmd_wait");
    TEST_ASSERT_EQUAL(4, f_nb_sent);
    expect_status(2, 2, 0, 1, 3);
    expect_status(3, 3, 0, 2, 0);
}
void test_deferred_result_is_not_sent_after_the_link_is_gone(void)
{
    subscribe(2, true);
    f_wait_ret = ESP_ERR_NOT_FINISHED;
    send_switch(2, 1, 1);
    subscribe(2, false); /* TERM, puis déconnexion */
    bmu_ble_control_on_disconnect(2);
    subscribe(2, true); /* le numéro de lien est réattribué */
    finish(f_next_ticket, ESP_OK);
    fire("ble_cmd_wait");
    TEST_ASSERT_EQUAL(1, f_nb_sent);
    TEST_ASSERT_EQUAL(0, gatt_read(chr(CTL, 0x33)));
    const uint8_t e[3] = {0, 1, 0}; /* la lecture donne bien le résultat */
    TEST_ASSERT_EQUAL_UINT8_ARRAY(e, f_om.data, 3);
}

/* ── État du parc ──────────────────────────────────────────────────── */
static uint8_t summary_byte(int off)
{
    TEST_ASSERT_EQUAL(0, gatt_read(chr(PARK, 0x3C)));
    TEST_ASSERT_GREATER_THAN(off, f_om.len);
    return f_om.data[off];
}
static uint8_t channel_byte(int ch, int off)
{
    TEST_ASSERT_EQUAL(0, gatt_read(chr(PARK, 0x3D)));
    TEST_ASSERT_GREATER_THAN(2 + 5 * ch + off, f_om.len);
    return f_om.data[2 + 5 * ch + off];
}
static uint8_t park_flags(void) { return summary_byte(1); }
static uint8_t ch_flags(int ch) { return channel_byte(ch, 1); }

void test_park_is_readable_without_pairing(void)
{
    for (uint16_t s = 0x3C; s <= 0x3D; s++) {
        TEST_ASSERT_EQUAL_HEX(BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY, chr(PARK, s)->flags);
    }
}
void test_park_summary_fits_the_default_mtu(void)
{
    f_prot.nb_ina = 32;
    TEST_ASSERT_EQUAL(0, gatt_read(chr(PARK, 0x3C)));
    TEST_ASSERT_EQUAL(18, f_om.len);
    TEST_ASSERT_EQUAL(0, gatt_read(chr(PARK, 0x3D)));
    TEST_ASSERT_EQUAL(2 + 32 * 5, f_om.len);
}
void test_healthy_park_has_no_flag(void)
{
    TEST_ASSERT_EQUAL_HEX8(0, park_flags());
    TEST_ASSERT_EQUAL_HEX8(0xFF, summary_byte(3));
    for (int i = 0; i < 4; i++) TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT, ch_flags(i));
}
void test_overload_and_worst_channel(void)
{
    f_prot.overload_worst = 2; /* surcharge non confirmée : pas publiée */
    TEST_ASSERT_EQUAL_HEX8(0xFF, summary_byte(3));
    f_prot.fleet_overload = true;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_PARK_OVERLOAD, park_flags());
    TEST_ASSERT_EQUAL_UINT8(2, summary_byte(3));
}
void test_lost_board_follows_the_screen_rule(void)
{
    for (int present = 0; present < 2; present++) {
        for (int off = 0; off < 2; off++) {
            f_tca[0].lost = !present;
            f_prot.off_unconfirmed[1] = off;
            const bool screen = ui_board_pending_removal(present, off ? 0x02 : 0);
            TEST_ASSERT_EQUAL(screen, (park_flags() & BMU_WIRE_PARK_BOARD_LOST) != 0);
            TEST_ASSERT_EQUAL_HEX8(screen ? 0x01 : 0, summary_byte(2));
        }
    }
}
void test_other_park_flags(void)
{
    f_prot.store_ok = false;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_PARK_STORE_LOST, park_flags());
    f_prot.store_ok = true;
    f_pairing.window_open = true;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_PARK_PAIRING_OPEN, park_flags());
    f_pairing.window_open = false;
    f_prot.rint_open[1] = true;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_PARK_RINT_BUSY, park_flags());
    f_prot.rint_open[1] = false;
    f_prot.stray_current[3] = true;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_PARK_AUTO_SUSPENDED, park_flags());
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT | BMU_WIRE_CH_STRAY, ch_flags(3));
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT, ch_flags(2));
}
void test_each_channel_flag(void)
{
    f_prot.operator_off[0] = true;
    f_prot.off_unconfirmed[1] = true;
    f_prot.close_fail[2] = BMU_CLOSE_FAIL_MAX - 1;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT, ch_flags(2));
    f_prot.close_fail[2] = BMU_CLOSE_FAIL_MAX;
    f_prot.pending_mask = 1u << 3;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT | BMU_WIRE_CH_OPERATOR_OFF, ch_flags(0));
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT | BMU_WIRE_CH_OFF_UNCONFIRMED, ch_flags(1));
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT | BMU_WIRE_CH_SET_ASIDE, ch_flags(2));
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT | BMU_WIRE_CH_ON_PENDING, ch_flags(3));
    f_ina[0].ready = false;
    f_prot.channel_hold[0] = true;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_HELD | BMU_WIRE_CH_OPERATOR_OFF, ch_flags(0));
}
void test_waiting_return_only_below_the_return_voltage(void)
{
    f_prot.return_required[0] = f_prot.return_required[1] = true;
    f_prot.battery_voltages[0] = BMU_RETURN_VOLTAGE_MV - 1;
    f_prot.battery_voltages[1] = BMU_RETURN_VOLTAGE_MV;
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT | BMU_WIRE_CH_WAITING_RETURN, ch_flags(0));
    TEST_ASSERT_EQUAL_HEX8(BMU_WIRE_CH_PRESENT, ch_flags(1));
}
void test_causes_state_and_reconnect_count(void)
{
    f_prot.battery_state[1] = BMU_STATE_ERROR;
    f_prot.error_latched[1] = true;
    f_prot.cut_cause[1] = BMU_CUT_OPERATOR;
    f_prot.error_cause[1] = BMU_CUT_OVERCURRENT;
    f_prot.error_cause[2] = BMU_CUT_OVERCURRENT; /* sans verrou : pas publiée */
    f_prot.nb_switch[1] = 300;
    TEST_ASSERT_EQUAL_UINT8(3, channel_byte(1, 0));
    TEST_ASSERT_EQUAL_UINT8(9, channel_byte(1, 2));
    TEST_ASSERT_EQUAL_UINT8(3, channel_byte(1, 3));
    TEST_ASSERT_EQUAL_UINT8(0, channel_byte(2, 3));
    TEST_ASSERT_EQUAL_UINT8(255, channel_byte(1, 4));
}
void test_park_is_notified_on_change_only(void)
{
    const uint16_t sum = handle(PARK, 0x3C), ch = handle(PARK, 0x3D);
    fire("ble_park");
    TEST_ASSERT_EQUAL(1, updates_of(sum));
    TEST_ASSERT_EQUAL(1, updates_of(ch));
    fire("ble_park");
    f_prot.battery_voltages[0] += 10; /* la tension n'est pas dans l'état du parc */
    fire("ble_park");
    TEST_ASSERT_EQUAL(1, updates_of(sum));
    TEST_ASSERT_EQUAL(1, updates_of(ch));
    f_pairing.window_open = true; /* parc seul */
    fire("ble_park");
    TEST_ASSERT_EQUAL(2, updates_of(sum));
    TEST_ASSERT_EQUAL(1, updates_of(ch));
    f_prot.operator_off[0] = true; /* une voie : le CRC change le résumé */
    fire("ble_park");
    TEST_ASSERT_EQUAL(3, updates_of(sum));
    TEST_ASSERT_EQUAL(2, updates_of(ch));
}
void test_park_notifications_are_spaced_by_one_second(void)
{
    for (int i = 0; i < f_nb_timers; i++) {
        if (strcmp(f_timer[i].name, "ble_park") == 0) {
            TEST_ASSERT_EQUAL_UINT32(1000000, f_timer[i].period);
            return;
        }
    }
    TEST_FAIL_MESSAGE("park timer missing");
}
void test_summary_carries_the_crc_of_the_channels(void)
{
    TEST_ASSERT_EQUAL(0, gatt_read(chr(PARK, 0x3D)));
    uint16_t crc = 0xFFFF; /* CRC-16/CCITT-FALSE */
    for (int i = 0; i < f_om.len; i++) {
        crc ^= (uint16_t)(f_om.data[i] << 8);
        for (int b = 0; b < 8; b++) crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    TEST_ASSERT_EQUAL_HEX16(crc, summary_byte(16) | (summary_byte(17) << 8));
}

/* ── Refus et appairage (0x003E) ───────────────────────────────────── */
static const uint8_t *session(void)
{
    TEST_ASSERT_EQUAL(0, gatt_read(chr(PARK, 0x3E)));
    TEST_ASSERT_EQUAL(11, f_om.len);
    return f_om.data;
}
static uint8_t next_count(uint8_t n) { return n == 255 ? 1 : (uint8_t)(n + 1); }
static void expect_new_refusal(uint8_t before, uint8_t cmd, uint8_t channel, uint8_t cause)
{
    const uint8_t *s = session();
    TEST_ASSERT_EQUAL_UINT8(next_count(before), s[1]);
    TEST_ASSERT_EQUAL_UINT8(cmd, s[2]);
    TEST_ASSERT_EQUAL_UINT8(channel, s[3]);
    TEST_ASSERT_EQUAL_UINT8(cause, s[4]);
}

void test_no_refusal_since_boot(void) /* à lancer en premier */
{
    const uint8_t none[5] = {BMU_WIRE_PARK_VERSION, 0, 0xFF, 0xFF, 0};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(none, session(), 5);
}
void test_accepted_command_is_not_a_refusal(void)
{
    const uint8_t before = session()[1];
    send_switch(1, 1, 1);
    send_switch(1, 1, 0);
    TEST_ASSERT_EQUAL_UINT8(before, session()[1]);
}
void test_two_identical_refusals_are_told_apart(void)
{
    f_wait_ret = ESP_ERR_NOT_ALLOWED;
    f_refusal = BMU_REFUSAL_ERROR;
    f_refusal_channel = 2;
    for (int i = 0; i < 2; i++) {
        const uint8_t before = session()[1];
        send_switch(1, 2, 1);
        expect_new_refusal(before, 0, 2, BMU_WIRE_REFUSAL_ERROR);
    }
}
void test_refusals_decided_by_the_ble_service(void)
{
    uint8_t before = session()[1];
    f_rate_ok = false;
    send_switch(1, 3, 1);
    expect_new_refusal(before, 0, 3, BMU_WIRE_REFUSAL_RATE_LIMIT);
    const uint8_t charge[2] = {0xFF, 4}, seuils[1] = {0};
    before = session()[1];
    gatt_write(chr(CTL, 0x31), 1, charge, 2);
    expect_new_refusal(before, 1, 0xFF, BMU_WIRE_REFUSAL_RATE_LIMIT);
    before = session()[1];
    send_switch(1, 9, 1);
    expect_new_refusal(before, 0, 9, BMU_WIRE_REFUSAL_INVALID_REQUEST);
    before = session()[1];
    gatt_write(chr(CTL, 0x32), 1, seuils, 1);
    expect_new_refusal(before, 2, 0xFF, BMU_WIRE_REFUSAL_INVALID_REQUEST);
}
void test_deferred_refusal_is_recorded_when_it_falls(void)
{
    const uint8_t before = session()[1];
    f_wait_ret = ESP_ERR_NOT_FINISHED;
    send_switch(1, 1, 1);
    TEST_ASSERT_EQUAL_UINT8(before, session()[1]);
    f_refusal = BMU_REFUSAL_FLEET_OVERLOAD;
    f_refusal_channel = 1;
    finish(f_next_ticket, ESP_ERR_NOT_ALLOWED);
    fire("ble_cmd_wait");
    expect_new_refusal(before, 0, 1, BMU_WIRE_REFUSAL_FLEET_OVERLOAD);
}
void test_refusal_counter_skips_zero(void)
{
    f_rate_ok = false;
    for (int i = 0; i < 300; i++) {
        const uint8_t before = session()[1];
        send_switch(1, 0, 1);
        TEST_ASSERT_EQUAL_UINT8(next_count(before), session()[1]);
    }
}
void test_pairing_state_is_published_without_secret(void)
{
    f_pairing = {false, 0, 0, 2, 3};
    const uint8_t closed[6] = {0, 0, 0, 0, 2, 3};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(closed, session() + 5, 6);
    f_pairing = {true, 300, 2, 1, 3};
    const uint8_t open[6] = {1, 0x2C, 0x01, 2, 1, 3};
    TEST_ASSERT_EQUAL_UINT8_ARRAY(open, session() + 5, 6);
}
/* ── 0x003E : réservé aux liens authentifiés ───────────────────────── */
static void link_is(uint16_t conn, bool encrypted, bool authenticated, int key_size)
{
    f_link[conn].encrypted = encrypted;
    f_link[conn].authenticated = authenticated;
    f_link[conn].key_size = key_size;
}
static void watch_session(uint16_t conn, bool on)
{
    bmu_ble_park_on_subscribe(conn, handle(PARK, 0x3E), on);
}
static int sent_to(uint16_t conn)
{
    int n = 0;
    for (int i = 0; i < f_nb_sent; i++) {
        n += f_sent[i].conn == conn && f_sent[i].handle == handle(PARK, 0x3E);
    }
    return n;
}

void test_session_read_needs_an_authenticated_link(void)
{
    TEST_ASSERT_EQUAL_HEX(BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC |
                          BLE_GATT_CHR_F_READ_AUTHEN | BLE_GATT_CHR_F_NOTIFY,
                          chr(PARK, 0x3E)->flags);
    TEST_ASSERT_EQUAL(16, chr(PARK, 0x3E)->min_key_size);
}
void test_session_is_never_notified_to_an_unauthenticated_link(void)
{
    link_is(1, false, false, 0);
    link_is(2, true, false, 16); /* chiffré sans code */
    link_is(3, true, true, 7);   /* clé courte */
    for (uint16_t c = 1; c <= 3; c++) watch_session(c, true);
    fire("ble_park");
    f_pairing.bonds = 2;
    fire("ble_park");
    TEST_ASSERT_EQUAL(0, f_nb_sent);
    TEST_ASSERT_EQUAL_MESSAGE(0, updates_of(handle(PARK, 0x3E)), "diffusé par la pile à tous");
}
void test_session_is_notified_to_authenticated_subscribers_on_change(void)
{
    link_is(4, true, true, 16);
    link_is(5, true, true, 16);
    watch_session(4, true);
    fire("ble_park");
    fire("ble_park");
    TEST_ASSERT_EQUAL(1, sent_to(4));
    TEST_ASSERT_EQUAL(11, f_sent[0].len);
    TEST_ASSERT_EQUAL(0, sent_to(5)); /* pas abonné */
    f_pairing.bonds = 1;
    fire("ble_park");
    TEST_ASSERT_EQUAL(2, sent_to(4));
    f_rate_ok = false;
    send_switch(1, 0, 1);
    fire("ble_park");
    TEST_ASSERT_EQUAL(3, sent_to(4));
    bmu_ble_park_on_disconnect(4);
    f_pairing.bonds = 2;
    fire("ble_park");
    TEST_ASSERT_EQUAL(3, sent_to(4));
}

int main(void)
{
    s_svc[BAT] = bmu_ble_battery_svc_defs();
    s_svc[SYS] = bmu_ble_system_svc_defs();
    s_svc[CTL] = bmu_ble_control_svc_defs();
    s_svc[PARK] = bmu_ble_park_svc_defs();
    assign_handles(s_svc, 4);
    bmu_ble_battery_notify_start();
    bmu_ble_system_notify_start();

    UNITY_BEGIN();
    RUN_TEST(test_no_refusal_since_boot);
    RUN_TEST(test_battery_tick_updates_each_present_channel_once);
    RUN_TEST(test_system_tick_updates_heap_and_solar);
    RUN_TEST(test_status_goes_to_the_link_that_wrote);
    RUN_TEST(test_status_is_not_sent_to_an_unsubscribed_link);
    RUN_TEST(test_subscription_to_another_characteristic_does_not_count);
    RUN_TEST(test_every_write_path_answers_its_link);
    RUN_TEST(test_deferred_result_follows_the_pending_code);
    RUN_TEST(test_two_deferred_commands_both_get_their_result);
    RUN_TEST(test_deferred_result_is_not_sent_after_the_link_is_gone);
    RUN_TEST(test_park_is_readable_without_pairing);
    RUN_TEST(test_park_summary_fits_the_default_mtu);
    RUN_TEST(test_healthy_park_has_no_flag);
    RUN_TEST(test_overload_and_worst_channel);
    RUN_TEST(test_lost_board_follows_the_screen_rule);
    RUN_TEST(test_other_park_flags);
    RUN_TEST(test_each_channel_flag);
    RUN_TEST(test_waiting_return_only_below_the_return_voltage);
    RUN_TEST(test_causes_state_and_reconnect_count);
    RUN_TEST(test_park_is_notified_on_change_only);
    RUN_TEST(test_park_notifications_are_spaced_by_one_second);
    RUN_TEST(test_summary_carries_the_crc_of_the_channels);
    RUN_TEST(test_accepted_command_is_not_a_refusal);
    RUN_TEST(test_two_identical_refusals_are_told_apart);
    RUN_TEST(test_refusals_decided_by_the_ble_service);
    RUN_TEST(test_deferred_refusal_is_recorded_when_it_falls);
    RUN_TEST(test_refusal_counter_skips_zero);
    RUN_TEST(test_pairing_state_is_published_without_secret);
    RUN_TEST(test_session_read_needs_an_authenticated_link);
    RUN_TEST(test_session_is_never_notified_to_an_unauthenticated_link);
    RUN_TEST(test_session_is_notified_to_authenticated_subscribers_on_change);
    return UNITY_END();
}
