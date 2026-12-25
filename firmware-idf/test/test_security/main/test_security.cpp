// Règles BLE et écran : compile les en-têtes de production, pas une copie.
#include "bmu_ble_logic.h"
#include "bmu_ui_logic.h"
#include "unity.h"

#include <string.h>

void setUp(void) {}
void tearDown(void) {}

/* ── Fenêtre d'appairage ─────────────────────────────────────────── */

static void test_window_closed_by_default(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    TEST_ASSERT_FALSE(ble_window_is_open(&w, 0));
    TEST_ASSERT_FALSE(ble_passkey_may_start(&w, &p, 1, 1000));
    TEST_ASSERT_EQUAL_UINT32(0, ble_window_remaining_s(&w, 1000));
}

static void test_window_opens_then_expires(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_window_open(&w, 1000, 60000);
    TEST_ASSERT_TRUE(ble_passkey_may_start(&w, &p, 1, 60999));
    TEST_ASSERT_EQUAL_UINT32(60, ble_window_remaining_s(&w, 1001));
    TEST_ASSERT_FALSE(ble_window_is_open(&w, 61000));
    TEST_ASSERT_FALSE(ble_passkey_may_start(&w, &p, 1, 61000));
}

static void test_window_close(void)
{
    ble_pairing_window_t w = {};
    ble_window_open(&w, 1000, 60000);
    TEST_ASSERT_TRUE(ble_window_is_open(&w, 2000));
    ble_window_close(&w);
    TEST_ASSERT_FALSE(ble_window_is_open(&w, 2000));
}

/* ── Code ────────────────────────────────────────────────────────── */

static void test_passkey_range(void)
{
    uint32_t code = 0;
    TEST_ASSERT_TRUE(ble_passkey_from_random(1234567u, &code));
    TEST_ASSERT_EQUAL_UINT32(234567u, code);
    TEST_ASSERT_FALSE(ble_passkey_from_random(UINT32_MAX, &code)); /* biais */
}

static void test_passkey_rejection_boundary(void)
{
    /* 4294 tranches entières d'un million tiennent sur 32 bits */
    uint32_t code = 0;
    TEST_ASSERT_TRUE(ble_passkey_from_random(4293999999u, &code));
    TEST_ASSERT_EQUAL_UINT32(999999u, code);
    code = 7;
    TEST_ASSERT_FALSE(ble_passkey_from_random(4294000000u, &code));
    TEST_ASSERT_EQUAL_UINT32(7u, code);
}

static void test_passkey_one_at_a_time(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_aside_t a = {};
    ble_window_open(&w, 0, 60000);
    TEST_ASSERT_EQUAL_INT(BLE_CODE_ACCEPT, ble_code_request(&w, &p, &a, false, 1, 42, 0));
    TEST_ASSERT_EQUAL_INT(BLE_CODE_REFUSE, ble_code_request(&w, &p, &a, false, 2, 43, 100));
    TEST_ASSERT_TRUE(w.refused_other);
    TEST_ASSERT_EQUAL_UINT8(0, w.failures);
    TEST_ASSERT_EQUAL_UINT32(42, p.code);
}

static void test_replaced_code_counts_a_failure(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_aside_t a = {};
    ble_window_open(&w, 0, 60000);
    ble_code_request(&w, &p, &a, false, 1, 1, 0);
    TEST_ASSERT_EQUAL_INT(BLE_CODE_ACCEPT, ble_code_request(&w, &p, &a, false, 1, 2, 10));
    TEST_ASSERT_EQUAL_UINT8(1, w.failures);
    TEST_ASSERT_EQUAL_INT(BLE_CODE_ACCEPT, ble_code_request(&w, &p, &a, false, 1, 3, 20));
    /* Troisième échec : la fenêtre se ferme, plus de code */
    TEST_ASSERT_EQUAL_INT(BLE_CODE_REFUSE, ble_code_request(&w, &p, &a, false, 1, 4, 30));
    TEST_ASSERT_FALSE(p.active);
    TEST_ASSERT_TRUE(ble_window_blocked(&w, 40));
}

