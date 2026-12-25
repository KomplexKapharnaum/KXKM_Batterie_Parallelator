/*
 * Profils de chimie, seuil de retour après sous-tension et voie passante hors
 * commande. Inclus par test_overcurrent.cpp après la logique de protection.
 */

/* ── A. Profil compilé ────────────────────────────────────────────── */
void test_c_profile_thresholds(void)
{
#ifdef CONFIG_BMU_CHEMISTRY_LIFEPO4_8S
    const int max_mv = 29200, return_mv = 25600;
    const bmu_chemistry_t chem = BMU_CHEM_LIFEPO4_8S;
    const char *name = "LiFePO4 8S";
#else
    const int max_mv = 29400, return_mv = 25200;
    const bmu_chemistry_t chem = BMU_CHEM_LIION_7S;
    const char *name = "Li-ion 7S";
#endif
    TEST_ASSERT_EQUAL(24000, BMU_MIN_VOLTAGE_MV);
    TEST_ASSERT_EQUAL(max_mv, BMU_MAX_VOLTAGE_MV);
    TEST_ASSERT_EQUAL(return_mv, BMU_RETURN_VOLTAGE_MV);
    TEST_ASSERT_EQUAL_STRING(name, BMU_CHEMISTRY_NAME);

    boot();
    wire_queues();
    tick();
    bmu_snapshot_t snap;
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_EQUAL(chem, snap.chemistry);
}

/* La règle de fermeture au millivolt, sur la mesure retenue. */
static bool closable_at(float mv, bool return_required)
{
    prot.battery_voltages[0] = mv;
    prot.return_required[0] = return_required;
    return bmu_protection_may_close(&prot, 0);
}

void test_c_closing_bounds_to_the_millivolt(void)
{
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    later();
    tick();
    prot.operator_off[0] = false;

    TEST_ASSERT_FALSE(closable_at(BMU_MIN_VOLTAGE_MV - 1, false));
    TEST_ASSERT_TRUE(closable_at(BMU_MIN_VOLTAGE_MV, false));
    TEST_ASSERT_TRUE(closable_at(BMU_MIN_VOLTAGE_MV + 1, false));
    TEST_ASSERT_TRUE(closable_at(BMU_MAX_VOLTAGE_MV - 1, false));
    TEST_ASSERT_TRUE(closable_at(BMU_MAX_VOLTAGE_MV, false));
    TEST_ASSERT_FALSE(closable_at(BMU_MAX_VOLTAGE_MV + 1, false));
    TEST_ASSERT_FALSE(closable_at(BMU_RETURN_VOLTAGE_MV - 1, true));
    TEST_ASSERT_TRUE(closable_at(BMU_RETURN_VOLTAGE_MV, true));
    TEST_ASSERT_TRUE(closable_at(BMU_RETURN_VOLTAGE_MV + 1, true));
}

/* ── B. Seuil de retour ───────────────────────────────────────────── */
static void set_v(int idx, double volts) { chip[idx].bus_v = volts; }

static void cut_by_undervoltage(void)
{
    alone();
    boot_connected();
    set_v(0, MIN_V - 0.1);
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_EQUAL(BMU_CUT_UNDERVOLTAGE, prot.cut_cause[0]);
}

void test_c_undervoltage_returns_only_at_the_return_threshold(void)
{
    cut_by_undervoltage();
    set_v(0, RETURN_V - VBUS_LSB_V);
    later();
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "refermée sous le seuil de retour");
    TEST_ASSERT_FALSE(bmu_protection_may_close(&prot, 0));
    set_v(0, RETURN_V);
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_EQUAL(2, prot.nb_switch[0]); /* la reconnexion reste comptée */
}

/* Coupée pour une autre cause, la voie garde la plage simple. */
void test_c_other_cut_keeps_the_plain_range(void)
{
    alone();
    boot_connected();
    set_v(0, MIN_V + 0.5);
    tick();
    chip[0].current_a = LIMIT_A + 0.1;
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_EQUAL(BMU_CUT_OVERCURRENT, prot.cut_cause[0]);
    chip[0].current_a = 0.0;
    later();
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

/* Au démarrage la cause est inconnue : la plage simple suffit. */
void test_c_boot_below_return_closes(void)
{
    alone();
    set_v(0, MIN_V + 0.5);
    boot();
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_FALSE(prot.return_required[0]);
}

/* Voie ouverte mesurée sous le seuil bas : pas de coupure, pas de drapeau. */
void test_c_open_channel_below_min_does_not_need_the_return(void)
{
    alone();
    set_v(0, MIN_V - 0.5);
    boot();
    ticks(3);
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_FALSE(prot.return_required[0]);
    set_v(0, 24.5);
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
}

static void expect_recut_and_flagged(void)
{
    set_v(0, MIN_V - 0.1);
    tick();
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_TRUE(prot.return_required[0]);
    set_v(0, MIN_V + 0.5);
    later();
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "reconnexion automatique sous le retour");
}

