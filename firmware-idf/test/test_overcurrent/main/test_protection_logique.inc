/*
 * Lot 1b : logique de protection. Mêmes puces simulées et mêmes sources de
 * production que le reste de la suite ; inclus par test_overcurrent.cpp.
 */

/* Les attentes internes à un cycle ne relancent pas « l'autre tâche ». */
static void fleet_convert(void)
{
    if (fleet_load_a == 0.0) return;
    int n = 0;
    for (int i = 0; i < NB_CHIP; i++) n += mosfet_on(i);
    for (int i = 0; i < NB_CHIP; i++) chip[i].current_a = mosfet_on(i) ? fleet_load_a / n : 0.0;
}
static void tick(void)
{
    fleet_convert();
    void (*const hook)(TickType_t) = delay_hook;
    delay_hook = NULL;
    bmu_protection_run_cycle(&prot);
    delay_hook = hook;
}
static void ticks(int n) { for (int k = 0; k < n; k++) tick(); }

/* Voie 0 seule sur le bus : les autres n'ont pas de batterie. */
static void alone(void)
{
    for (int i = 1; i < NB_BAT; i++) chip[i].bus_v = 0.0;
}

/* Voies 0 et 1 sur le bus : une voie seule au-delà du seuil réversible serait
 * une surcharge de tout le parc connecté. */
static void pair(void)
{
    chip[2].bus_v = chip[3].bus_v = 0.0;
}

static void boot_connected(void)
{
    boot();
    ticks(2);
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "voie 0 non connectée au départ");
}

static void expect_channel(int idx, bmu_battery_state_t state, bool on)
{
    TEST_ASSERT_EQUAL(state, bmu_protection_get_state(&prot, idx));
    TEST_ASSERT_EQUAL(on, mosfet_on(idx));
}

/* ── 1. Fermetures au démarrage ───────────────────────────────────── */
void test_l1_first_cycles_never_close_29_and_25_together(void)
{
    chip[0].bus_v = 29.0;
    chip[1].bus_v = 25.0;
    chip[2].bus_v = chip[3].bus_v = 0.0;
    boot();
    for (int k = 0; k < 6; k++) {
        tick();
        TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0) && mosfet_on(1), "29 V et 25 V en parallèle");
    }
    TEST_ASSERT_TRUE(mosfet_on(0));
}

void test_l1_close_voltages_connect_together(void)
{
    chip[0].bus_v = 27.0;
    chip[1].bus_v = 27.3;
    chip[2].bus_v = chip[3].bus_v = 0.0;
    boot();
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

/* ── 2. Plus haute que le bus ─────────────────────────────────────── */
void test_l2_battery_above_the_bus_is_refused(void)
{
    alone();
    boot_connected();
    chip[1].bus_v = 28.5;
    later();
    ticks(5);
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_FALSE(mosfet_on(1));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 1, true));
    TEST_ASSERT_FALSE(mosfet_on(1));
}

/* ── 3. ERROR verrouillant ────────────────────────────────────────── */
void test_l3_error_stays_latched_until_acknowledged(void)
{
    alone();
    boot_connected();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);

    later();
    TEST_ASSERT_NOT_EQUAL_MESSAGE(ESP_OK, bmu_protection_ack_error(&prot, 0),
                                  "acquittement accepté avec la cause présente");
    chip[0].current_a = 0.0;
    ticks(5);
    expect_channel(0, BMU_STATE_ERROR, false);

    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_ack_error(&prot, 0));
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* La remise à zéro (seule commande BLE) ne lève jamais un ERROR. */
void test_l3_reset_never_acknowledges_an_error(void)
{
    alone();
    boot_connected();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    chip[0].current_a = 0.0;
    later();
    tick();
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, bmu_protection_reset_switch_count(&prot, 0));
    ticks(3);
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* ── 4. Persistance ───────────────────────────────────────────────── */
static void reboot(void)
{
    later();
    boot();
    ticks(3);
}

void test_l4_error_survives_a_reboot(void)
{
    alone();
    boot_connected();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    chip[0].current_a = 0.0;
    reboot();
    expect_channel(0, BMU_STATE_ERROR, false);
}

void test_l4_lock_survives_a_reboot_and_can_be_lifted(void)
{
    alone();
    boot_connected();
    prot.nb_switch[0] = BMU_NB_SWITCH_MAX + 1;
    tick();
    expect_channel(0, BMU_STATE_LOCKED, false);
    reboot();
    expect_channel(0, BMU_STATE_LOCKED, false);
    TEST_ASSERT_EQUAL(BMU_NB_SWITCH_MAX + 1, prot.nb_switch[0]);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_reset_switch_count(&prot, 0));
    tick(); /* écriture en fin de cycle */
    reboot();
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

void test_l4_operator_off_survives_a_reboot(void)
{
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    tick(); /* écriture en fin de cycle */
    reboot();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
}