static void test_passkey_cleared_by_owner_only_and_expires(void)
{
    ble_passkey_t p = {};
    ble_passkey_start(&p, 1, 42, 0);
    TEST_ASSERT_FALSE(ble_passkey_clear(&p, 2));
    TEST_ASSERT_TRUE(p.active);
    TEST_ASSERT_FALSE(ble_passkey_expired(&p, BLE_PASSKEY_TIMEOUT_MS - 1));
    TEST_ASSERT_TRUE(ble_passkey_expired(&p, BLE_PASSKEY_TIMEOUT_MS));
    TEST_ASSERT_TRUE(ble_passkey_clear(&p, 1));
    TEST_ASSERT_FALSE(p.active);
    TEST_ASSERT_EQUAL_UINT32(0, p.code);
}

/* ── Liens non appairés ──────────────────────────────────────────── */

static void test_unpaired_link_is_dropped(void)
{
    ble_links_t l = {};
    ble_passkey_t p = {};
    TEST_ASSERT_TRUE(ble_link_add(&l, 3, 1000));
    TEST_ASSERT_FALSE(ble_link_unpaired_expired(ble_link_find(&l, 3), &p, 30999, 30000));
    TEST_ASSERT_TRUE(ble_link_unpaired_expired(ble_link_find(&l, 3), &p, 31000, 30000));
}

static void test_secured_or_pairing_link_is_kept(void)
{
    ble_links_t l = {};
    ble_passkey_t p = {};
    ble_link_add(&l, 3, 0);
    ble_passkey_start(&p, 3, 42, 20000);
    TEST_ASSERT_FALSE(ble_link_unpaired_expired(ble_link_find(&l, 3), &p, 40000, 30000));
    ble_passkey_clear(&p, 3);
    ble_link_find(&l, 3)->secured = true;
    TEST_ASSERT_FALSE(ble_link_unpaired_expired(ble_link_find(&l, 3), &p, 100000, 30000));
}

static void test_link_table_full_and_removal(void)
{
    ble_links_t l = {};
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) TEST_ASSERT_TRUE(ble_link_add(&l, i, 0));
    TEST_ASSERT_FALSE(ble_link_add(&l, 99, 0));
    ble_link_remove(&l, 0);
    TEST_ASSERT_NULL(ble_link_find(&l, 0));
    TEST_ASSERT_TRUE(ble_link_add(&l, 99, 0));
}

/* ── Débit des commutations ──────────────────────────────────────── */

static void test_switch_rate(void)
{
    ble_links_t l = {};
    ble_link_add(&l, 1, 0);
    ble_link_add(&l, 2, 0);
    ble_link_t *a = ble_link_find(&l, 1);
    TEST_ASSERT_TRUE(ble_switch_allowed(a, true, 100, 1000));
    TEST_ASSERT_FALSE(ble_switch_allowed(a, true, 1099, 1000));
    TEST_ASSERT_TRUE(ble_switch_allowed(ble_link_find(&l, 2), true, 1099, 1000)); /* par lien */
    TEST_ASSERT_TRUE(ble_switch_allowed(a, true, 1100, 1000));
}

static void test_switch_off_always_passes_unknown_link_cannot_close(void)
{
    ble_links_t l = {};
    ble_link_add(&l, 1, 0);
    ble_link_t *a = ble_link_find(&l, 1);
    TEST_ASSERT_TRUE(ble_switch_allowed(a, true, 0, 1000));
    TEST_ASSERT_TRUE(ble_switch_allowed(a, false, 1, 1000));
    TEST_ASSERT_TRUE(ble_switch_allowed(0, false, 1, 1000));
    TEST_ASSERT_FALSE(ble_switch_allowed(0, true, 1, 1000));
}

/* ── Caractéristique 0x0031 et liaisons ──────────────────────────── */

static void test_reset_actions_allowed(void)
{
    const bmu_cmd_type_t expected[] = { CMD_RESET, CMD_UNLOCK_ALL,
                                        CMD_CONFIRM_BOARD_REMOVED, CMD_RESET_STORE,
                                        CMD_CHARGE_FLEET };
    for (int a = 0; a < 5; a++) {
        bmu_cmd_type_t cmd = CMD_ACK_ERROR;
        TEST_ASSERT_TRUE(ble_reset_action((uint8_t)a, &cmd));
        TEST_ASSERT_EQUAL_INT(expected[a], cmd);
    }
}

static void test_reset_never_acknowledges(void)
{
    for (int a = 0; a < 256; a++) {
        bmu_cmd_type_t cmd = CMD_RESET;
        const bool ok = ble_reset_action((uint8_t)a, &cmd);
        TEST_ASSERT_EQUAL(a < 5, ok);
        TEST_ASSERT_NOT_EQUAL(CMD_ACK_ERROR, cmd);
        TEST_ASSERT_NOT_EQUAL(CMD_ACK_OVERLOAD, cmd);
    }
}

