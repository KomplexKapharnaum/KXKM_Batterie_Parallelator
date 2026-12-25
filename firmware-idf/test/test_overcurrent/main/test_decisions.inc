/*
 * Fin de charge, marche forcée, cause des verrous, sous-tension confirmée et
 * mise en charge du parc. Inclus par test_overcurrent.cpp après les profils.
 */

static const int OVN = BMU_OVERVOLTAGE_CONFIRM_CYCLES;
static const double ABS_V = BMU_ABS_MAX_VOLTAGE_MV / 1000.0;

/* ── Fin de charge ────────────────────────────────────────────────── */
static void charger_on_channel0(void)
{
    setUp();
    alone();
    boot_connected();
    set_v(0, MAX_V + VBUS_LSB_V);
}

void test_d_short_overvoltage_cuts_without_error(void)
{
    charger_on_channel0();
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_EQUAL(BMU_CUT_OVERVOLTAGE, prot.cut_cause[0]);
    ticks(OVN - 2); /* OVN - 1 lectures au total */
    TEST_ASSERT_FALSE(prot.error_latched[0]);
    set_v(0, MAX_V - 0.1);
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false); /* délai habituel */
    later();
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_EQUAL(2, prot.nb_switch[0]);
}

void test_d_persistent_overvoltage_latches(void)
{
    charger_on_channel0();
    ticks(OVN - 1);
    TEST_ASSERT_FALSE_MESSAGE(prot.error_latched[0], "verrou trop tôt");
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);
    TEST_ASSERT_EQUAL(BMU_CUT_OVERVOLTAGE, prot.error_cause[0]);
}

/* Une lecture sous le seuil, ou ratée, rompt la suite. */
void test_d_overvoltage_count_must_be_consecutive(void)
{
    for (int missed = 0; missed < 2; missed++) {
        charger_on_channel0();
        for (int k = 0; k < 3; k++) {
            ticks(OVN - 1);
            if (missed) {
                chip[0].read_errors = 1;
                chip[0].read_error = ESP_FAIL;
                tick();
            } else {
                set_v(0, MAX_V);
                tick();
                set_v(0, MAX_V + VBUS_LSB_V);
            }
        }
        TEST_ASSERT_FALSE(prot.error_latched[0]);
    }
}

/* Des cycles rattrapés en rafale ne valent pas une seconde. */
void test_d_overvoltage_needs_its_duration(void)
{
    charger_on_channel0();
    prot.task_period_ms = 200;
    ticks(3 * OVN);
    TEST_ASSERT_FALSE(prot.error_latched[0]);
    spaced(1);
    TEST_ASSERT_FALSE(prot.error_latched[0]);
    spaced(OVN);
    TEST_ASSERT_TRUE(prot.error_latched[0]);

    charger_on_channel0();
    prot.task_period_ms = 200;
    tick();
    spaced(OVN - 2);
    TEST_ASSERT_FALSE(prot.error_latched[0]);
    spaced(1);
    TEST_ASSERT_TRUE(prot.error_latched[0]);
}

void test_d_above_the_absolute_limit_latches_at_once(void)
{
    charger_on_channel0();
    set_v(0, ABS_V + VBUS_LSB_V);
    tick();
    expect_channel(0, BMU_STATE_ERROR, false);

    charger_on_channel0();
    set_v(0, ABS_V);
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_FALSE(prot.error_latched[0]);
}

/* ── Marche forcée ────────────────────────────────────────────────── */
/* Voies 0 et 1 commandées fermées, voie 2 passante hors commande. */
static void two_closed_one_stray(double stray_a)
{
    setUp();
    chip[3].bus_v = 0.0;
    boot();
    ticks(3);
    open_and_settle(2);
    chip[2].current_a = stray_a;
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[2]);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