/* ON manuel entre bas et retour, bus alimenté : mise en charge immédiate. */
void test_c_manual_on_below_return_charges_then_recuts(void)
{
    pair();
    boot_connected();
    set_v(0, MIN_V + 0.6);
    set_v(1, MIN_V + 0.6);
    ticks(2);
    set_v(0, MIN_V - 0.1);
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    set_v(0, MIN_V + 0.5);
    later();
    ticks(2);
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(mosfet_on(1));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_FALSE(prot.return_required[0]);
    expect_recut_and_flagged();
}

/* Même chose après un arrêt opérateur, sur bus ouvert (fermeture différée). */
void test_c_manual_on_below_return_on_an_empty_bus(void)
{
    cut_by_undervoltage();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    set_v(0, MIN_V + 0.5);
    later();
    tick();
    TEST_ASSERT_TRUE(prot.return_required[0]);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_web_switch(&prot, 0, true));
    ticks(2);
    expect_channel(0, BMU_STATE_CONNECTED, true);
    expect_recut_and_flagged();
}

/* Le ON manuel ne lève que le seuil de retour, pas les autres conditions. */
void test_c_manual_on_below_return_keeps_the_other_conditions(void)
{
    pair();
    boot_connected();
    set_v(0, MIN_V - 0.1);
    tick();
    set_v(0, MIN_V + 0.5); /* loin du bus, resté à 27 V */
    later();
    tick();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE_MESSAGE(prot.return_required[0], "drapeau levé par un ON refusé");
    set_v(0, MIN_V - 0.1);
    tick();
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, true));
    TEST_ASSERT_TRUE(prot.return_required[0]);
}

/* ON différé puis abandonné : la voie garde son exigence de retour. */
void test_c_dropped_pending_on_keeps_the_return_requirement(void)
{
    for (int by_off = 0; by_off < 2; by_off++) {
        setUp();
        pair();
        boot_connected();
        wire_queues();
        set_v(0, MIN_V - 0.1);
        tick();
        set_v(0, MIN_V + 0.5);
        later();
        set_v(1, MIN_V - 0.1);
        tick(); /* bus ouvert, la voie 1 attend son délai */
        set_v(1, MIN_V + 0.5);
        uint32_t ticket = 0;
        esp_err_t result = ESP_OK;
        TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_WEB_SWITCH, 0, true, &ticket));
        tick();
        TEST_ASSERT_FALSE_MESSAGE(bmu_protection_get_result(&prot, ticket, &result), "pas en attente");
        if (by_off) {
            TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
        } else {
            for (int k = 0; k < 3; k++) {
                fake_us += 4000 * 1000LL;
                prot.cut_time_ms[1] = fake_us / 1000;
                tick();
            }
            TEST_ASSERT_TRUE(bmu_protection_get_result(&prot, ticket, &result));
            TEST_ASSERT_NOT_EQUAL(ESP_OK, result);
        }
        TEST_ASSERT_TRUE_MESSAGE(prot.return_required[0], "exigence perdue");
        later();
        ticks(3);
        TEST_ASSERT_FALSE(mosfet_on(0));
    }
}

/* Capteur ou topologie changés : la batterie a pu changer, cause oubliée. */
void test_c_sensor_or_topology_change_clears_the_flag(void)
{
    cut_by_undervoltage();
    bmu_protection_channel_changed(&prot, 0);
    TEST_ASSERT_FALSE(prot.return_required[0]);
    TEST_ASSERT_EQUAL(BMU_CUT_NONE, prot.cut_cause[0]);

    setUp();
    cut_by_undervoltage();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_update_topology(&prot, 0, 0));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_update_topology(&prot, NB_BAT, 1));
    TEST_ASSERT_FALSE(prot.return_required[0]);
}