void test_l4_unreadable_store_closes_nothing(void)
{
    nvs_unreadable = true;
    boot();
    later();
    ticks(8);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(mosfet_on(i));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Deux voies tombent en ERROR dans le même cycle (parc non surchargé) : les
 * deux ouvertes avant la première et unique écriture. */
static bool write_seen_closed;
static void watch_write(void)
{
    if (mosfet_on(0) || mosfet_on(1)) write_seen_closed = true;
}

void test_l4_store_is_written_once_after_every_opening(void)
{
    boot();
    ticks(NB_BAT + 1);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
    write_seen_closed = false;
    nvs_write_hook = watch_write;
    const int before = nvs_writes;
    chip[0].current_a = ERROR_A + 0.1;
    chip[1].current_a = -ERROR_A - 0.1;
    tick();
    TEST_ASSERT_EQUAL_MESSAGE(before + 1, nvs_writes, "une écriture par cycle");
    TEST_ASSERT_FALSE_MESSAGE(write_seen_closed, "écriture entre deux coupures");
    for (int i = 0; i < 2; i++) expect_channel(i, BMU_STATE_ERROR, false);
}

void test_l4_failed_store_write_is_retried(void)
{
    alone();
    boot_connected();
    nvs_write_fails = true;
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    nvs_write_fails = false;
    chip[0].current_a = 0.0;
    later(); /* nouveaux essais espacés */
    tick();
    reboot();
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* ── 5. Compteur de reconnexions ──────────────────────────────────── */
static void cut_then_wait(void)
{
    chip[0].bus_v = 23.0;
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    chip[0].bus_v = 27.0;
    later();
    ticks(2);
}

void test_l5_fifth_closure_is_allowed_then_locked(void)
{
    alone();
    boot_connected(); /* fermeture 1 */
    for (int k = 2; k <= BMU_NB_SWITCH_MAX; k++) {
        cut_then_wait();
        expect_channel(0, BMU_STATE_CONNECTED, true);
    }
    TEST_ASSERT_EQUAL(BMU_NB_SWITCH_MAX, prot.nb_switch[0]);
    /* la sixième n'a pas lieu, même un seul cycle */
    chip[0].bus_v = 23.0;
    tick();
    chip[0].bus_v = 27.0;
    later();
    tick();
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "sixième fermeture");
    expect_channel(0, BMU_STATE_LOCKED, false);
    later();
    ticks(3);
    expect_channel(0, BMU_STATE_LOCKED, false);
}

void test_l5_repeated_manual_on_does_not_lock(void)
{
    alone();
    boot_connected();
    for (int k = 0; k < 3 * BMU_NB_SWITCH_MAX; k++) {
        TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
        tick();
    }
    TEST_ASSERT_EQUAL(1, prot.nb_switch[0]);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

/* ── 6. Bornes de tension, sans passer par le filtre de saut ──────── */
static const double VBUS_LSB_V = 3.125e-3;
static const double MIN_V = BMU_MIN_VOLTAGE_MV / 1000.0;
static const double MAX_V = BMU_MAX_VOLTAGE_MV / 1000.0;
static const double RETURN_V = BMU_RETURN_VOLTAGE_MV / 1000.0;

static void expect_bound(double volts, bmu_battery_state_t state, bool on)
{
    setUp();
    alone();
    boot_connected();
    chip[0].bus_v = volts;
    tick();
    expect_channel(0, state, on);
}

void test_l6_voltage_bounds(void)
{
    /* Un LSB de VBUS (3,125 mV) de part et d'autre : le capteur ne rend pas
     * le millivolt. Le millivolt est vérifié par test_c_closing_bounds. */
    expect_bound(MIN_V - VBUS_LSB_V, BMU_STATE_DISCONNECTED, false);
    expect_bound(MIN_V, BMU_STATE_CONNECTED, true);
    expect_bound(MAX_V, BMU_STATE_CONNECTED, true);
    /* Au-dessus du profil : coupée, ERROR seulement au-delà de 30 000 mV ou si
     * la surtension persiste (test_decisions.inc) */
    expect_bound(MAX_V + VBUS_LSB_V, BMU_STATE_DISCONNECTED, false);
    expect_bound(BMU_ABS_MAX_VOLTAGE_MV / 1000.0 + VBUS_LSB_V, BMU_STATE_ERROR, false);
    /* revenue à 27 V : la surtension reste verrouillée */
    chip[0].bus_v = 27.0;
    later();
    ticks(3);
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* ── 7. Capteur muet, vraies fonctions de santé ───────────────────── */
void test_l7_mute_sensor_is_cut_and_needs_good_health_to_return(void)
{
    alone();
    boot_connected();
    chip[0].read_errors = 1000;
    chip[0].read_error = ESP_FAIL;
    ticks(3);
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "trois lectures ratées restent tolérées");
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    chip[0].read_errors = 0;
    later();
    ticks(3); /* santé 35, sous le seuil de reconnexion */
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "capteur pas encore sain");
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    ticks(8);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

/* ── 8. Arrêt opérateur et ON manuel ──────────────────────────────── */
void test_l8_operator_off_is_never_reclosed(void)
{
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    later();
    ticks(5);
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    /* bus ouvert : la voie se ferme au cycle, pas dans l'appel */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_web_switch(&prot, 0, true));
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
}

static void expect_on_refused(void)
{
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Voie 0 ouverte par l'opérateur, voie 1 sur le bus. */
static void boot_with_channel0_off(void)
{
    setUp();
    chip[2].bus_v = chip[3].bus_v = 0.0;
    boot();
    ticks(3);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    later();
    ticks(1);
    TEST_ASSERT_TRUE(mosfet_on(1));
}

void test_l8_manual_on_follows_the_closing_conditions(void)
{
    setUp();
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    later();
    chip[0].bus_v = 23.0; tick(); expect_on_refused();      /* hors plage */
    boot_with_channel0_off();
    chip[0].bus_v = 25.5; tick(); expect_on_refused();      /* écart trop grand */
    boot_with_channel0_off();
    ina[3].ready = false; tick(); expect_on_refused();      /* topologie */
    boot_with_channel0_off();
    prot.nb_switch[0] = BMU_NB_SWITCH_MAX + 1;              /* LOCKED */
    tick(); expect_on_refused();
    boot_with_channel0_off();
    chip[0].bus_v = 30.1; tick();                           /* ERROR */
    TEST_ASSERT_EQUAL(BMU_STATE_ERROR, bmu_protection_get_state(&prot, 0));
    chip[0].bus_v = 27.0; tick(); expect_on_refused();
    boot_with_channel0_off();
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* Le délai court depuis la coupure, pas depuis la dernière fermeture. */
void test_l8_delay_runs_from_the_cut(void)
{
    alone();
    boot_connected();
    later();
    chip[0].bus_v = 23.0;
    tick();
    chip[0].bus_v = 27.0;
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "refermée sans délai après la coupure");
    expect_on_refused();
    later();
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* ── 9. Ordre ON non confirmé ─────────────────────────────────────── */
static void expect_unconfirmed_on(void)
{
    ticks(1);
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_EQUAL(0, prot.nb_switch[0]);
}

void test_l9_lost_on_write_leaves_the_channel_cut(void)
{
    alone();
    boot();
    expander.lost_writes = 1;
    expect_unconfirmed_on();
}

void test_l9_unacknowledged_on_write_is_forced_off(void)
{
    alone();
    boot();
    expander.late_errors = 1;
    expect_unconfirmed_on();
    later();
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

void test_l9_unconfirmed_manual_on_is_forced_off(void)
{
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    later();
    tick();
    expander.late_errors = 1;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    later();
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "l'arrêt opérateur doit rester posé");
}

/* ── A. Un seul décideur : les commandes passent par la file ──────── */
static QueueHandle_t q_cmd, q_disp;
static void wire_queues(void)
{
    q_cmd = xQueueCreate(8, sizeof(bmu_cmd_t));
    q_disp = xQueueCreate(1, sizeof(bmu_snapshot_t));
    bmu_protection_queues_t q = {};
    q.q_cmd = q_cmd;
    q.q_display = q_disp;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_set_queues(&prot, &q));
}

void test_la_commands_are_executed_by_the_protection(void)
{
    alone();
    boot_connected();
    wire_queues();
    uint32_t ticket = 0;
    esp_err_t result = ESP_FAIL;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, false, &ticket));
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "commutation depuis la tâche appelante");
    TEST_ASSERT_FALSE(bmu_protection_get_result(&prot, ticket, &result));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_OK, result);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, true, &ticket));
    tick(); /* délai non écoulé : refus lisible */
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, result);
}

/* ── C. Aucune voie n'échappe à la surveillance ───────────────────── */
void test_lc_held_channel_is_still_evaluated(void)
{
    alone();
    boot_connected();
    bmu_protection_set_channel_hold(&prot, 0, true);
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);
}

void test_lc_invalid_topology_is_still_evaluated(void)
{
    boot();
    ina[3].ready = false;
    chip[0].bus_v = 31.0;
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);
}

void test_lc_locked_channel_is_still_measured(void)
{
    alone();
    boot_connected();
    prot.nb_switch[0] = BMU_NB_SWITCH_MAX + 1;
    tick();
    chip[0].bus_v = 26.0;
    tick();
    TEST_ASSERT_FLOAT_WITHIN(10.0f, 26000.0f, bmu_protection_get_voltage(&prot, 0));
}

/* ── J. Ouverture non confirmée publiée ───────────────────────────── */
void test_lj_snapshot_reports_unconfirmed_opening(void)
{
    alone();
    boot_connected();
    wire_queues();
    bmu_snapshot_t snap;
    expander.nack_writes = -1;
    chip[0].current_a = LIMIT_A + 0.1;
    tick();
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_TRUE(snap.battery[0].off_unconfirmed);
    TEST_ASSERT_FALSE(snap.battery[1].off_unconfirmed);
    expander.nack_writes = 0;
    tick();
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_FALSE(snap.battery[0].off_unconfirmed);
}

/* Un OFF resté sans réponse sur une voie encore mesurée compte comme passant. */
void test_lj_unconfirmed_off_still_counts_as_on_the_bus(void)
{
    alone();
    boot_connected();
    expander.nack_writes = -1;
    chip[0].current_a = LIMIT_A + 0.1;
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
    chip[1].bus_v = 25.0; /* 2 V sous la voie restée passante */
    chip[0].current_a = 0.0;
    TEST_ASSERT_FALSE(bmu_protection_may_close(&prot, 1));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(1));
}

/* ── I. Chien de garde ────────────────────────────────────────────── */
void test_li_task_watchdog_panics(void)
{
    FILE *f = fopen("../sdkconfig.defaults", "r");
    TEST_ASSERT_NOT_NULL(f);
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        if (strcmp(line, "CONFIG_ESP_TASK_WDT_PANIC=y\n") == 0) found = true;
    }
    fclose(f);
    TEST_ASSERT_TRUE(found);
}

/* ── 10. R_int à la demande ───────────────────────────────────────── */
static int rint_offs_before;
static void (*during_pulse)(void);

/* La tâche de protection tourne pendant les attentes de R_int ; la batterie 0
 * remonte de 100 mV quand elle est ouverte. */
static void protection_runs(TickType_t t)
{
    fake_us += (int64_t)t * 10000;
    tick();
    const bool closed = mosfet_on(0);
    chip[0].bus_v = closed ? 27.0 : 27.1;
    if (!closed && during_pulse) during_pulse();
}

static void rint_two_channels(double amps)
{
    setUp();
    chip[2].bus_v = chip[3].bus_v = 0.0;
    boot();
    wire_queues();
    ticks(3);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
    chip[0].current_a = chip[1].current_a = amps;
    ticks(1);
    bmu_rint_set_ctx(&prot);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_init());
    rint_offs_before = expander.writes;
    during_pulse = NULL;
    delay_hook = protection_runs;
}

void test_l10_refused_when_the_others_cannot_take_the_load(void)
{
    rint_two_channels(LIMIT_A * 0.6);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND));
    TEST_ASSERT_EQUAL_MESSAGE(rint_offs_before, expander.writes, "une voie a été commutée");
    TEST_ASSERT_TRUE(mosfet_on(0));
}

static void hold_channel0(void) { bmu_protection_set_channel_hold(&prot, 0, true); }

void test_l10_channel_cut_during_the_pulse_is_not_reclosed(void)
{
    rint_two_channels(1.0);
    during_pulse = hold_channel0;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

static void operator_off_channel0(void)
{
    uint32_t ticket;
    during_pulse = NULL;
    bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, false, &ticket);
}