void test_d_overload_is_judged_on_commanded_channels_only(void)
{
    two_closed_one_stray(0.6);
    chip[0].current_a = 10.2;
    chip[1].current_a = 8.5; /* 18,7 A : une seule voie restante n'en porte que 10 */
    tick();
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0) || mosfet_on(1), "surcharge non jugée");
    TEST_ASSERT_TRUE(prot.overload_seen);

    two_closed_one_stray(0.6);
    chip[0].current_a = 9.9;
    chip[1].current_a = 9.9;
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

void test_d_forced_channel_is_never_latched_on_current(void)
{
    forced_channel0(ERROR_A + 1.0);
    spaced(3 * N);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    TEST_ASSERT_FALSE(prot.error_latched[0]);
    TEST_ASSERT_NOT_EQUAL(BMU_STATE_ERROR, bmu_protection_get_state(&prot, 0));
    set_v(0, ABS_V + 0.1); /* la tension reste jugée */
    tick();
    TEST_ASSERT_TRUE(prot.error_latched[0]);
    TEST_ASSERT_EQUAL(BMU_CUT_OVERVOLTAGE, prot.error_cause[0]);
}

void test_d_forced_channel_stops_every_automatic_closure(void)
{
    two_closed_one_stray(0.6);
    wire_queues();
    set_v(0, MIN_V - 0.1);
    tick();
    set_v(0, 27.0);
    fake_us += 3000 * 1000LL;
    set_v(1, MIN_V - 0.1);
    tick();
    set_v(1, 27.0);
    later();
    ticks(20);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0) || mosfet_on(1), "refermeture automatique");
    TEST_ASSERT_FALSE(bmu_protection_may_close(&prot, 0));
    chip[2].current_a = 0.0; /* cavalier retiré */
    spaced(N + 1);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

void test_d_manual_on_is_allowed_during_a_forced_channel(void)
{
    two_closed_one_stray(0.6);
    set_v(0, MIN_V - 0.1);
    tick();
    set_v(0, 27.0);
    later();
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* R_int ouvrirait une voie qu'elle ne pourrait pas refermer. */
void test_d_no_rint_reclosure_during_a_forced_channel(void)
{
    two_closed_one_stray(0.6);
    wire_queues();
    uint32_t ticket = 0;
    esp_err_t result = ESP_OK;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_OPEN, 0, false, &ticket));
    tick();
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, result);
    TEST_ASSERT_TRUE(mosfet_on(0));

    /* Passante détectée pendant la mesure : pas de refermeture */
    setUp();
    chip[3].bus_v = 0.0;
    boot();
    ticks(3);
    open_and_settle(2);
    wire_queues();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_OPEN, 0, false, &ticket));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    chip[2].current_a = 0.6;
    spaced(N);
    later();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_CLOSE, 0, true, &ticket));
    ticks(3);
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_NOT_EQUAL(ESP_OK, result);
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Aucune voie commandée fermée : un ON manuel attend le groupe comme sur un bus
 * ouvert, et ne ferme que les voies demandées. */
void test_d_no_commanded_channel_still_waits_for_the_group(void)
{
    all_cut_with_spread_dates();
    later();
    for (int i = 0; i < NB_BAT; i++) set_v(i, MIN_V - 0.1);
    tick();
    for (int i = 0; i < NB_BAT; i++) set_v(i, 27.0);
    chip[3].current_a = 0.6;
    fake_us += 1000 * 1000LL;
    prot.cut_time_ms[2] = fake_us / 1000; /* voie 2 encore en délai */
    prot.cut_time_ms[0] = prot.cut_time_ms[1] = 0;
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[3]);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_FALSE(mosfet_on(0));
    later();
    ticks(2);
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(1) || mosfet_on(2), "voie non demandée fermée");
}

/* La voie passante peut s'écarter du bus : les voies commandées priment. */
void test_d_commanded_channels_give_the_reference(void)
{
    two_closed_one_stray(0.6);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 1, false));
    later();
    set_v(0, 26.0);
    set_v(2, 27.0);
    set_v(1, 26.9); /* proche de la moyenne 26,5, loin du bus 26,0 */
    tick();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_web_switch(&prot, 1, true));
    TEST_ASSERT_FALSE(mosfet_on(1));
    set_v(1, 25.6);
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 1, true));
    TEST_ASSERT_TRUE(mosfet_on(1));
}