void test_c_largest_group_excludes_channels_below_return(void)
{
    const double v[NB_CHIP] = {27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0, 27.0};
    eight(v);
    run_cycles(2);
    expect_on_mask(0xFF);
    for (int i = 0; i < NB_CHIP; i++) set_v(i, MIN_V - 0.1);
    run_cycles(1);
    expect_on_mask(0x00);
    for (int i = 0; i < NB_CHIP; i++) set_v(i, i < 5 ? RETURN_V - 0.1 : RETURN_V + 0.2);
    later();
    run_cycles(3);
    expect_on_mask(0xE0);
}

/* ── Écran : attente de recharge et cause mémorisée ───────────────── */
static ui_channel_t ui_open_channel(void)
{
    ui_channel_t c = {};
    c.state = BMU_STATE_DISCONNECTED;
    c.store_ok = c.v_in_range = c.i_in_range = true;
    return c;
}

void test_c_screen_says_waiting_for_recharge(void)
{
    ui_channel_t c = ui_open_channel();
    TEST_ASSERT_EQUAL_STRING("En attente du groupe", ui_channel_view(&c).cause);
    c.waiting_return = true;
    TEST_ASSERT_EQUAL_STRING("Attente recharge (seuil de retour)", ui_channel_view(&c).cause);
    c.operator_off = true;
    TEST_ASSERT_EQUAL_STRING("Arret operateur", ui_channel_view(&c).cause);
}

void test_c_screen_shows_the_recorded_cause(void)
{
    ui_channel_t c = ui_open_channel();
    c.state = BMU_STATE_ERROR;
    c.error_latched = true;
    TEST_ASSERT_EQUAL_STRING("Defaut verrouille, cause non memorisee", ui_channel_view(&c).cause);
    c.last_cut = BMU_CUT_UNDERVOLTAGE; /* coupure antérieure sans rapport */
    c.error_cause = BMU_CUT_OVERVOLTAGE;
    TEST_ASSERT_EQUAL_STRING("Coupee : surtension", ui_channel_view(&c).cause);
    c.error_cause = BMU_CUT_OVERCURRENT;
    TEST_ASSERT_EQUAL_STRING("Coupee : surintensite", ui_channel_view(&c).cause);
}

/* Une voie qui n'atteindra le seuil de retour qu'après recharge ne fait
 * attendre les autres que le temps de son délai. */
void test_c_empty_bus_wait_stays_bounded(void)
{
    all_cut_with_spread_dates();
    /* 0,4 V d'écart : la fenêtre de fermeture seule ne l'écarterait pas */
    for (int i = 0; i < 3; i++) set_v(i, RETURN_V + 0.2);
    set_v(3, RETURN_V - 0.2);
    tick();
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE_MESSAGE(mosfet_on(i), "délai de la voie 4");
    later();
    ticks(2);
    for (int i = 0; i < 3; i++) TEST_ASSERT_TRUE(mosfet_on(i));
    TEST_ASSERT_FALSE(mosfet_on(3));
    ticks(20);
    TEST_ASSERT_FALSE(mosfet_on(3));
}

/* La refermeture après R_int d'une voie en service reste à la plage simple. */
void test_c_rint_reclose_in_service_below_return(void)
{
    pair();
    boot_connected();
    set_v(0, MIN_V + 0.6);
    set_v(1, MIN_V + 0.6);
    ticks(2);
    wire_queues();
    uint32_t ticket;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_OPEN, 0, false, &ticket));
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    later();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_CLOSE, 0, true, &ticket));
    tick();
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* ── Cause de la dernière coupure ─────────────────────────────────── */
static void expect_cause(int idx, bmu_cut_cause_t cause)
{
    bmu_snapshot_t snap;
    bmu_protection_publish_snapshot(&prot);
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_EQUAL(cause, snap.battery[idx].cut_cause);
}

static void four_closed_with_queue(void)
{
    setUp();
    boot_all_closed();
    wire_queues();
}