void test_l10_operator_off_during_the_pulse_wins(void)
{
    rint_two_channels(1.0);
    during_pulse = operator_off_channel0;
    bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND);
    later();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(0));
}

void test_l10_good_measure_recloses_through_the_protection(void)
{
    rint_two_channels(1.0);
    const int64_t start = fake_us;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_request(0));
    TEST_ASSERT_NOT_EQUAL_MESSAGE(ESP_OK, bmu_rint_request(1), "demande pendant une mesure");
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "mesure faite dans la tâche appelante");
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_task_step(0));
    expect_channel(0, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_EQUAL(1, prot.nb_switch[0]);
    TEST_ASSERT_TRUE(bmu_rint_get_cached(0).valid);
    TEST_ASSERT_TRUE_MESSAGE(fake_us - start > BMU_RECONNECT_DELAY_MS * 1000LL,
                             "refermée avant le délai de reconnexion");
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_request(1)); /* de nouveau libre */
    TEST_ASSERT_NOT_EQUAL(ESP_ERR_NOT_FOUND, bmu_rint_task_step(0));
}

/* ── Relecture du lot 1b ──────────────────────────────────────────── */

/* B2 : carte retirée en entier alors que ses MOSFET sont restés passants. */
static void lose_board2(void)
{
    connected2();
    board2_on_bus(false);
    scans(3);
    TEST_ASSERT_TRUE(tca2[1].lost);
    TEST_ASSERT_TRUE(mosfet_on(4));
}

static void cut_board1_then_recover(void)
{
    for (int i = 0; i < NB_BAT; i++) chip[i].bus_v = 23.0;
    run_cycles(1);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(mosfet_on(i));
    for (int i = 0; i < NB_BAT; i++) chip[i].bus_v = 27.0;
    later();
    run_cycles(NB_BAT + 1);
}

void test_r_lost_board_with_another_reference_does_not_block(void)
{
    lose_board2();
    chip[0].bus_v = 23.0;
    run_cycles(1);
    chip[0].bus_v = 27.0;
    later();
    run_cycles(2);
    TEST_ASSERT_TRUE(mosfet_on(0));
    chip[1].bus_v = 23.0;
    run_cycles(1);
    chip[1].bus_v = 29.0; /* trop loin des voies mesurées */
    later();
    run_cycles(2);
    TEST_ASSERT_FALSE(mosfet_on(1));
}

void test_r_lost_board_without_reference_closes_nothing(void)
{
    lose_board2();
    cut_board1_then_recover();
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(mosfet_on(i));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_confirm_board_removed(&prot, 5));
    run_cycles(NB_BAT + 1);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
}

void test_r_board_that_answers_cannot_be_declared_removed(void)
{
    connected2();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_confirm_board_removed(&prot, 5));
}

/* I1 / I2 : premier démarrage, perte de la mémoire des verrous. */
static void expect_nothing_closes(void)
{
    ticks(NB_BAT + 2);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(mosfet_on(i));
}

/* Redémarrage réel : la coupure à l'aveugle ouvre tout avant l'init. */
static void power_cycle(void)
{
    TEST_ASSERT_EQUAL(1, bmu_tca9535_blind_all_off(NULL));
    boot();
}

static void write_blank_store(void)
{
    bmu_persist_t blank = {};
    blank.version = BMU_PERSIST_VERSION;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_store_save(&blank));
}

void test_r_first_boot_writes_a_marker_and_closes(void)
{
    alone();
    boot();
    TEST_ASSERT_TRUE_MESSAGE(nvs_len > 0, "marqueur non écrit");
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
}

void test_r_first_boot_without_writable_store_closes_nothing(void)
{
    nvs_write_fails = true;
    boot();
    expect_nothing_closes();
}

void test_r_erased_blob_closes_nothing(void)
{
    alone();
    boot_connected();
    write_blank_store();
    nvs_len = 0; /* IDF efface un blob au CRC faux et rend NOT_FOUND */
    power_cycle();
    expect_nothing_closes();
}

void test_r_wrong_size_blob_closes_nothing(void)
{
    alone();
    boot_connected();
    write_blank_store();
    nvs_len -= 1;
    power_cycle();
    expect_nothing_closes();
}

void test_r_erased_nvs_stays_refused_until_reset(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_store_mark_lost());
    boot();
    expect_nothing_closes();
    boot(); /* le redémarrage suivant refuse encore */
    wire_queues();
    expect_nothing_closes();
    bmu_snapshot_t snap;
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_FALSE(snap.store_ok);

    uint32_t ticket = 0;
    esp_err_t result = ESP_FAIL;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RESET_STORE, 0, false, &ticket));
    tick();
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_OK, result);
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_TRUE(snap.store_ok);
    ticks(NB_BAT + 1);
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_reset_store(&prot));
    boot();
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* I3 / M6 : écritures en échec espacées. */
void test_r_failed_writes_are_spaced(void)
{
    alone();
    boot_connected();
    nvs_write_fails = true;
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    const int attempts = nvs_attempts;
    ticks(20);
    TEST_ASSERT_EQUAL(attempts, nvs_attempts);
    later();
    tick();
    TEST_ASSERT_EQUAL(attempts + 1, nvs_attempts);
}

/* I4 : ERROR persistant seulement si la relecture confirme. */
static void glitch_ends(void)
{
    chip[0].current_a = 0.0;
    chip[0].bus_v = 27.0;
    preempt_hook = NULL;
}

static void expect_isolated_reading(double volts, double amps)
{
    setUp();
    alone();
    boot_connected();
    chip[0].bus_v = volts;
    chip[0].current_a = amps;
    preempt_hook = glitch_ends;
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    later();
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

void test_r_isolated_hard_reading_cuts_without_latching(void)
{
    expect_isolated_reading(27.0, ERROR_A + 0.1);
    expect_isolated_reading(30.1, 0.0);
}

void test_r_confirmed_hard_reading_latches(void)
{
    alone();
    boot_connected();
    chip[0].bus_v = 30.1;
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* I7 : une commande périmée n'est pas exécutée, sauf OFF. */
void test_r_stale_command_is_refused_except_off(void)
{
    alone();
    boot_connected();
    wire_queues();
    uint32_t ticket = 0;
    esp_err_t result = ESP_OK;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, false, &ticket));
    later();
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    later();
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT,
                      bmu_protection_request(&prot, CMD_WEB_SWITCH, 0, true, 500));
    later();
    tick(); /* l'appelant a abandonné */
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "commande périmée exécutée");
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, true, &ticket));
    tick(); /* à temps */
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_OK, result);
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* I8 : redémarrage entre l'ouverture et l'écriture. */
void test_r_reboot_before_the_write_keeps_the_delay(void)
{
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_init(&prot, ina, NB_BAT, tca, 1));
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "refermée sans délai après redémarrage");
    later();
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* M1 : réservation R_int jamais libérée par l'appelant. */
void test_r_rint_reservation_expires(void)
{
    chip[2].bus_v = chip[3].bus_v = 0.0;
    boot();
    wire_queues();
    ticks(3);
    uint32_t ticket;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_OPEN, 0, false, &ticket));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    later();
    tick(); /* 11 s : toujours réservée */
    TEST_ASSERT_FALSE(mosfet_on(0));
    later();
    ticks(2); /* 22 s */
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* M2 / M3 / M4 : état et sortie restent d'accord. */
static void take_state_mutex(void)
{
    preempt_hook = NULL;
    xSemaphoreTake(prot.state_mutex, 0);
}

void test_r_hard_fault_cuts_even_without_the_state_mutex(void)
{
    alone();
    boot_connected();
    chip[0].current_a = ERROR_A + 0.1;
    preempt_hook = take_state_mutex;
    tick();
    xSemaphoreGive(prot.state_mutex);
    double_takes = 0; /* attendu ici */
    expect_channel(0, BMU_STATE_ERROR, false);
}

void test_r_state_follows_the_output_without_the_mutex(void)
{
    alone();
    boot_connected();
    xSemaphoreTake(prot.state_mutex, 0);
    bmu_protection_set_channel_hold(&prot, 0, true);
    xSemaphoreGive(prot.state_mutex);
    double_takes = 0;
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
}

void test_r_latched_channel_marked_connected_is_cut(void)
{
    alone();
    boot_connected();
    prot.error_latched[0] = true;
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* M5 : voie passante non mesurée. */
void test_r_unmeasured_conducting_channel_blocks_closing(void)
{
    chip[3].bus_v = 0.0;
    boot();
    ticks(4);
    TEST_ASSERT_TRUE(mosfet_on(2));
    chip[2].bus_v = 23.0;
    tick();
    chip[2].bus_v = 27.0;
    later();
    chip[0].read_errors = 1;
    chip[0].read_error = ESP_FAIL;
    tick();
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(2), "fermée avec une voie passante non mesurée");
    tick();
    TEST_ASSERT_TRUE(mosfet_on(2));
}