/* Un capteur calibré trop court reste un défaut, même voie ouverte. */
void test_d_short_sensor_scale_still_latches_an_open_channel(void)
{
    alone();
    boot();
    ina[0].current_lsb = (float)(ERROR_A / 32767.0 / 2.0);
    tick();
    TEST_ASSERT_TRUE(prot.error_latched[0]);
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* ── Cause propre au verrou ───────────────────────────────────────── */
void test_d_error_on_an_open_channel_has_its_own_cause(void)
{
    pair();
    boot_connected();
    chip[0].current_a = LIMIT_A + 0.1;
    chip[1].current_a = -1.0; /* courant net sous la capacité d'une voie */
    tick();
    TEST_ASSERT_EQUAL(BMU_CUT_OVERCURRENT, prot.cut_cause[0]);
    chip[1].current_a = 0.0;
    chip[0].current_a = 0.0;
    set_v(0, ABS_V + 0.1);
    tick();
    TEST_ASSERT_TRUE(prot.error_latched[0]);
    TEST_ASSERT_EQUAL(BMU_CUT_OVERVOLTAGE, prot.error_cause[0]);
    ui_channel_t c = ui_open_channel();
    c.state = BMU_STATE_ERROR;
    c.error_latched = true;
    c.v_in_range = false;
    c.last_cut = prot.cut_cause[0];
    c.error_cause = prot.error_cause[0];
    TEST_ASSERT_EQUAL_STRING("Coupee : surtension", ui_channel_view(&c).cause);

    set_v(0, 27.0);
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_ack_error(&prot, 0));
    TEST_ASSERT_EQUAL(BMU_CUT_NONE, prot.error_cause[0]);
}

/* ── Sous-tension confirmée par relecture ─────────────────────────── */
static void low_reading_ends(void)
{
    set_v(0, 27.0);
    preempt_hook = NULL;
}

void test_d_isolated_low_reading_does_not_need_the_return(void)
{
    alone();
    boot_connected();
    set_v(0, MIN_V - 0.1);
    preempt_hook = low_reading_ends;
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_EQUAL(BMU_CUT_UNDERVOLTAGE, prot.cut_cause[0]);
    TEST_ASSERT_FALSE(prot.return_required[0]);
    set_v(0, MIN_V + 0.5);
    later();
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

/* ── Mise en charge du parc ───────────────────────────────────────── */
static void fleet_discharged(void)
{
    setUp();
    pair();
    boot_connected();
    wire_queues();
    set_v(0, MIN_V - 0.1);
    set_v(1, MIN_V - 0.1);
    tick();
    set_v(0, MIN_V + 0.5);
    set_v(1, MIN_V + 0.6);
    tick(); /* tensions remontées, mesurées */
}

static esp_err_t charge(int *count)
{
    uint32_t ticket = 0;
    esp_err_t result = ESP_FAIL;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_CHARGE_FLEET, 0, true, &ticket));
    tick();
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_TRUE(bmu_protection_get_count(&prot, ticket, count));
    return result;
}

void test_d_charge_closes_the_group_together(void)
{
    fleet_discharged();
    later();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(0) || mosfet_on(1));
    int count = -1;
    close_writes = 0;
    TEST_ASSERT_EQUAL(ESP_OK, charge(&count));
    TEST_ASSERT_EQUAL(2, count);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
    TEST_ASSERT_EQUAL_MESSAGE(1, close_writes, "une seule écriture pour le groupe");
    TEST_ASSERT_EQUAL(1, prot.nb_switch[0]); /* comme un ON manuel : non comptée */
    set_v(0, MIN_V - 0.1);
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(prot.return_required[0]);
}

void test_d_charge_keeps_the_delay(void)
{
    fleet_discharged();
    int count = -1;
    TEST_ASSERT_EQUAL(ESP_OK, charge(&count));
    TEST_ASSERT_EQUAL(2, count);
    TEST_ASSERT_FALSE(mosfet_on(0) || mosfet_on(1));
    later();
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
}