void test_c_every_cut_records_its_cause(void)
{
    four_closed_with_queue();
    expect_cause(0, BMU_CUT_NONE);
    set_v(0, MAX_V + 0.1);
    tick();
    expect_cause(0, BMU_CUT_OVERVOLTAGE);

    four_closed_with_queue();
    chip[0].current_a = ERROR_A + 0.1;
    tick();
    expect_cause(0, BMU_CUT_OVERCURRENT);

    four_closed_with_queue();
    set_v(0, 25.9);
    ticks(BMU_IMBALANCE_CONFIRM_CYCLES);
    expect_cause(0, BMU_CUT_IMBALANCE);

    four_closed_with_queue();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    tick();
    expect_cause(0, BMU_CUT_OPERATOR);

    four_closed_with_queue();
    bmu_protection_set_channel_hold(&prot, 0, true);
    tick();
    expect_cause(0, BMU_CUT_HOLD);
    expect_cause(1, BMU_CUT_NONE);

    four_closed_with_queue();
    chip[0].read_errors = 1000;
    chip[0].read_error = ESP_FAIL;
    ticks(4);
    expect_cause(0, BMU_CUT_SENSOR);

    four_closed_with_queue();
    ina[3].ready = false;
    tick();
    expect_cause(0, BMU_CUT_TOPOLOGY);
    expect_cause(3, BMU_CUT_SENSOR);

    four_closed_with_queue();
    fleet_load_a = NB_BAT * LIMIT_A + 1.0;
    tick();
    fleet_load_a = 0.0;
    expect_cause(0, BMU_CUT_FLEET_OVERLOAD);
}

/* Une tension non retenue (parasite) ne donne pas la cause, et n'exige pas le
 * seuil de retour. */
void test_c_rejected_voltage_is_not_an_undervoltage(void)
{
    four_closed_with_queue();
    set_v(0, 15.0);
    chip[0].current_a = LIMIT_A + 0.1;
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    expect_cause(0, BMU_CUT_OVERCURRENT);
    TEST_ASSERT_FALSE(prot.return_required[0]);
}

/* Un OFF en échec rejoué ensuite ne change pas la cause d'origine. */
void test_c_retried_off_keeps_the_first_cause(void)
{
    alone();
    boot_connected();
    wire_queues();
    expander.nack_writes = 2;
    set_v(0, MIN_V - 0.1);
    tick();
    bmu_protection_set_channel_hold(&prot, 0, true);
    tick();
    TEST_ASSERT_FALSE(mosfet_on(0));
    expect_cause(0, BMU_CUT_UNDERVOLTAGE);
}

/* ── C. Voie passante hors commande ───────────────────────────────── */

/* Cycles espacés comme la tâche réelle (200 ms). */
static void spaced(int n)
{
    for (int k = 0; k < n; k++) {
        fake_us += 200 * 1000LL;
        tick();
    }
}

/* Ouverture confirmée de la voie, registres de courant à jour. */
static void open_and_settle(int idx)
{
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, idx, false));
    fake_us += 1000 * 1000LL;
}

static void forced_channel0(double amps)
{
    setUp();
    alone();
    boot_connected();
    open_and_settle(0);
    chip[0].current_a = amps;
}

static const int N = BMU_STRAY_CONFIRM_CYCLES;
static const double STRAY_A = BMU_STRAY_CURRENT_MA / 1000.0;
static const double RELEASE_A = BMU_STRAY_RELEASE_MA / 1000.0;

void test_m_stray_after_n_cycles_not_before(void)
{
    const double amps[] = {STRAY_A + 0.01, -(STRAY_A + 0.01)};
    for (double a : amps) {
        forced_channel0(a);
        spaced(N - 1);
        TEST_ASSERT_FALSE(prot.stray_current[0]);
        spaced(1);
        TEST_ASSERT_TRUE(prot.stray_current[0]);
    }
    forced_channel0(STRAY_A - 0.01);
    spaced(4 * N);
    TEST_ASSERT_FALSE(prot.stray_current[0]);
    for (int k = 0; k < 2 * N; k++) { /* non consécutifs */
        chip[0].current_a = (k % (N - 1)) ? 1.0 : 0.0;
        spaced(1);
        TEST_ASSERT_FALSE(prot.stray_current[0]);
    }
}

void test_m_stray_release_has_hysteresis(void)
{
    forced_channel0(1.0);
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    chip[0].current_a = RELEASE_A + 0.01; /* sous la détection, pas sous le retour */
    spaced(3 * N);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    chip[0].current_a = RELEASE_A - 0.01;
    spaced(3 * N); /* l'alerte ne retombe plus seule */
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_end_forced(&prot));
    TEST_ASSERT_FALSE(prot.stray_current[0]);
}

/* Juste après l'ouverture, le registre date encore d'avant. */
void test_m_no_stray_right_after_an_opening(void)
{
    alone();
    boot_connected();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    chip[0].current_a = 1.0;
    ticks(3 * N);
    TEST_ASSERT_FALSE(prot.stray_current[0]);
    fake_us += (BMU_STRAY_SETTLE_MS - 1) * 1000LL;
    ticks(3 * N);
    TEST_ASSERT_FALSE(prot.stray_current[0]);
    fake_us += 1000LL;
    ticks(N);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
}