/* ── Lien chiffré (C1) ───────────────────────────────────────────── */

static void test_encryption_outcomes(void)
{
    TEST_ASSERT_EQUAL_INT(BLE_ENC_ACCEPT, ble_enc_action(0, true, true));
    TEST_ASSERT_EQUAL_INT(BLE_ENC_DROP, ble_enc_action(0, true, false)); /* sans code */
    TEST_ASSERT_EQUAL_INT(BLE_ENC_FAILED, ble_enc_action(13, false, false));
}

/* ── Filtre du stockage (C2) ─────────────────────────────────────── */

static ble_record_t good_key(void)
{
    ble_record_t r = {};
    r.kind = BLE_REC_KEY;
    r.authenticated = true;
    r.sc = true;
    r.key_size = 16;
    return r;
}

static void test_store_keys(void)
{
    ble_record_t r = good_key();
    TEST_ASSERT_EQUAL_INT(BLE_STORE_PASS, ble_store_verdict(&r));
    r.authenticated = false;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_REFUSE, ble_store_verdict(&r));
    r = good_key();
    r.sc = false;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_REFUSE, ble_store_verdict(&r));
    r = good_key();
    r.key_size = 15;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_REFUSE, ble_store_verdict(&r));
    r = good_key();
    r.addr_zero = true;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_REFUSE, ble_store_verdict(&r));
}

static void test_store_cccd_and_peer_address(void)
{
    const ble_record_kind_t kinds[] = { BLE_REC_CCCD, BLE_REC_PEER_ADDR };
    for (int k = 0; k < 2; k++) {
        ble_record_t r = {};
        r.kind = kinds[k];
        r.peer_bonded = true;
        TEST_ASSERT_EQUAL_INT(BLE_STORE_PASS, ble_store_verdict(&r));
        r.peer_bonded = false;
        TEST_ASSERT_EQUAL_INT(BLE_STORE_SKIP, ble_store_verdict(&r));
        r.peer_bonded = true;
        r.addr_zero = true;
        TEST_ASSERT_EQUAL_INT(BLE_STORE_SKIP, ble_store_verdict(&r));
    }
}

static void test_store_local_irk_and_unknown(void)
{
    ble_record_t r = {};
    r.kind = BLE_REC_LOCAL_IRK;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_PASS, ble_store_verdict(&r));
    r.kind = BLE_REC_OTHER;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_REFUSE, ble_store_verdict(&r));
}

/* ── Réappairage (C3) ────────────────────────────────────────────── */

static ble_repeat_request_t good_repeat(void)
{
    ble_repeat_request_t r = {};
    r.window_open = true;
    r.authenticated = true;
    r.sc = true;
    r.bonding = true;
    r.key_size = 16;
    return r;
}

static void test_repeat_pairing_accepted(void)
{
    const ble_repeat_request_t r = good_repeat();
    TEST_ASSERT_TRUE(ble_repeat_pairing_allowed(&r));
}

static void test_repeat_pairing_refused(void)
{
    ble_repeat_request_t r = good_repeat(); r.window_open = false;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
    r = good_repeat(); r.link_rejected = true;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
    r = good_repeat(); r.addr_zero = true;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
    r = good_repeat(); r.authenticated = false;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
    r = good_repeat(); r.sc = false;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
    r = good_repeat(); r.bonding = false;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
    r = good_repeat(); r.key_size = 7;
    TEST_ASSERT_FALSE(ble_repeat_pairing_allowed(&r));
}

/* ── Liaison mise de côté (M1) ───────────────────────────────────── */

static void test_aside_restored_after_failure(void)
{
    ble_aside_t a = {};
    ble_passkey_t p = {};
    TEST_ASSERT_TRUE(ble_aside_may_take(&a, &p, false, 1, 0));
    ble_aside_take(&a, 1);
    TEST_ASSERT_EQUAL_INT(BLE_ASIDE_RESTORE, ble_aside_settle(&a, 1, true, false, false));
    TEST_ASSERT_EQUAL_INT(BLE_ASIDE_NOT_MINE, ble_aside_settle(&a, 1, true, false, false));
}