void test_d_charge_refused_when_nothing_is_concerned(void)
{
    int count = -1;
    pair();
    boot_connected();
    wire_queues();
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, charge(&count));
    TEST_ASSERT_EQUAL(0, count);

    fleet_discharged(); /* arrêt opérateur, et sous la coupure basse */
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    set_v(1, MIN_V - 0.1);
    later();
    tick();
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, charge(&count));
    TEST_ASSERT_TRUE(prot.return_required[0] && prot.return_required[1]);
    TEST_ASSERT_FALSE(mosfet_on(0) || mosfet_on(1));
}

void test_d_charge_keeps_the_other_rules(void)
{
    int count = -1;
    fleet_discharged();
    later();
    tick();
    prot.fleet_overload = true;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, charge(&count));
    prot.fleet_overload = false;
    prot.store_ok = false;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, charge(&count));
    prot.store_ok = true;
    TEST_ASSERT_TRUE(prot.return_required[0] && prot.return_required[1]);

    set_v(1, MIN_V + 1.6); /* hors de la fenêtre de 500 mV */
    tick();
    TEST_ASSERT_EQUAL(ESP_OK, charge(&count));
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0) != mosfet_on(1), "1,1 V d'écart");
}

void test_d_charge_is_allowed_during_a_forced_channel(void)
{
    two_closed_one_stray(0.6);
    wire_queues();
    set_v(0, MIN_V - 0.1);
    set_v(1, MIN_V - 0.1);
    tick();
    set_v(0, MIN_V + 0.5);
    set_v(1, MIN_V + 0.6);
    set_v(2, MIN_V + 0.6);
    tick();
    int count = -1;
    TEST_ASSERT_EQUAL(ESP_OK, charge(&count)); /* délai en cours */
    TEST_ASSERT_EQUAL(2, count);
    TEST_ASSERT_FALSE(mosfet_on(0) || mosfet_on(1));
    later();
    spaced(1);
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
    /* la commande est consommée : la coupure suivante ne se referme pas */
    set_v(0, 23.0);
    tick();
    set_v(0, 27.0);
    set_v(1, 27.0);
    later();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(0));
}

void test_d_charge_text(void)
{
    char text[48];
    ui_charge_done_text(3, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("Voies concernees : 3", text);
}

/* ── Fiche d'une voie ─────────────────────────────────────────────── */
void test_d_screen_says_the_channel_is_forced(void)
{
    ui_channel_t c = ui_open_channel();
    c.stray = c.auto_suspended = true;
    TEST_ASSERT_EQUAL_STRING("PASSANTE", ui_channel_view(&c).etat);
    TEST_ASSERT_EQUAL_STRING("Hors commande : marche forcee ou MOSFET", ui_channel_view(&c).cause);
    c.operator_off = true; /* un arrêt ne l'ouvre pas */
    TEST_ASSERT_EQUAL_STRING("PASSANTE", ui_channel_view(&c).etat);
    c.operator_off = false;
    c.error_latched = true;
    c.error_cause = BMU_CUT_OVERVOLTAGE;
    TEST_ASSERT_EQUAL_STRING("ERR PASSANTE", ui_channel_view(&c).etat);
    TEST_ASSERT_EQUAL_STRING("Coupee : surtension", ui_channel_view(&c).cause);
    TEST_ASSERT_EQUAL_INT(UI_ACTION_ACK, ui_channel_view(&c).action);

    c = ui_open_channel();
    TEST_ASSERT_EQUAL_STRING("En attente du groupe", ui_channel_view(&c).cause);
    c.auto_suspended = true;
    TEST_ASSERT_EQUAL_STRING("Auto suspendue : voie passante", ui_channel_view(&c).cause);
}

/* ── Acquittement d'une surcharge avec une carte en marche forcée ─── */
/* Surcharge verrouillée, tout ouvert, puis la voie 2 passe 12 A hors commande. */
static void overload_then_forced(void)
{
    boot_all_closed();
    unconfirmed_overload();
    later();
    ticks(2);
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = LIMIT_A + 0.5;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    for (int i = 0; i < NB_BAT; i++) chip[i].current_a = 0.0;
    later(); /* ouvertures confirmées, registres à jour */
    chip[2].current_a = 12.0;
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[2]);
}