/* M9 : report de charge limité à 80 % du seuil réversible. */
void test_r_rint_load_transfer_is_capped(void)
{
    rint_two_channels(LIMIT_A * 0.45);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND));
    TEST_ASSERT_EQUAL(rint_offs_before, expander.writes);
    rint_two_channels(LIMIT_A * 0.39);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND));
}

/* Compteur remis à zéro après une longue période sans coupure. */
static void stable_for(long long seconds)
{
    fake_us += seconds * 1000000LL;
    tick();
}

void test_r_counter_clears_after_a_stable_period(void)
{
    alone();
    boot_connected();
    stable_for(3000);
    TEST_ASSERT_EQUAL(1, prot.nb_switch[0]);
    cut_then_wait(); /* la période repart de la refermeture */
    stable_for(3000);
    TEST_ASSERT_EQUAL(2, prot.nb_switch[0]);
    stable_for(700);
    TEST_ASSERT_EQUAL(0, prot.nb_switch[0]);
}

/* Levée groupée. */
void test_r_group_unlock_lifts_only_cleared_causes(void)
{
    boot();
    ticks(NB_BAT + 1);
    wire_queues();
    for (int i = 0; i < 3; i++) prot.nb_switch[i] = BMU_NB_SWITCH_MAX + 1;
    tick();
    chip[2].bus_v = 23.0; /* cause toujours là */
    tick();
    uint32_t ticket = 0;
    esp_err_t result = ESP_OK;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_UNLOCK_ALL, 0, false, &ticket));
    tick();
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, result);
    TEST_ASSERT_NOT_EQUAL(BMU_STATE_LOCKED, bmu_protection_get_state(&prot, 0));
    TEST_ASSERT_NOT_EQUAL(BMU_STATE_LOCKED, bmu_protection_get_state(&prot, 1));
    TEST_ASSERT_EQUAL(BMU_STATE_LOCKED, bmu_protection_get_state(&prot, 2));
    chip[2].bus_v = 27.0;
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_unlock_all(&prot));
}

/* ── Politique de fermeture ───────────────────────────────────────── */

/* Courant de parc réparti entre les voies fermées : le groupe fermé en bloc
 * le porte sans aucun verrou. */
void test_p_startup_under_load_closes_the_group_without_latching(void)
{
    boot();
    fleet_load_a = 30.0; /* 7,5 A par voie */
    ticks(NB_BAT + 2);
    for (int i = 0; i < NB_BAT; i++) expect_channel(i, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    fleet_load_a = 0.0;
}

/* Huit voies sur deux cartes, tensions posées avant le premier cycle. */
static void eight(const double (&v)[NB_CHIP])
{
    setUp();
    boot2();
    for (int i = 0; i < NB_CHIP; i++) chip[i].bus_v = v[i];
    start2();
}

/* [26,0 27,2 27,0 27,1 26,9 27,0 27,3 28,4] : la fenêtre 26,9-27,4 en contient
 * six (voies 1 à 6), la voie 0 (26,0) et la voie 7 (28,4) restent ouvertes. */
void test_p_largest_group_closes_on_the_first_cycle(void)
{
    const double v[NB_CHIP] = {26.0, 27.2, 27.0, 27.1, 26.9, 27.0, 27.3, 28.4};
    eight(v);
    run_cycles(1);
    expect_on_mask(0x7E);
    run_cycles(3);
    expect_on_mask(0x7E);
}

void test_p_tie_takes_the_highest_group(void)
{
    const double v[NB_CHIP] = {26.0, 26.0, 27.5, 27.5, 0, 0, 0, 0};
    eight(v);
    run_cycles(1);
    expect_on_mask(0x0C);
}

void test_p_lone_first_channel_is_not_the_reference(void)
{
    const double v[NB_CHIP] = {25.0, 27.0, 27.1, 27.2, 0, 0, 0, 0};
    eight(v);
    run_cycles(3);
    expect_on_mask(0x0E);
}

/* Aucune attente entre la première et la dernière écriture d'un bloc : une
 * écriture par carte. */
void test_p_block_closure_has_no_delay_between_writes(void)
{
    const double v[NB_CHIP] = {27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0};
    eight(v);
    close_writes = 0;
    run_cycles(1);
    expect_on_mask(0xFF);
    TEST_ASSERT_EQUAL_MESSAGE(2, close_writes, "une écriture par carte");
    TEST_ASSERT_EQUAL_MESSAGE(first_close_delay, last_close_delay, "attente entre deux fermetures");
}

void test_p_failed_block_write_cuts_that_board(void)
{
    const double v[NB_CHIP] = {27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0};
    eight(v);
    expander.lost_writes = 1;
    run_cycles(1);
    expect_on_mask(0xF0);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_EQUAL(0, prot.nb_switch[i]);
}

void test_p_block_write_never_recloses_a_pending_off(void)
{
    boot();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, true));
    expander.late_errors = 1; /* OFF appliqué mais signalé en échec */
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_close_channels(&tca[0], 0x06));
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(mosfet_on(1) && mosfet_on(2));
    TEST_ASSERT_FALSE(mosfet_on(3));
}

/* Jonction : écart avec le bus estimé, dans les deux sens. */
static void group_of_two_and_two_outsiders(double v2, double v3)
{
    setUp();
    chip[2].bus_v = v2;
    chip[3].bus_v = v3;
    boot();
    ticks(3);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

static void group_voltage(double v) { chip[0].bus_v = chip[1].bus_v = v; }

void test_p_join_within_the_window_only(void)
{
    group_of_two_and_two_outsiders(27.8, 26.2); /* +0,8 et -0,8 V */
    later();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(2));
    TEST_ASSERT_FALSE(mosfet_on(3));
    group_voltage(27.4); /* le bus monte vers la voie haute */
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(2));
    TEST_ASSERT_FALSE(mosfet_on(3));
    group_of_two_and_two_outsiders(27.8, 26.2);
    later();
    group_voltage(26.6); /* le bus descend vers la voie basse */
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(3));
    TEST_ASSERT_FALSE(mosfet_on(2));
}

void test_p_several_channels_may_join_in_one_cycle(void)
{
    group_of_two_and_two_outsiders(27.0, 27.0);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 2, false));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 3, false));
    later();
    prot.operator_off[2] = prot.operator_off[3] = false;
    tick();
    TEST_ASSERT_TRUE(mosfet_on(2) && mosfet_on(3));
}

/* Le bus est estimé en retranchant courant × résistance aval (2 mΩ) : à 9 A,
 * 18 mV. */
void test_p_bus_estimate_subtracts_the_downstream_drop(void)
{
    const double out[2] = {27.49, 26.49};
    const bool joins[2] = {false, true};
    for (int k = 0; k < 2; k++) {
        setUp();
        chip[3].bus_v = 0.0;
        boot();
        ticks(2);
        for (int i = 0; i < 3; i++) chip[i].current_a = 9.0;
        tick();
        chip[3].bus_v = out[k];
        ticks(2);
        TEST_ASSERT_EQUAL(joins[k], mosfet_on(3));
    }
}

/* En service, le déséquilibre garde son seuil de 1 V. */
void test_p_in_service_imbalance_keeps_one_volt(void)
{
    boot();
    ticks(3);
    chip[1].bus_v = 26.2;
    ticks(6);
    expect_channel(1, BMU_STATE_CONNECTED, true);
    chip[1].bus_v = 25.9;
    ticks(6);
    expect_channel(1, BMU_STATE_DISCONNECTED, false);
}

/* ── Surcharge parc ───────────────────────────────────────────────── */
static void expect_all_open_without_channel_latch(void)
{
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) {
        expect_channel(i, BMU_STATE_DISCONNECTED, false);
        TEST_ASSERT_EQUAL(1, prot.nb_switch[i]);
        TEST_ASSERT_FALSE(prot.error_latched[i]);
    }
}

static void boot_all_closed(void)
{
    boot();
    ticks(3);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
}

void test_p_load_just_below_fleet_capacity_stays_closed(void)
{
    boot_all_closed();
    fleet_load_a = NB_BAT * LIMIT_A - 0.4;
    ticks(4);
    fleet_load_a = 0.0;
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) expect_channel(i, BMU_STATE_CONNECTED, true);
}