static void test_aside_not_restored_over_new_bond_or_success(void)
{
    ble_aside_t a = {};
    ble_aside_take(&a, 1);
    TEST_ASSERT_EQUAL_INT(BLE_ASIDE_DISCARD, ble_aside_settle(&a, 1, true, true, false));
    ble_aside_take(&a, 1);
    TEST_ASSERT_EQUAL_INT(BLE_ASIDE_DISCARD, ble_aside_settle(&a, 1, false, false, false));
}

static void test_aside_two_links(void)
{
    ble_aside_t a = {};
    ble_passkey_t p = {};
    ble_aside_take(&a, 1);
    TEST_ASSERT_FALSE(ble_aside_may_take(&a, &p, false, 2, 0));
    TEST_ASSERT_EQUAL_INT(BLE_ASIDE_NOT_MINE, ble_aside_settle(&a, 2, true, false, false));
    TEST_ASSERT_TRUE(a.active);

    a = ble_aside_t{};
    ble_passkey_start(&p, 2, 42, 0);
    TEST_ASSERT_FALSE(ble_aside_may_take(&a, &p, false, 1, 100)); /* code ailleurs */
    TEST_ASSERT_TRUE(ble_aside_may_take(&a, &p, false, 2, 100));
    TEST_ASSERT_TRUE(ble_aside_may_take(&a, &p, false, 1, BLE_PASSKEY_TIMEOUT_MS));
}

/* La procédure du détenteur a disparu sans événement : la demande d'un autre
 * lien le coupe, fenêtre ouverte seulement. */
static void test_aside_silent_holder_is_dropped(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_aside_t a = {};
    ble_window_open(&w, 0, 60000);
    ble_aside_take(&a, 1);
    TEST_ASSERT_EQUAL_INT(BLE_CODE_REFUSE_DROP_HOLDER,
                          ble_code_request(&w, &p, &a, false, 2, 42, 100));
    TEST_ASSERT_FALSE(p.active);
    TEST_ASSERT_EQUAL_INT(BLE_CODE_ACCEPT, ble_code_request(&w, &p, &a, false, 1, 42, 100));
    TEST_ASSERT_EQUAL_INT(BLE_CODE_REFUSE, ble_code_request(&w, &p, &a, false, 2, 43, 60000));
}

/* Table pleine : la place libérée ne doit pas être prise par un autre. */
static void test_aside_slot_not_given_away(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_aside_t a = {};
    ble_window_open(&w, 0, 60000);
    ble_aside_take(&a, 1);
    TEST_ASSERT_NOT_EQUAL(BLE_CODE_ACCEPT, ble_code_request(&w, &p, &a, false, 2, 42, 0));
    a.active = false;
    TEST_ASSERT_EQUAL_INT(BLE_CODE_ACCEPT, ble_code_request(&w, &p, &a, false, 2, 42, 0));
}

/* ── Oubli concurrent (B1) ───────────────────────────────────────── */

static void test_forget_wins(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_aside_t a = {};
    ble_window_open(&w, 0, 60000);
    TEST_ASSERT_EQUAL_INT(BLE_CODE_REFUSE, ble_code_request(&w, &p, &a, true, 1, 42, 0));
    TEST_ASSERT_FALSE(ble_aside_may_take(&a, &p, true, 1, 0));
    ble_aside_take(&a, 1);
    TEST_ASSERT_EQUAL_INT(BLE_ASIDE_DISCARD, ble_aside_settle(&a, 1, true, false, true));

    ble_record_t r = good_key();
    r.forgetting = true;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_REFUSE, ble_store_verdict(&r));
    r = ble_record_t{};
    r.kind = BLE_REC_CCCD;
    r.peer_bonded = true;
    r.forgetting = true;
    TEST_ASSERT_EQUAL_INT(BLE_STORE_SKIP, ble_store_verdict(&r));
    TEST_ASSERT_EQUAL_INT(BLE_DELETE_PASS,
                          ble_delete_verdict(BLE_REC_CCCD, false, true, true));
}

static void test_links_empty(void)
{
    ble_links_t l = {};
    TEST_ASSERT_TRUE(ble_links_empty(&l));
    ble_link_add(&l, 1, 0);
    TEST_ASSERT_FALSE(ble_links_empty(&l));
}

/* ── Lien sans code (B2) et désabonnement (B5) ───────────────────── */