void test_d_overload_ack_ignores_the_forced_channel(void)
{
    overload_then_forced();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_ack_overload(&prot));
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
}

void test_d_overload_ack_still_judges_the_commanded_channels(void)
{
    overload_then_forced();
    chip[0].current_a = LIMIT_A + 0.5; /* commandée, pas déclarée passante */
    tick();
    TEST_ASSERT_FALSE(prot.stray_current[0]);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_ack_overload(&prot));
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
}

/* ── Motif publié d'un refus (diagnostic, aucune décision) ────────── */
/* Voie 0 coupée par l'opérateur, délai passé, les autres fermées. */
static void refusal_bench(void)
{
    setUp();
    boot_all_closed();
    wire_queues();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    later();
    tick();
}

static void expect_refusal(bmu_cmd_type_t type, int idx, bool on, bmu_refusal_t cause,
                           int channel)
{
    uint32_t ticket = 0;
    bmu_refusal_t got = BMU_REFUSAL_NONE;
    uint8_t got_channel = 0;
    esp_err_t result = ESP_FAIL;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, type, (uint8_t)idx, on, &ticket));
    tick();
    TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
    TEST_ASSERT_TRUE(bmu_protection_get_refusal(&prot, ticket, &got, &got_channel));
    TEST_ASSERT_EQUAL_MESSAGE(cause == BMU_REFUSAL_NONE, result == ESP_OK, "résultat");
    TEST_ASSERT_EQUAL(cause, got);
    TEST_ASSERT_EQUAL_UINT8(channel, got_channel);
}

#define REFUSED_ON(setup, cause) do { refusal_bench(); setup; \
        expect_refusal(CMD_WEB_SWITCH, 0, true, cause, 0); \
        TEST_ASSERT_FALSE(mosfet_on(0)); } while (0)

void test_d_accepted_command_has_no_refusal(void)
{
    refusal_bench();
    expect_refusal(CMD_WEB_SWITCH, 0, true, BMU_REFUSAL_NONE, BMU_REFUSAL_NO_CHANNEL);
    TEST_ASSERT_TRUE(mosfet_on(0));
}

void test_d_every_reachable_refusal_is_named(void)
{
    REFUSED_ON(prot.error_latched[0] = true, BMU_REFUSAL_ERROR);
    REFUSED_ON(prot.locked[0] = true, BMU_REFUSAL_LOCKED);
    REFUSED_ON(prot.fleet_overload = true, BMU_REFUSAL_FLEET_OVERLOAD);
    REFUSED_ON(prot.store_ok = false, BMU_REFUSAL_STORE_LOST);
    REFUSED_ON(prot.close_fail[0] = BMU_CLOSE_FAIL_MAX, BMU_REFUSAL_SET_ASIDE);
    REFUSED_ON(prot.rint_open[0] = true, BMU_REFUSAL_RINT_BUSY);
    REFUSED_ON(prot.channel_hold[0] = true, BMU_REFUSAL_HOLD);
    REFUSED_ON(ina[1].ready = false, BMU_REFUSAL_TOPOLOGY);
    REFUSED_ON(prot.battery_voltages[0] = BMU_MIN_VOLTAGE_MV - 100, BMU_REFUSAL_VOLTAGE_RANGE);
    REFUSED_ON(prot.battery_currents[0] = (float)LIMIT_A + 1.0f, BMU_REFUSAL_CURRENT_RANGE);
    REFUSED_ON(prot.battery_voltages[0] = prot.battery_voltages[1] - 1000, BMU_REFUSAL_BUS_GAP);
    REFUSED_ON(prot.cut_time_ms[0] = fake_us / 1000, BMU_REFUSAL_RECONNECT_DELAY);
    REFUSED_ON(prot.meas_ok[0] = false, BMU_REFUSAL_UNKNOWN);
}