void test_m_no_stray_during_or_after_rint(void)
{
    pair();
    boot_connected();
    wire_queues();
    chip[0].current_a = chip[1].current_a = 1.0;
    uint32_t ticket;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_OPEN, 0, false, &ticket));
    spaced(4 * N);
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_FALSE(prot.stray_current[0]);
    later();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_post(&prot, CMD_RINT_CLOSE, 0, true, &ticket));
    spaced(4 * N);
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_FALSE(prot.stray_current[0]);
    TEST_ASSERT_FALSE(prot.stray_current[1]);
}

void test_m_unconfirmed_off_is_not_a_stray(void)
{
    alone();
    boot_connected();
    expander.nack_writes = -1;
    bmu_protection_web_switch(&prot, 0, false);
    chip[0].current_a = 1.0;
    spaced(4 * N);
    TEST_ASSERT_TRUE(prot.off_unconfirmed[0]);
    TEST_ASSERT_FALSE(prot.stray_current[0]);
}

/* L'alerte seule ne coupe ni ne verrouille rien, mais suspend les fermetures
 * automatiques. */
void test_m_detection_alone_changes_nothing(void)
{
    boot_all_closed();
    open_and_settle(0);
    tick(); /* écriture de l'arrêt */
    chip[0].current_a = 2.0;
    const int writes = expander.writes, stores = nvs_writes;
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    spaced(3 * N);
    TEST_ASSERT_EQUAL(writes, expander.writes);
    TEST_ASSERT_EQUAL(stores, nvs_writes);
    expect_channel(0, BMU_STATE_DISCONNECTED, false);
    TEST_ASSERT_FALSE(prot.error_latched[0] || prot.locked[0]);
    TEST_ASSERT_EQUAL(1, prot.nb_switch[0]);
    for (int i = 1; i < NB_BAT; i++) expect_channel(i, BMU_STATE_CONNECTED, true);
    set_v(1, MIN_V - 0.1);
    tick();
    set_v(1, 27.0);
    later();
    ticks(2);
    expect_channel(1, BMU_STATE_DISCONNECTED, false);
}

/* La voie passante est sur le bus : elle en donne la tension. */
void test_m_stray_counts_on_the_bus(void)
{
    forced_channel0(1.0);
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    set_v(1, 28.0);
    later();
    ticks(3);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(1), "1 V au-dessus de la voie forcée");
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 1, true));
    set_v(1, 27.3);
    ticks(2);
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(1), "fermeture automatique");
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FINISHED, bmu_protection_web_switch(&prot, 1, true));
    tick();
    TEST_ASSERT_TRUE(mosfet_on(1));
}

/* Lecture ratée, capteur muet ou carte perdue : une mesure absente ne lève
 * jamais l'alerte. */
void test_m_stray_needs_a_sensor_and_a_board(void)
{
    forced_channel0(1.0);
    spaced(N);
    chip[0].read_errors = 1;
    chip[0].read_error = ESP_FAIL;
    spaced(1);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    chip[0].read_errors = 1000;
    spaced(6);
    TEST_ASSERT_TRUE(prot.stray_current[0]);

    setUp();
    connected2();
    open_and_settle(4);
    chip[4].current_a = 1.0;
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[4]);
    tca_on_bus[1] = false;
    scans(3);
    spaced(1);
    TEST_ASSERT_TRUE(tca2[1].lost);
    TEST_ASSERT_TRUE(prot.stray_current[4]);
}

/* Trois voies, la troisième forcée à 13 A : ni son courant ni sa capacité ne
 * comptent. */
void test_m_stray_current_stays_out_of_the_overload_decision(void)
{
    chip[3].bus_v = 0.0;
    boot();
    ticks(3);
    open_and_settle(2);
    chip[2].current_a = 13.0;
    chip[0].current_a = chip[1].current_a = 1.0;
    spaced(N);
    TEST_ASSERT_TRUE(prot.stray_current[2]);
    chip[0].current_a = chip[1].current_a = 9.0; /* 18 A pour 2 voies à 10 A */
    tick();
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
    TEST_ASSERT_TRUE(mosfet_on(0) && mosfet_on(1));
    chip[0].current_a = chip[1].current_a = 10.2;
    tick();
    TEST_ASSERT_TRUE(bmu_protection_fleet_overload(&prot));
    TEST_ASSERT_FALSE(mosfet_on(0) || mosfet_on(1));
    TEST_ASSERT_TRUE(prot.stray_current[2]);
    TEST_ASSERT_FALSE(prot.error_latched[2] || prot.locked[2]);
}