static void test_rejected_link_freezes_cccd_and_address(void)
{
    ble_links_t l = {};
    ble_link_add(&l, 1, 0);
    TEST_ASSERT_FALSE(ble_any_rejected(&l));
    ble_link_find(&l, 1)->rejected = true;
    TEST_ASSERT_TRUE(ble_any_rejected(&l));

    const ble_record_kind_t kinds[] = { BLE_REC_CCCD, BLE_REC_PEER_ADDR };
    for (int k = 0; k < 2; k++) {
        ble_record_t r = {};
        r.kind = kinds[k];
        r.peer_bonded = true;
        r.link_rejected = true;
        TEST_ASSERT_EQUAL_INT(BLE_STORE_SKIP, ble_store_verdict(&r));
    }
    TEST_ASSERT_EQUAL_INT(BLE_DELETE_IGNORE,
                          ble_delete_verdict(BLE_REC_CCCD, true, true, false));
    TEST_ASSERT_EQUAL_INT(BLE_DELETE_PASS,
                          ble_delete_verdict(BLE_REC_CCCD, true, false, false));
    TEST_ASSERT_EQUAL_INT(BLE_DELETE_PASS,
                          ble_delete_verdict(BLE_REC_KEY, false, true, false));
}

/* Une suppression en boucle doit toujours finir par « absent ». */
static void test_delete_loops_terminate(void)
{
    TEST_ASSERT_EQUAL_INT(BLE_DELETE_ABSENT,
                          ble_delete_verdict(BLE_REC_CCCD, false, true, false));
    TEST_ASSERT_EQUAL_INT(BLE_DELETE_ABSENT,
                          ble_delete_verdict(BLE_REC_PEER_ADDR, false, true, false));
    TEST_ASSERT_FALSE(ble_delete_absent_is_ok(true, false));
    TEST_ASSERT_TRUE(ble_delete_absent_is_ok(true, true));
    TEST_ASSERT_FALSE(ble_delete_absent_is_ok(false, true));
}

/* ── Échecs de code (C7) ─────────────────────────────────────────── */

static void test_two_failures_keep_window_open(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_window_open(&w, 0, 60000);
    for (int i = 0; i < 2; i++) {
        ble_passkey_start(&p, 1, 42, 100);
        TEST_ASSERT_TRUE(ble_pairing_failed(&w, &p, 1, 200));
        TEST_ASSERT_FALSE(ble_pairing_failed(&w, &p, 1, 200)); /* compté une fois */
    }
    TEST_ASSERT_EQUAL_UINT8(2, w.failures);
    TEST_ASSERT_TRUE(ble_window_is_open(&w, 300));
    TEST_ASSERT_FALSE(ble_window_blocked(&w, 300));
}

static void test_third_failure_closes_window(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_window_open(&w, 0, 60000);
    for (int i = 0; i < 3; i++) {
        ble_passkey_start(&p, 1, 42, 100);
        TEST_ASSERT_TRUE(ble_pairing_failed(&w, &p, 1, 200));
    }
    TEST_ASSERT_FALSE(ble_window_is_open(&w, 300));
    TEST_ASSERT_TRUE(ble_window_blocked(&w, 300));
    TEST_ASSERT_FALSE(ble_window_blocked(&w, 200 + BLE_PAIRING_BLOCKED_MS));
    ble_window_open(&w, 400, 60000);
    TEST_ASSERT_EQUAL_UINT8(0, w.failures);
    TEST_ASSERT_FALSE(ble_window_blocked(&w, 500));
}

static void test_other_link_failure_not_counted(void)
{
    ble_pairing_window_t w = {};
    ble_passkey_t p = {};
    ble_window_open(&w, 0, 60000);
    ble_passkey_start(&p, 1, 42, 100);
    TEST_ASSERT_FALSE(ble_pairing_failed(&w, &p, 2, 200));
    TEST_ASSERT_EQUAL_UINT8(0, w.failures);
    TEST_ASSERT_TRUE(p.active);
}

/* ── Délai des liens non appairés (C4) ───────────────────────────── */

static void test_unpaired_timeout_shortened_for_paired_device(void)
{
    ble_links_t l = {};
    ble_link_add(&l, 1, 0);
    ble_link_add(&l, 2, 0);
    ble_link_t *stranger = ble_link_find(&l, 1);
    TEST_ASSERT_EQUAL_INT64(30000, ble_unpaired_timeout_ms(&l, stranger, false, 30000, 5000));
    ble_link_find(&l, 2)->bonded = true;
    TEST_ASSERT_EQUAL_INT64(5000, ble_unpaired_timeout_ms(&l, stranger, false, 30000, 5000));
    TEST_ASSERT_EQUAL_INT64(30000, ble_unpaired_timeout_ms(&l, stranger, true, 30000, 5000));
    TEST_ASSERT_EQUAL_INT64(30000, ble_unpaired_timeout_ms(&l, ble_link_find(&l, 2), false,
                                                           30000, 5000));
}