void test_p_fleet_overload_opens_all_with_one_latch(void)
{
    boot_all_closed();
    wire_queues();
    fleet_load_a = NB_BAT * LIMIT_A + 1.0;
    tick();
    expect_all_open_without_channel_latch();
    fleet_load_a = 0.0;
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = 0.0;
    later();
    ticks(3);
    expect_all_open_without_channel_latch();
    bmu_snapshot_t snap;
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_TRUE(snap.fleet_overload);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    /* le BLE (remise à zéro, levée groupée) ne l'acquitte pas */
    bmu_protection_reset_switch_count(&prot, 0);
    bmu_protection_unlock_all(&prot);
    ticks(2);
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));

    later();
    boot(); /* redémarrage simulé */
    ticks(3);
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(mosfet_on(i));

    wire_queues();
    uint32_t ticket = 0;
    esp_err_t result = ESP_FAIL;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_ACK_OVERLOAD, 0, false, &ticket));
    ticks(2);
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_OK, result);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
}

void test_p_overload_ack_refused_while_current_remains(void)
{
    boot_all_closed();
    expander.nack_writes = -1; /* les voies ne s'ouvrent pas */
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = LIMIT_A + 0.5;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_ack_overload(&prot));
}

void test_p_one_bad_channel_is_not_a_fleet_overload(void)
{
    boot_all_closed();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_ERROR, false);
    for (int i = 1; i < NB_BAT; i++) expect_channel(i, BMU_STATE_CONNECTED, true);
}

void test_p_voltage_fault_is_still_latched_during_an_overload(void)
{
    boot_all_closed();
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = ERROR_A + 0.1;
    chip[2].bus_v = 31.0;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    expect_channel(2, BMU_STATE_ERROR, false);
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_FALSE(prot.error_latched[0]);
}

/* La surcharge parc demande deux voies fermées : une voie seule suit les
 * règles de voie. */
void test_p_single_connected_channel_follows_the_channel_rules(void)
{
    alone();
    boot_connected();
    chip[0].current_a = 12.0;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_FALSE(prot.error_latched[0]);

    setUp();
    alone();
    boot_connected();
    chip[0].current_a = 15.0;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* Deux voies : la limite est deux fois le seuil réversible. */
void test_p_two_channels_around_the_fleet_limit(void)
{
    pair();
    boot_connected();
    chip[0].current_a = chip[1].current_a = LIMIT_A - 0.2;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_CONNECTED, true);
    expect_channel(1, BMU_STATE_CONNECTED, true);
    chip[0].current_a = chip[1].current_a = LIMIT_A + 0.2;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    expect_channel(1, BMU_STATE_DISCONNECTED, false);
}

/* Courant circulant entre deux voies : défaut d'égalisation, pas une surcharge.
 * Seul le courant net du bus compte. */
void test_p_circulating_current_is_not_a_fleet_overload(void)
{
    pair();
    boot_connected();
    chip[0].current_a = 11.0;
    chip[1].current_a = -10.0;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    expect_channel(1, BMU_STATE_CONNECTED, true);

    setUp();
    pair();
    boot_connected();
    chip[0].current_a = 11.0;
    chip[1].current_a = 10.0;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    expect_channel(1, BMU_STATE_DISCONNECTED, false);
}

/* Une lecture isolée ne verrouille pas le parc. Le modèle de puce écrête à
 * 20,48 A : il faut deux voies pour dépasser la capacité avec une seule. */
static void overload_glitch_ends(void)
{
    chip[0].current_a = 9.0;
    preempt_hook = NULL;
}

/* Quatre voies à 9 A, l'une lue une fois à 20,4 A : surcharge que la relecture
 * ne confirme pas. */
static void unconfirmed_overload(void)
{
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = 9.0;
    chip[0].current_a = 20.4;
    preempt_hook = overload_glitch_ends;
    tick();
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE_MESSAGE(mosfet_on(i), "surcharge non détectée");
}

void test_p_isolated_overload_reading_does_not_latch(void)
{
    boot_all_closed();
    unconfirmed_overload();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(prot.error_latched[i]);
}

/* ── Seconde relecture ────────────────────────────────────────────── */

/* 1. Coupures étalées : bus vide, on attend les voies encore en délai. */
static void all_cut_with_spread_dates(void)
{
    boot_all_closed();
    write_cost_us = 3000;
    for (int i = 0; i < NB_BAT; i++) chip[i].bus_v = 23.0;
    tick();
    write_cost_us = 0;
    for (int i = 0; i < NB_BAT; i++) {
        TEST_ASSERT_FALSE(mosfet_on(i));
        chip[i].bus_v = 27.0;
    }
    TEST_ASSERT_TRUE_MESSAGE(prot.cut_time_ms[3] > prot.cut_time_ms[0] + 2, "dates non étalées");
    tick(); /* tensions remontées, mesurées */
    /* frontière de cycle dans l'étalement : la voie 0 est échue, pas la 3 */
    fake_us = (prot.cut_time_ms[0] + BMU_RECONNECT_DELAY_MS + 2) * 1000LL;
}

void test_s_staggered_cuts_never_close_a_lone_channel(void)
{
    all_cut_with_spread_dates();
    fleet_load_a = 30.0;
    tick();
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE_MESSAGE(mosfet_on(i), "voie fermée seule");
    later();
    ticks(3);
    fleet_load_a = 0.0;
    for (int i = 0; i < NB_BAT; i++) expect_channel(i, BMU_STATE_CONNECTED, true);
}

void test_s_manual_on_on_an_empty_bus_waits_too(void)
{
    all_cut_with_spread_dates();
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Bus vide, autres voies prêtes et plus nombreuses : ni le ON manuel ni la
 * refermeture R_int ne ferment leur voie seule. */
static void empty_bus_with_two_ready_channels(void)
{
    setUp();
    chip[3].bus_v = 0.0;
    boot();
    ticks(3);
    wire_queues();
    for (int i = 0; i < 3; i++) TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, i, false));
    later();
    chip[1].bus_v = chip[2].bus_v = 28.0;
    tick();
    prot.operator_off[1] = prot.operator_off[2] = false; /* prêtes au prochain cycle */
}

static void expect_group_closed_without_channel0(uint32_t ticket)
{
    tick();
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "voie fermée seule");
    TEST_ASSERT_TRUE(mosfet_on(1) && mosfet_on(2));
    esp_err_t result = ESP_OK;
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, result);
}

void test_t_manual_on_lets_the_group_close(void)
{
    empty_bus_with_two_ready_channels();
    uint32_t ticket = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, true, &ticket));
    expect_group_closed_without_channel0(ticket);
    TEST_ASSERT_TRUE_MESSAGE(prot.operator_off[0], "arrêt levé par un ON refusé");
    chip[1].bus_v = chip[2].bus_v = 27.0; /* le bus rejoint la voie 1 */
    later();
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "fermée après un refus");
}

void test_t_rint_close_lets_the_group_close(void)
{
    empty_bus_with_two_ready_channels();
    prot.operator_off[0] = false;
    prot.rint_open[0] = true;
    prot.rint_open_ms[0] = fake_us / 1000;
    uint32_t ticket = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_CLOSE, 0, true, &ticket));
    expect_group_closed_without_channel0(ticket);
}

/* R_int : les autres voies tombent pendant la mesure. */
void test_s_rint_channel_is_not_reclosed_alone(void)
{
    pair();
    boot_connected();
    wire_queues();
    uint32_t ticket;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_OPEN, 0, false, &ticket));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    fake_us += 5000 * 1000LL;
    chip[1].bus_v = 23.0;
    tick();
    chip[1].bus_v = 27.0;
    fake_us += 6000 * 1000LL; /* voie 0 échue, voie 1 pas encore */
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_CLOSE, 0, true, &ticket));
    tick();
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "refermée seule");
    later();
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

/* Un OFF en échec sur une voie restée ouverte ne réarme pas le délai. */
void test_s_failed_off_on_an_open_channel_does_not_rearm_the_delay(void)
{
    pair();
    boot_connected();
    chip[1].bus_v = 23.0;
    tick();
    chip[1].bus_v = 27.0;
    later();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_lock());
    bmu_protection_set_channel_hold(&prot, 1, true); /* OFF sans verrou I2C */
    bmu_i2c_unlock();
    double_takes = 0;
    bmu_protection_set_channel_hold(&prot, 1, false);
    tick();
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(1), "délai réarmé");
}