void test_d_refusal_cause_of_the_other_commands(void)
{
    refusal_bench();
    expect_refusal(CMD_CHARGE_FLEET, 0, true, BMU_REFUSAL_NOTHING_CONCERNED, 0xFF);
    expect_refusal(CMD_RESET_STORE, 0, false, BMU_REFUSAL_NOTHING_CONCERNED, 0xFF);
    expect_refusal(CMD_CONFIRM_BOARD_REMOVED, 0, false, BMU_REFUSAL_NOTHING_CONCERNED, 0);
    expect_refusal(CMD_WEB_SWITCH, 9, true, BMU_REFUSAL_INVALID_REQUEST, 9);
    prot.error_latched[2] = true;
    expect_refusal(CMD_RESET, 2, false, BMU_REFUSAL_ERROR, 2);
    prot.locked[1] = true;
    prot.battery_voltages[1] = BMU_MIN_VOLTAGE_MV - 100;
    expect_refusal(CMD_UNLOCK_ALL, 0, false, BMU_REFUSAL_VOLTAGE_RANGE, 1);

    refusal_bench();
    prot.fleet_overload = true;
    expect_refusal(CMD_CHARGE_FLEET, 0, true, BMU_REFUSAL_FLEET_OVERLOAD, 0xFF);
    refusal_bench();
    prot.store_ok = false;
    expect_refusal(CMD_CHARGE_FLEET, 0, true, BMU_REFUSAL_STORE_LOST, 0xFF);
    refusal_bench();
    expander.nack_writes = -1;
    expect_refusal(CMD_WEB_SWITCH, 1, false, BMU_REFUSAL_UNKNOWN, 1); /* OFF non confirmé */
}

static void run_decision_tests(void)
{
    RUN_TEST(test_d_short_overvoltage_cuts_without_error);
    RUN_TEST(test_d_persistent_overvoltage_latches);
    RUN_TEST(test_d_overvoltage_count_must_be_consecutive);
    RUN_TEST(test_d_overvoltage_needs_its_duration);
    RUN_TEST(test_d_above_the_absolute_limit_latches_at_once);
    RUN_TEST(test_d_overload_is_judged_on_commanded_channels_only);
    RUN_TEST(test_d_forced_channel_is_never_latched_on_current);
    RUN_TEST(test_d_forced_channel_stops_every_automatic_closure);
    RUN_TEST(test_d_manual_on_is_allowed_during_a_forced_channel);
    RUN_TEST(test_d_no_rint_reclosure_during_a_forced_channel);
    RUN_TEST(test_d_no_commanded_channel_still_waits_for_the_group);
    RUN_TEST(test_d_commanded_channels_give_the_reference);
    RUN_TEST(test_d_short_sensor_scale_still_latches_an_open_channel);
    RUN_TEST(test_d_error_on_an_open_channel_has_its_own_cause);
    RUN_TEST(test_d_isolated_low_reading_does_not_need_the_return);
    RUN_TEST(test_d_charge_closes_the_group_together);
    RUN_TEST(test_d_charge_keeps_the_delay);
    RUN_TEST(test_d_charge_refused_when_nothing_is_concerned);
    RUN_TEST(test_d_charge_keeps_the_other_rules);
    RUN_TEST(test_d_charge_is_allowed_during_a_forced_channel);
    RUN_TEST(test_d_charge_text);
    RUN_TEST(test_d_screen_says_the_channel_is_forced);
    RUN_TEST(test_d_overload_ack_ignores_the_forced_channel);
    RUN_TEST(test_d_overload_ack_still_judges_the_commanded_channels);
    RUN_TEST(test_d_accepted_command_has_no_refusal);
    RUN_TEST(test_d_every_reachable_refusal_is_named);
    RUN_TEST(test_d_refusal_cause_of_the_other_commands);
}