/* Aucune voie commandée fermée : rien à ouvrir, pas de verrou de parc. */
void test_m_strays_alone_do_not_latch_a_fleet_overload(void)
{
    pair();
    boot_connected();
    open_and_settle(0);
    open_and_settle(1);
    chip[0].current_a = chip[1].current_a = 13.0;
    spaced(3 * N);
    TEST_ASSERT_TRUE(prot.stray_current[0] && prot.stray_current[1]);
    TEST_ASSERT_FALSE(bmu_protection_fleet_overload(&prot));
}

void test_m_stray_is_published_and_cleared_on_change(void)
{
    forced_channel0(1.0);
    wire_queues();
    spaced(N);
    bmu_snapshot_t snap;
    TEST_ASSERT_TRUE(xQueueReceive(q_disp, &snap, 0));
    TEST_ASSERT_TRUE(snap.battery[0].stray_current);
    TEST_ASSERT_FALSE(snap.battery[1].stray_current);
    prot.return_required[0] = true;
    bmu_protection_channel_changed(&prot, 0);
    TEST_ASSERT_TRUE(prot.stray_current[0]);
    TEST_ASSERT_FALSE(prot.return_required[0]);
}

void test_m_banner_lists_the_stray_channels(void)
{
    ui_fleet_t f = {};
    f.store_ok = true;
    char text[256];
    TEST_ASSERT_FALSE(ui_banner_text(&f, text, sizeof(text)));
    f.stray_channels = (1u << 0) | (1u << 4) | (1u << 15);
    TEST_ASSERT_TRUE(ui_banner_text(&f, text, sizeof(text)));
    TEST_ASSERT_EQUAL_STRING(
        "Voie passante hors commande : marche forcee ou MOSFET\nVoies 1 5 16", text);
}

static void run_chemistry_stray_tests(void)
{
    RUN_TEST(test_c_profile_thresholds);
    RUN_TEST(test_c_closing_bounds_to_the_millivolt);
    RUN_TEST(test_c_undervoltage_returns_only_at_the_return_threshold);
    RUN_TEST(test_c_other_cut_keeps_the_plain_range);
    RUN_TEST(test_c_boot_below_return_closes);
    RUN_TEST(test_c_open_channel_below_min_does_not_need_the_return);
    RUN_TEST(test_c_manual_on_below_return_charges_then_recuts);
    RUN_TEST(test_c_manual_on_below_return_on_an_empty_bus);
    RUN_TEST(test_c_manual_on_below_return_keeps_the_other_conditions);
    RUN_TEST(test_c_dropped_pending_on_keeps_the_return_requirement);
    RUN_TEST(test_c_sensor_or_topology_change_clears_the_flag);
    RUN_TEST(test_c_largest_group_excludes_channels_below_return);
    RUN_TEST(test_c_screen_says_waiting_for_recharge);
    RUN_TEST(test_c_screen_shows_the_recorded_cause);
    RUN_TEST(test_c_empty_bus_wait_stays_bounded);
    RUN_TEST(test_c_rint_reclose_in_service_below_return);
    RUN_TEST(test_c_every_cut_records_its_cause);
    RUN_TEST(test_c_retried_off_keeps_the_first_cause);
    RUN_TEST(test_c_rejected_voltage_is_not_an_undervoltage);
    RUN_TEST(test_m_stray_after_n_cycles_not_before);
    RUN_TEST(test_m_stray_release_has_hysteresis);
    RUN_TEST(test_m_no_stray_right_after_an_opening);
    RUN_TEST(test_m_no_stray_during_or_after_rint);
    RUN_TEST(test_m_unconfirmed_off_is_not_a_stray);
    RUN_TEST(test_m_detection_alone_changes_nothing);
    RUN_TEST(test_m_stray_counts_on_the_bus);
    RUN_TEST(test_m_stray_needs_a_sensor_and_a_board);
    RUN_TEST(test_m_stray_current_stays_out_of_the_overload_decision);
    RUN_TEST(test_m_strays_alone_do_not_latch_a_fleet_overload);
    RUN_TEST(test_m_stray_is_published_and_cleared_on_change);
    RUN_TEST(test_m_banner_lists_the_stray_channels);
}