/* 2. Ordre des écritures. */
void test_s_overload_opens_every_board_before_any_led(void)
{
    const double v[NB_CHIP] = {27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0};
    eight(v);
    run_cycles(2);
    expect_on_mask(0xFF);
    for (int i = 0; i < NB_CHIP; i++) chip[i].current_a = LIMIT_A + 1.0;
    led_while_closed = nb_events = 0;
    memset(open_tx, 0, sizeof(open_tx));
    run_cycles(1);
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    TEST_ASSERT_EQUAL_MESSAGE(1, open_tx[0], "carte 1 ouverte voie par voie");
    TEST_ASSERT_EQUAL_MESSAGE(1, open_tx[1], "carte 2 ouverte voie par voie");
    /* relecture de confirmation aussitôt après les coupures, avant les LED */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(events, "OORRRRRRRR"), events);
    expect_on_mask(0x00);
    TEST_ASSERT_EQUAL_MESSAGE(0, led_while_closed, "LED écrite avant la dernière ouverture");
}

void test_s_no_wait_between_two_cuts(void)
{
    boot_all_closed();
    for (int i = 0; i < NB_BAT; i++) chip[i].bus_v = 23.0;
    nb_opened = nb_events = 0;
    tick();
    TEST_ASSERT_EQUAL(NB_BAT, nb_opened);
    TEST_ASSERT_EQUAL_MESSAGE(first_open_delay, last_open_delay, "attente entre deux coupures");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(events, "OOOO"), "LED ou lecture entre deux OFF");
}

void test_s_hard_faults_are_cut_first(void)
{
    boot_all_closed();
    chip[0].current_a = -(LIMIT_A + 1.0); /* réversible */
    chip[3].current_a = ERROR_A + 1.0;    /* dur */
    nb_opened = 0;
    tick();
    TEST_ASSERT_EQUAL(2, nb_opened);
    TEST_ASSERT_EQUAL(3, open_order[0]);
}

/* 3. Les voies restantes ne peuvent pas porter le courant net. */
void test_s_cuts_leaving_too_few_channels_are_a_fleet_overload(void)
{
    boot_all_closed();
    for (int i = 0; i < 3; i++) chip[i].current_a = LIMIT_A + 0.5;
    chip[3].current_a = 7.5;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) {
        TEST_ASSERT_FALSE(mosfet_on(i));
        TEST_ASSERT_FALSE(prot.error_latched[i]);
    }
}

/* 4. Surcharge non confirmée. */
static int unlocks_seen;
static void second_channel_glitch_ends(void)
{
    if (++unlocks_seen == 2) {
        chip[1].current_a = 0.0;
        preempt_hook = NULL;
    }
}

void test_s_unconfirmed_overload_still_judges_each_channel(void)
{
    pair();
    boot_connected();
    chip[0].current_a = chip[1].current_a = 15.0;
    unlocks_seen = 0;
    preempt_hook = second_channel_glitch_ends;
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_ERROR, false);
    TEST_ASSERT_FALSE(prot.error_latched[1]);
}

static void two_unconfirmed_overloads(long long gap_ms)
{
    setUp();
    boot_all_closed();
    unconfirmed_overload();
    no_current();
    fake_us += gap_ms * 1000LL;
    observed();
    ticks(2);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
    unconfirmed_overload();
}

void test_s_second_unconfirmed_overload_within_a_minute_latches(void)
{
    two_unconfirmed_overloads(20000);
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    two_unconfirmed_overloads(61000);
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
}

void test_s_reclosure_after_an_overload_is_not_counted(void)
{
    boot_all_closed();
    unconfirmed_overload();
    no_current();
    later();
    ticks(2);
    for (int i = 0; i < NB_BAT; i++) {
        TEST_ASSERT_TRUE(mosfet_on(i));
        TEST_ASSERT_EQUAL(1, prot.nb_switch[i]);
    }
    /* confirmée puis acquittée, avec un compteur au maximum */
    prot.nb_switch[0] = BMU_NB_SWITCH_MAX;
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = LIMIT_A + 0.5;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = 0.0;
    later();
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_ack_overload(&prot));
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_EQUAL(BMU_NB_SWITCH_MAX, prot.nb_switch[0]);
}

/* 7. La voie de sens opposé au courant net est la fautive. */
void test_s_opposite_sign_hard_fault_latches_during_an_overload(void)
{
    boot_all_closed();
    chip[0].current_a = -15.0;
    for (int i = 1; i < NB_BAT; i++) chip[i].current_a = 19.0;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    expect_channel(0, BMU_STATE_ERROR, false);
    for (int i = 1; i < NB_BAT; i++) TEST_ASSERT_FALSE(prot.error_latched[i]);
}

/* 8. Mémoire redevenue lisible : ses verrous sont gardés. */
void test_s_reset_store_keeps_latches_that_are_readable_again(void)
{
    alone();
    boot_connected();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    chip[0].current_a = 0.0;
    nvs_unreadable = true;
    later();
    power_cycle();
    tick();
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 0));
    nvs_unreadable = false;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_reset_store(&prot));
    later();
    ticks(3);
    expect_channel(0, BMU_STATE_ERROR, false);
}

/* 6. Carte retirée : un seul essai d'OFF par voie et par cycle. */
void test_s_removed_board_costs_one_attempt_per_channel(void)
{
    lose_board2();
    run_cycles(1);
    tx_attempts[1] = 0;
    run_cycles(5);
    TEST_ASSERT_EQUAL(5 * 4, tx_attempts[1]);
}

/* 11. Les voies qui rejoignent ensemble tiennent dans une fenêtre W. */
static void one_on_the_bus(double v1, double v2, double v3)
{
    setUp();
    boot_all_closed();
    for (int i = 1; i < NB_BAT; i++) TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, i, false));
    later();
    chip[1].bus_v = v1;
    chip[2].bus_v = v2;
    chip[3].bus_v = v3;
    tick();
    for (int i = 1; i < NB_BAT; i++) prot.operator_off[i] = false;
    tick();
}

void test_s_joiners_fit_in_one_window(void)
{
    one_on_the_bus(27.45, 26.55, 0.0);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(1) && mosfet_on(2), "0,9 V entre deux voies fermées ensemble");
    TEST_ASSERT_TRUE(mosfet_on(1) || mosfet_on(2));
    one_on_the_bus(27.4, 27.3, 26.6);
    TEST_ASSERT_TRUE(mosfet_on(1) && mosfet_on(2));
    TEST_ASSERT_FALSE(mosfet_on(3));
}

/* Avant le premier cycle, les états publiés sont ceux des verrous. */
void test_s_initial_states_before_the_first_cycle(void)
{
    alone();
    boot_connected();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    prot.nb_switch[1] = BMU_NB_SWITCH_MAX + 1;
    chip[1].bus_v = 27.0;
    tick();
    boot();
    TEST_ASSERT_EQUAL(BMU_STATE_ERROR, bmu_protection_get_state(&prot, 0));
    TEST_ASSERT_EQUAL(BMU_STATE_LOCKED, bmu_protection_get_state(&prot, 1));
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 2));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_init(&prot, ina, NB_BAT, tca, 1));
    for (int i = 0; i < NB_BAT; i++) {
        TEST_ASSERT_FALSE(prot.closed[i]);
        TEST_ASSERT_FALSE(prot.off_unconfirmed[i]);
        TEST_ASSERT_TRUE(prot.cut_seen[i]);
        TEST_ASSERT_EQUAL(fake_us / 1000, prot.cut_time_ms[i]);
    }
}

/* ── Relecture finale ─────────────────────────────────────────────── */

/* Fin de décharge : les voies restantes ne suffisent pas, le parc si. */
static void one_channel_drops(void)
{
    chip[0].bus_v = 23.0;
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_FALSE(mosfet_on(1));
    chip[0].bus_v = 27.0;
    no_current();
}

void test_t_end_of_discharge_opens_without_latching(void)
{
    pair();
    boot_connected();
    chip[0].current_a = chip[1].current_a = 6.0;
    tick();
    one_channel_drops();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    TEST_ASSERT_FALSE(prot.error_latched[0] || prot.error_latched[1]);
    later();
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
    chip[0].current_a = chip[1].current_a = 6.0;
    /* la voie coupée par sa règle compte sa refermeture, l'autre non */
    TEST_ASSERT_EQUAL(2, prot.nb_switch[0]);
    TEST_ASSERT_EQUAL(1, prot.nb_switch[1]);
    one_channel_drops();
    TEST_ASSERT_TRUE_MESSAGE(bmu_protection_fleet_overload(&prot), "seconde en moins de 60 s");
}

void test_t_ack_forgets_the_previous_suspicion(void)
{
    boot_all_closed();
    unconfirmed_overload();
    no_current();
    later();
    ticks(2);
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = LIMIT_A + 0.5;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = 0.0;
    later();
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_ack_overload(&prot));
    ticks(2);
    unconfirmed_overload(); /* moins de 60 s après la première */
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
}