/* ── Intervalle R_int (C9) ───────────────────────────────────────── */

static void test_interval_gate(void)
{
    ble_interval_t g = {};
    TEST_ASSERT_TRUE(ble_interval_elapsed(&g, 0, 10000));
    ble_interval_mark(&g, 0);
    TEST_ASSERT_FALSE(ble_interval_elapsed(&g, 9999, 10000));
    TEST_ASSERT_TRUE(ble_interval_elapsed(&g, 10000, 10000));
}

/* ── Résultat d'une commande à l'écran (C11) ─────────────────────── */

static void test_request_steps(void)
{
    TEST_ASSERT_EQUAL_INT(UI_REQ_SHOW_RESULT, ui_request_step(true, false, 10, false));
    TEST_ASSERT_EQUAL_INT(UI_REQ_WAIT, ui_request_step(false, false, 999, false));
    TEST_ASSERT_EQUAL_INT(UI_REQ_SHOW_TIMEOUT, ui_request_step(false, false, 1000, false));
    TEST_ASSERT_EQUAL_INT(UI_REQ_SHOW_PENDING, ui_request_step(false, true, 1000, false));
    TEST_ASSERT_EQUAL_INT(UI_REQ_WAIT, ui_request_step(false, true, 2000, true));
    TEST_ASSERT_EQUAL_INT(UI_REQ_DROP, ui_request_step(false, true, 60000, true));
}

/* ── Écran : voie ────────────────────────────────────────────────── */

static ui_channel_t healthy(void)
{
    ui_channel_t c = {};
    c.state = BMU_STATE_CONNECTED;
    c.store_ok = true;
    c.v_in_range = true;
    c.i_in_range = true;
    return c;
}

static void test_connected_offers_nothing(void)
{
    ui_channel_t c = healthy();
    const ui_channel_view_t v = ui_channel_view(&c);
    TEST_ASSERT_EQUAL_STRING("CONNECTEE", v.etat);
    TEST_ASSERT_EQUAL_INT(UI_ACTION_NONE, v.action);
}

static void test_error_offers_ack_only(void)
{
    ui_channel_t c = healthy();
    c.state = BMU_STATE_ERROR;
    c.error_latched = true;
    c.locked = true;
    ui_channel_view_t v = ui_channel_view(&c);
    TEST_ASSERT_EQUAL_INT(UI_ACTION_ACK, v.action);
    bmu_cmd_type_t cmd = CMD_RESET;
    TEST_ASSERT_TRUE(ui_action_command(v.action, &cmd));
    TEST_ASSERT_EQUAL_INT(CMD_ACK_ERROR, cmd);
    c.v_in_range = false;
    TEST_ASSERT_EQUAL_STRING("Tension hors plage", ui_channel_view(&c).cause);
}

static void test_locked_offers_unlock(void)
{
    ui_channel_t c = healthy();
    c.state = BMU_STATE_LOCKED;
    c.locked = true;
    const ui_channel_view_t v = ui_channel_view(&c);
    TEST_ASSERT_EQUAL_INT(UI_ACTION_UNLOCK, v.action);
    TEST_ASSERT_EQUAL_STRING("Deverrouiller", ui_action_label(v.action));
    bmu_cmd_type_t cmd = CMD_ACK_ERROR;
    TEST_ASSERT_TRUE(ui_action_command(v.action, &cmd));
    TEST_ASSERT_EQUAL_INT(CMD_RESET, cmd);
}

static void test_blocked_channel_can_be_reintegrated(void)
{
    ui_channel_t c = healthy();
    c.state = BMU_STATE_DISCONNECTED;
    c.close_blocked = true;
    TEST_ASSERT_EQUAL_INT(UI_ACTION_REINTEGRATE, ui_channel_view(&c).action);
    bmu_cmd_type_t cmd = CMD_ACK_ERROR;
    TEST_ASSERT_FALSE(ui_action_command(UI_ACTION_NONE, &cmd));
}

static void test_open_states_are_named_without_action(void)
{
    ui_channel_t c = healthy();
    c.state = BMU_STATE_DISCONNECTED;
    TEST_ASSERT_EQUAL_STRING("En attente du groupe", ui_channel_view(&c).cause);
    c.operator_off = true;
    TEST_ASSERT_EQUAL_STRING("ARRET", ui_channel_view(&c).etat);
    TEST_ASSERT_EQUAL_INT(UI_ACTION_NONE, ui_channel_view(&c).action);
    c.operator_off = false;
    c.on_pending = true;
    TEST_ASSERT_EQUAL_STRING("ATTENTE", ui_channel_view(&c).etat);
}

static void test_unconfirmed_opening_overrides_cause(void)
{
    ui_channel_t c = healthy();
    c.error_latched = true;
    c.off_unconfirmed = true;
    const ui_channel_view_t v = ui_channel_view(&c);
    TEST_ASSERT_EQUAL_STRING("Ouverture non confirmee", v.cause);
    TEST_ASSERT_EQUAL_INT(UI_ACTION_ACK, v.action);
}

/* ── Écran : parc ────────────────────────────────────────────────── */

static void test_banner_empty_when_healthy(void)
{
    ui_fleet_t f = {};
    f.store_ok = true;
    char buf[256];
    TEST_ASSERT_FALSE(ui_banner_text(&f, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("", buf);
}

static void test_banner_names_each_state(void)
{
    ui_fleet_t f = {};
    f.fleet_overload = true;
    f.store_ok = false;
    f.lost_boards = 1u << 1;
    f.pairing = true;
    f.pairing_blocked = true;
    f.pairing_refused_other = true;
    char buf[256];
    TEST_ASSERT_TRUE(ui_banner_text(&f, buf, sizeof(buf)));
    TEST_ASSERT_NOT_NULL(strstr(buf, "SURCHARGE PARC"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "VERROUS PERDUS"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "CARTE 2 PERDUE"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "APPAIRAGE EN COURS"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "APPAIRAGE FERME"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "Autre demande"));

    char small[8];
    TEST_ASSERT_TRUE(ui_banner_text(&f, small, sizeof(small)));
    TEST_ASSERT_EQUAL_UINT(7, strlen(small));
}

static void test_board_pending_removal(void)
{
    TEST_ASSERT_TRUE(ui_board_pending_removal(false, 0x1));
    TEST_ASSERT_FALSE(ui_board_pending_removal(true, 0x1));  /* TCA présent */
    TEST_ASSERT_FALSE(ui_board_pending_removal(false, 0x0)); /* déjà confirmée */
}

/* ── Nom annoncé, unique par boîtier ─────────────────────────────── */
static const uint8_t MAC_A[6] = {0x34, 0x85, 0x18, 0x00, 0xD4, 0xE2};
static const uint8_t MAC_B[6] = {0x34, 0x85, 0x18, 0x00, 0x0A, 0x0B};

void test_name_ends_with_the_chip_suffix(void)
{
    char a[BLE_NAME_SIZE], b[BLE_NAME_SIZE];
    ble_adv_name(a, sizeof(a), "k-led1", MAC_A, BLE_NAME_MAX);
    ble_adv_name(b, sizeof(b), "k-led1", MAC_B, BLE_NAME_MAX);
    TEST_ASSERT_EQUAL_STRING("KXKM-BMU-k-led1-D4E2", a);
    TEST_ASSERT_EQUAL_STRING("KXKM-BMU-k-led1-0A0B", b);
}
void test_long_name_is_cut_and_keeps_the_suffix(void)
{
    char a[BLE_NAME_SIZE];
    ble_adv_name(a, sizeof(a), "abcdefghijklmnopqrstuvwxyz012345", MAC_A, BLE_NAME_MAX);
    TEST_ASSERT_EQUAL_STRING("KXKM-BMU-abcdefghijkl-D4E2", a);
    TEST_ASSERT_EQUAL(BLE_NAME_MAX, strlen(a));
    /* drapeaux (3) + en-tête du nom (2) dans 31 octets */
    TEST_ASSERT_LESS_OR_EQUAL(31 - 3 - 2, strlen(a));
}
void test_cut_name_has_no_doubled_dash(void)
{
    char a[BLE_NAME_SIZE];
    ble_adv_name(a, sizeof(a), "abcdefghijk-mn", MAC_A, BLE_NAME_MAX);
    TEST_ASSERT_EQUAL_STRING("KXKM-BMU-abcdefghijk-D4E2", a);
    ble_adv_name(a, sizeof(a), "", MAC_A, BLE_NAME_MAX);
    TEST_ASSERT_EQUAL_STRING("KXKM-BMU-D4E2", a);
}
void test_short_slot_still_carries_the_suffix(void)
{
    char a[BLE_NAME_SIZE];
    ble_adv_name(a, sizeof(a), "k-led1", MAC_A, 6);
    TEST_ASSERT_EQUAL_STRING("K-D4E2", a);
}

/* ── Marque « valeur changée » d'un abonnement ─────────────────────── */
void test_change_mark_alone_is_not_stored(void)
{
    TEST_ASSERT_TRUE(ble_cccd_write_is_change_mark(true, 1, false, 1, true, false));
}
void test_other_cccd_writes_are_stored(void)
{
    TEST_ASSERT_FALSE(ble_cccd_write_is_change_mark(false, 0, false, 1, true, false)); /* nouvelle */
    TEST_ASSERT_FALSE(ble_cccd_write_is_change_mark(true, 1, false, 2, true, false));  /* drapeaux */
    TEST_ASSERT_FALSE(ble_cccd_write_is_change_mark(true, 1, true, 1, false, false));  /* effacée */
    TEST_ASSERT_FALSE(ble_cccd_write_is_change_mark(true, 2, false, 2, true, true));   /* Service Changed */
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_window_closed_by_default);
    RUN_TEST(test_window_opens_then_expires);
    RUN_TEST(test_window_close);
    RUN_TEST(test_passkey_range);
    RUN_TEST(test_passkey_one_at_a_time);
    RUN_TEST(test_replaced_code_counts_a_failure);
    RUN_TEST(test_aside_restored_after_failure);
    RUN_TEST(test_aside_not_restored_over_new_bond_or_success);
    RUN_TEST(test_aside_two_links);
    RUN_TEST(test_aside_silent_holder_is_dropped);
    RUN_TEST(test_aside_slot_not_given_away);
    RUN_TEST(test_forget_wins);
    RUN_TEST(test_links_empty);
    RUN_TEST(test_rejected_link_freezes_cccd_and_address);
    RUN_TEST(test_delete_loops_terminate);
    RUN_TEST(test_passkey_cleared_by_owner_only_and_expires);
    RUN_TEST(test_unpaired_link_is_dropped);
    RUN_TEST(test_secured_or_pairing_link_is_kept);
    RUN_TEST(test_link_table_full_and_removal);
    RUN_TEST(test_switch_rate);
    RUN_TEST(test_switch_off_always_passes_unknown_link_cannot_close);
    RUN_TEST(test_reset_actions_allowed);
    RUN_TEST(test_reset_never_acknowledges);
    RUN_TEST(test_passkey_rejection_boundary);
    RUN_TEST(test_encryption_outcomes);
    RUN_TEST(test_store_keys);
    RUN_TEST(test_store_cccd_and_peer_address);
    RUN_TEST(test_store_local_irk_and_unknown);
    RUN_TEST(test_repeat_pairing_accepted);
    RUN_TEST(test_repeat_pairing_refused);
    RUN_TEST(test_two_failures_keep_window_open);
    RUN_TEST(test_third_failure_closes_window);
    RUN_TEST(test_other_link_failure_not_counted);
    RUN_TEST(test_unpaired_timeout_shortened_for_paired_device);
    RUN_TEST(test_interval_gate);
    RUN_TEST(test_request_steps);
    RUN_TEST(test_connected_offers_nothing);
    RUN_TEST(test_error_offers_ack_only);
    RUN_TEST(test_locked_offers_unlock);
    RUN_TEST(test_blocked_channel_can_be_reintegrated);
    RUN_TEST(test_open_states_are_named_without_action);
    RUN_TEST(test_unconfirmed_opening_overrides_cause);
    RUN_TEST(test_banner_empty_when_healthy);
    RUN_TEST(test_banner_names_each_state);
    RUN_TEST(test_board_pending_removal);
    RUN_TEST(test_name_ends_with_the_chip_suffix);
    RUN_TEST(test_long_name_is_cut_and_keeps_the_suffix);
    RUN_TEST(test_cut_name_has_no_doubled_dash);
    RUN_TEST(test_short_slot_still_carries_the_suffix);
    RUN_TEST(test_change_mark_alone_is_not_stored);
    RUN_TEST(test_other_cccd_writes_are_stored);
    return UNITY_END();
}