void test_t_most_loaded_channel_is_published(void)
{
    boot_all_closed();
    wire_queues();
    bmu_snapshot_t snap;
    tick();
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_EQUAL(-1, snap.overload_worst);
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = LIMIT_A + 0.5;
    chip[2].current_a = 13.0;
    tick();
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_EQUAL(2, snap.overload_worst);
}

void test_t_failed_all_off_on_one_board_is_tracked_and_retried(void)
{
    const double v[NB_CHIP] = {27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0};
    eight(v);
    run_cycles(2);
    for (int i = 0; i < NB_CHIP; i++) chip[i].current_a = LIMIT_A + 1.0;
    expanders[1].nack_writes = -1;
    run_cycles(1);
    expect_on_mask(0xF0);
    for (int i = 0; i < NB_CHIP; i++) {
        TEST_ASSERT_EQUAL(i >= NB_BAT, prot.off_unconfirmed[i]);
        TEST_ASSERT_EQUAL(i >= NB_BAT, prot.closed[i]);
    }
    expanders[1].nack_writes = 0;
    run_cycles(1);
    expect_on_mask(0x00);
    for (int i = 0; i < NB_CHIP; i++) TEST_ASSERT_FALSE(prot.off_unconfirmed[i]);
}

/* Fermeture jamais confirmée : voie écartée après trois échecs. */
void test_t_channel_is_set_aside_after_three_unconfirmed_closures(void)
{
    alone();
    boot();
    wire_queues();
    bmu_snapshot_t snap;
    expander.lost_writes = 1000;
    for (int k = 0; k < 3; k++) {
        tick();
        TEST_ASSERT_FALSE(mosfet_on(0));
        later();
    }
    expander.lost_writes = 0;
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "quatrième tentative");
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_TRUE(snap.battery[0].close_blocked);
    TEST_ASSERT_FALSE(snap.battery[1].close_blocked);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_reset_switch_count(&prot, 0));
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* Bus vide : une voie dont la mesure est encore hors plage mais dont le délai
 * court est attendue aussi. */
void test_t_empty_bus_waits_for_a_delayed_channel_still_out_of_range(void)
{
    all_cut_with_spread_dates();
    chip[3].bus_v = 23.0;
    /* les trois premières sont échues, la quatrième attend encore */
    TEST_ASSERT_TRUE(prot.cut_time_ms[3] >= prot.cut_time_ms[2] + 2);
    fake_us = (prot.cut_time_ms[2] + BMU_RECONNECT_DELAY_MS + 1) * 1000LL;
    tick();
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE_MESSAGE(mosfet_on(i), "parti sans la voie 4");
    chip[3].bus_v = 27.0;
    later();
    ticks(2);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
}

/* ── Relecture de c67e86b ─────────────────────────────────────────── */

/* Bus vide, la voie 1 attend son délai, la voie 0 est arrêtée et échue. */
static void on_requested_while_another_waits(uint32_t *ticket)
{
    pair();
    boot_connected();
    ticks(1);
    wire_queues();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    later();
    chip[1].bus_v = 23.0;
    tick();
    chip[1].bus_v = 27.0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, true, ticket));
    tick();
}

void test_u_pending_on_reports_its_real_result(void)
{
    uint32_t ticket = 0;
    esp_err_t result = ESP_FAIL;
    on_requested_while_another_waits(&ticket);
    TEST_ASSERT_FALSE_MESSAGE(bmu_protection_get_result(&prot, ticket, &result), "répondu trop tôt");
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_wait(&prot, ticket, 50));
    later();
    ticks(2);
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_EQUAL(ESP_OK, result);
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_FALSE(prot.operator_off[0]);
    TEST_ASSERT_EQUAL(1, prot.nb_switch[0]);
}

/* L'arrêt reste mémorisé tant que la voie n'est pas fermée. */
void test_u_pending_on_does_not_persist_the_lift(void)
{
    uint32_t ticket = 0;
    on_requested_while_another_waits(&ticket);
    chip[1].bus_v = 27.0;
    later();
    boot(); /* redémarrage pendant l'attente */
    later();
    ticks(4);
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(prot.operator_off[0]);
}

void test_u_pending_on_beyond_the_bound_restores_the_stop(void)
{
    uint32_t ticket = 0;
    esp_err_t result = ESP_OK;
    on_requested_while_another_waits(&ticket);
    /* la voie 1 ne cesse de rebondir : son délai est réarmé */
    for (int k = 0; k < 3; k++) {
        fake_us += 4000 * 1000LL;
        prot.cut_time_ms[1] = fake_us / 1000;
        tick();
    }
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, result);
    TEST_ASSERT_TRUE(prot.operator_off[0]);
    later();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(0));
}

void test_u_off_cancels_a_pending_on(void)
{
    uint32_t ticket = 0, off = 0;
    esp_err_t result = ESP_OK;
    on_requested_while_another_waits(&ticket);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, false, &off));
    tick();
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, result);
    later();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(prot.operator_off[0]);
}

/* 2. Écriture en échec sur une voie qui n'était pas arrêtée. */
void test_u_failed_on_does_not_create_a_stop(void)
{
    alone();
    boot_connected();
    chip[0].bus_v = 23.0;
    tick();
    chip[0].bus_v = 27.0;
    tick(); /* mesurée, encore en délai */
    later();
    expander.lost_writes = 1;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_web_switch(&prot, 0, true));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_FALSE_MESSAGE(prot.operator_off[0], "arrêt créé par un ON en échec");
    later();
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* 4. Deux ON de la même voie : le premier ticket reçoit une réponse. */
void test_u_second_on_answers_the_first_ticket(void)
{
    uint32_t first = 0, second = 0;
    esp_err_t result = ESP_OK;
    on_requested_while_another_waits(&first);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, true, &second));
    tick();
    TEST_ASSERT_TRUE_MESSAGE(bmu_protection_get_result(&prot, first, &result), "ticket oublié");
    TEST_ASSERT_NOT_EQUAL(ESP_OK, result);
    later();
    ticks(2);
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, second, &result));
    TEST_ASSERT_EQUAL(ESP_OK, result);
}

/* 3. R_int : le bus tombe pendant la mesure, la voie rejoindra le groupe. */
static int64_t rint_start_us;
static void other_channel_drops_during_rint(TickType_t t)
{
    fake_us += (int64_t)t * 10000;
    const int64_t since = fake_us - rint_start_us;
    chip[1].bus_v = (since > 5000000 && since < 5300000) ? 23.0 : 27.0;
    for (int i = 0; i < 2; i++) if (!mosfet_on(i)) chip[i].current_a = 0.0;
    tick();
    chip[0].bus_v = mosfet_on(0) ? 27.0 : 27.1;
}

void test_u_rint_measure_stays_valid_when_the_group_takes_over(void)
{
    rint_two_channels(1.0);
    rint_start_us = fake_us;
    delay_hook = other_channel_drops_during_rint;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND));
    TEST_ASSERT_TRUE(bmu_rint_get_cached(0).valid);
    delay_hook = NULL;
    TEST_ASSERT_TRUE_MESSAGE(prot.cut_seen[1] && prot.rint_rejoin, "le bus n'est pas tombé");
    chip[1].bus_v = 27.0;
    tick();
    later();
    ticks(3);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
    TEST_ASSERT_EQUAL_MESSAGE(1, prot.nb_switch[0], "refermeture R_int comptée");
}

/* 6. Fenêtre SOH : 60 s (scripts/ml, --window 60). */
void test_u_soh_window_restarts_after_sixty_seconds(void)
{
    static bmu_soh_window_t w;
    bmu_soh_window_reset(&w);
    for (int k = 0; k < 60; k++) {
        const bmu_soh_sample_t s = {k * 1000, 27.0f, 1.0f, 0.0f, 0.0f};
        TEST_ASSERT_FALSE(bmu_soh_window_elapsed(&w, s.t_ms));
        TEST_ASSERT_TRUE(bmu_soh_window_push(&w, &s));
    }
    TEST_ASSERT_EQUAL(60, w.n);
    /* Demi-période de marge : 59,9 s ouvre la fenêtre suivante. */
    TEST_ASSERT_TRUE(bmu_soh_window_elapsed(&w, 59900));
    TEST_ASSERT_TRUE(bmu_soh_window_elapsed(&w, 60000));
    bmu_soh_window_reset(&w);
    TEST_ASSERT_FALSE(bmu_soh_window_elapsed(&w, 60000));
}

void test_u_soh_first_variation_is_between_two_samples(void)
{
    const bmu_soh_sample_t s[2] = {{0, 27.0f, 3.0f, 0.0f, 0.0f},
                                   {2000, 26.9f, 3.5f, 0.001f, 0.0f}};
    float f[BMU_SOH_NUM_FEATURES];
    TEST_ASSERT_TRUE(bmu_soh_features(s, 2, f));
    /* Par seconde, pas un simple écart. */
    TEST_ASSERT_FLOAT_WITHIN(0.001f, -0.05f, f[4]);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.25f, f[5]);
    TEST_ASSERT_FALSE(bmu_soh_features(s, 1, f));
}

static void run_logic_tests(void)
{
    RUN_TEST(test_l1_first_cycles_never_close_29_and_25_together);
    RUN_TEST(test_l1_close_voltages_connect_together);
    RUN_TEST(test_l2_battery_above_the_bus_is_refused);
    RUN_TEST(test_l3_error_stays_latched_until_acknowledged);
    RUN_TEST(test_l3_reset_never_acknowledges_an_error);
    RUN_TEST(test_l4_error_survives_a_reboot);
    RUN_TEST(test_l4_lock_survives_a_reboot_and_can_be_lifted);
    RUN_TEST(test_l4_operator_off_survives_a_reboot);
    RUN_TEST(test_l4_unreadable_store_closes_nothing);
    RUN_TEST(test_l4_store_is_written_once_after_every_opening);
    RUN_TEST(test_l4_failed_store_write_is_retried);
    RUN_TEST(test_l5_fifth_closure_is_allowed_then_locked);
    RUN_TEST(test_l5_repeated_manual_on_does_not_lock);
    RUN_TEST(test_l6_voltage_bounds);
    RUN_TEST(test_l7_mute_sensor_is_cut_and_needs_good_health_to_return);
    RUN_TEST(test_l8_operator_off_is_never_reclosed);
    RUN_TEST(test_l8_manual_on_follows_the_closing_conditions);
    RUN_TEST(test_l8_delay_runs_from_the_cut);
    RUN_TEST(test_l9_lost_on_write_leaves_the_channel_cut);
    RUN_TEST(test_l9_unacknowledged_on_write_is_forced_off);
    RUN_TEST(test_l9_unconfirmed_manual_on_is_forced_off);
    RUN_TEST(test_la_commands_are_executed_by_the_protection);
    RUN_TEST(test_lc_held_channel_is_still_evaluated);
    RUN_TEST(test_lc_invalid_topology_is_still_evaluated);
    RUN_TEST(test_lc_locked_channel_is_still_measured);
    RUN_TEST(test_lj_snapshot_reports_unconfirmed_opening);
    RUN_TEST(test_lj_unconfirmed_off_still_counts_as_on_the_bus);
    RUN_TEST(test_li_task_watchdog_panics);
    RUN_TEST(test_l10_refused_when_the_others_cannot_take_the_load);
    RUN_TEST(test_l10_channel_cut_during_the_pulse_is_not_reclosed);
    RUN_TEST(test_l10_operator_off_during_the_pulse_wins);
    RUN_TEST(test_l10_good_measure_recloses_through_the_protection);
    RUN_TEST(test_r_lost_board_with_another_reference_does_not_block);
    RUN_TEST(test_r_lost_board_without_reference_closes_nothing);
    RUN_TEST(test_r_board_that_answers_cannot_be_declared_removed);
    RUN_TEST(test_r_first_boot_writes_a_marker_and_closes);
    RUN_TEST(test_r_first_boot_without_writable_store_closes_nothing);
    RUN_TEST(test_r_erased_blob_closes_nothing);
    RUN_TEST(test_r_wrong_size_blob_closes_nothing);
    RUN_TEST(test_r_erased_nvs_stays_refused_until_reset);
    RUN_TEST(test_r_failed_writes_are_spaced);
    RUN_TEST(test_r_isolated_hard_reading_cuts_without_latching);
    RUN_TEST(test_r_confirmed_hard_reading_latches);
    RUN_TEST(test_r_stale_command_is_refused_except_off);
    RUN_TEST(test_r_reboot_before_the_write_keeps_the_delay);
    RUN_TEST(test_r_rint_reservation_expires);
    RUN_TEST(test_r_hard_fault_cuts_even_without_the_state_mutex);
    RUN_TEST(test_r_state_follows_the_output_without_the_mutex);
    RUN_TEST(test_r_latched_channel_marked_connected_is_cut);
    RUN_TEST(test_r_unmeasured_conducting_channel_blocks_closing);
    RUN_TEST(test_r_rint_load_transfer_is_capped);
    RUN_TEST(test_r_counter_clears_after_a_stable_period);
    RUN_TEST(test_r_group_unlock_lifts_only_cleared_causes);
    RUN_TEST(test_p_startup_under_load_closes_the_group_without_latching);
    RUN_TEST(test_p_largest_group_closes_on_the_first_cycle);
    RUN_TEST(test_p_tie_takes_the_highest_group);
    RUN_TEST(test_p_lone_first_channel_is_not_the_reference);
    RUN_TEST(test_p_block_closure_has_no_delay_between_writes);
    RUN_TEST(test_p_failed_block_write_cuts_that_board);
    RUN_TEST(test_p_block_write_never_recloses_a_pending_off);
    RUN_TEST(test_p_join_within_the_window_only);
    RUN_TEST(test_p_several_channels_may_join_in_one_cycle);
    RUN_TEST(test_p_bus_estimate_subtracts_the_downstream_drop);
    RUN_TEST(test_p_in_service_imbalance_keeps_one_volt);
    RUN_TEST(test_p_load_just_below_fleet_capacity_stays_closed);
    RUN_TEST(test_p_fleet_overload_opens_all_with_one_latch);
    RUN_TEST(test_p_overload_ack_refused_while_current_remains);
    RUN_TEST(test_p_one_bad_channel_is_not_a_fleet_overload);
    RUN_TEST(test_p_voltage_fault_is_still_latched_during_an_overload);
    RUN_TEST(test_p_isolated_overload_reading_does_not_latch);
    RUN_TEST(test_p_single_connected_channel_follows_the_channel_rules);
    RUN_TEST(test_p_two_channels_around_the_fleet_limit);
    RUN_TEST(test_p_circulating_current_is_not_a_fleet_overload);
    RUN_TEST(test_s_staggered_cuts_never_close_a_lone_channel);
    RUN_TEST(test_s_manual_on_on_an_empty_bus_waits_too);
    RUN_TEST(test_s_rint_channel_is_not_reclosed_alone);
    RUN_TEST(test_s_failed_off_on_an_open_channel_does_not_rearm_the_delay);
    RUN_TEST(test_s_overload_opens_every_board_before_any_led);
    RUN_TEST(test_s_no_wait_between_two_cuts);
    RUN_TEST(test_s_hard_faults_are_cut_first);
    RUN_TEST(test_s_cuts_leaving_too_few_channels_are_a_fleet_overload);
    RUN_TEST(test_s_unconfirmed_overload_still_judges_each_channel);
    RUN_TEST(test_s_second_unconfirmed_overload_within_a_minute_latches);
    RUN_TEST(test_s_reclosure_after_an_overload_is_not_counted);
    RUN_TEST(test_s_opposite_sign_hard_fault_latches_during_an_overload);
    RUN_TEST(test_s_reset_store_keeps_latches_that_are_readable_again);
    RUN_TEST(test_s_removed_board_costs_one_attempt_per_channel);
    RUN_TEST(test_s_joiners_fit_in_one_window);
    RUN_TEST(test_s_initial_states_before_the_first_cycle);
    RUN_TEST(test_t_manual_on_lets_the_group_close);
    RUN_TEST(test_t_rint_close_lets_the_group_close);
    RUN_TEST(test_t_end_of_discharge_opens_without_latching);
    RUN_TEST(test_t_ack_forgets_the_previous_suspicion);
    RUN_TEST(test_t_most_loaded_channel_is_published);
    RUN_TEST(test_t_failed_all_off_on_one_board_is_tracked_and_retried);
    RUN_TEST(test_t_channel_is_set_aside_after_three_unconfirmed_closures);
    RUN_TEST(test_t_empty_bus_waits_for_a_delayed_channel_still_out_of_range);
    RUN_TEST(test_u_pending_on_reports_its_real_result);
    RUN_TEST(test_u_pending_on_does_not_persist_the_lift);
    RUN_TEST(test_u_pending_on_beyond_the_bound_restores_the_stop);
    RUN_TEST(test_u_off_cancels_a_pending_on);
    RUN_TEST(test_u_failed_on_does_not_create_a_stop);
    RUN_TEST(test_u_second_on_answers_the_first_ticket);
    RUN_TEST(test_u_rint_measure_stays_valid_when_the_group_takes_over);
    RUN_TEST(test_u_soh_window_restarts_after_sixty_seconds);
    RUN_TEST(test_u_soh_first_variation_is_between_two_samples);
}
