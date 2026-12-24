/**
 * Test hôte de la chaîne de protection : compile les VRAIS bmu_ina237.cpp,
 * bmu_tca9535.cpp et bmu_protection.cpp. Seuls le matériel (puces INA237 et
 * TCA9535 simulées au niveau registre) et FreeRTOS/ESP-IDF sont remplacés.
 *
 * Modèle INA237 (TI SBOSA20A) : plages ±163,84 / ±40,96 mV (Table 8-1),
 * LSB shunt 5 / 1,25 µV, SHUNT_CAL = 819,2e6 × CURRENT_LSB × R (×4 si
 * ADCRANGE=1, Eq. 1), valeurs de reset (Tables 7-5, 7-6, 7-7).
 * CURRENT = VSHUNT × 4096 / SHUNT_CAL est déduit des Eq. 1-3 ; la fiche ne
 * dit pas ce que fait CURRENT en cas de dépassement, le modèle l'écrête.
 *
 * Des pannes d'écriture (NACK, valeur perdue ou altérée) sont injectées pour
 * vérifier la relecture, sur le bus matériel et sur le bus bit-bang.
 *
 * -DTEST_MAX_CURRENT_A=10.0f rejoue l'ancienne échelle : le test doit échouer.
 */
#include "unity.h"
#include "bmu_protection.h"
#include "bmu_balancer.h"
#include "bmu_i2c.h"
#include "bmu_rint.h"
#include <cmath>
#include <cstring>

#ifndef TEST_MAX_CURRENT_A
#ifdef INA237_CURRENT_FULL_SCALE_A
#define TEST_MAX_CURRENT_A INA237_CURRENT_FULL_SCALE_A  /* comme main.cpp */
#else
#define TEST_MAX_CURRENT_A 10.0f                        /* code d'origine */
#endif
#endif

#define NB_BAT  4
#define R_SHUNT 0.002   /* HOVB4026 / HOSS3920 2MR, schémas hardware/ */

/* ── Puces INA237 simulées ─────────────────────────────────────────── */
typedef struct {
    uint16_t config, adc_config, shunt_cal;
    double   current_a;
    double   bus_v;
    int      fault_reg;   /* registre dont l'écriture est fautive, -1 = aucun */
    int      fault;       /* FAULT_* */
    int      fault_count; /* nombre d'écritures fautives, -1 = toujours */
} fake_ina_t;
enum { FAULT_NACK, FAULT_LOST, FAULT_CORRUPT };
static fake_ina_t chip[NB_BAT];

typedef struct {
    uint8_t reg[8];       /* registres SCPS209, adresses 0x00-0x07 */
    int     nack_writes;  /* écritures à refuser, -1 = toutes */
    int     late_errors;  /* écritures appliquées mais signalées en échec */
    int     writes;       /* écritures acquittées ou non sur OUTPUT_PORT0 */
} fake_tca_t;
static fake_tca_t expander;

static void chip_reset(fake_ina_t *c)
{
    c->config     = 0x0000;
    c->adc_config = 0xFB68;
    c->shunt_cal  = 0x1000;
}

static int32_t clamp16(double v)
{
    if (v > 32767.0)  return 32767;
    if (v < -32768.0) return -32768;
    return (int32_t)lround(v);
}

static uint16_t chip_read(const fake_ina_t *c, uint8_t reg)
{
    const double lsb_v = (c->config & INA237_CONFIG_ADCRANGE_1) ? 1.25e-6 : 5e-6;
    const int32_t vshunt = clamp16(c->current_a * R_SHUNT / lsb_v);
    switch (reg) {
    case INA237_REG_CONFIG:          return c->config;
    case INA237_REG_ADC_CONFIG:      return c->adc_config;
    case INA237_REG_SHUNT_CAL:       return c->shunt_cal;
    case INA237_REG_VBUS:            return (uint16_t)lround(c->bus_v / 3.125e-3);
    case INA237_REG_CURRENT:
        return (uint16_t)(int16_t)(c->shunt_cal ? clamp16(vshunt * 4096.0 / c->shunt_cal) : 0);
    case INA237_REG_MANUFACTURER_ID: return INA237_MANUFACTURER_ID;
    case INA237_REG_DEVICE_ID:       return 0x2381;
    default:                         return 0;
    }
}

/* Le reset logiciel (CONFIG bit 15) n'est jamais fautif. */
static esp_err_t chip_write(fake_ina_t *c, uint8_t reg, uint16_t v)
{
    if (reg == INA237_REG_CONFIG && (v & INA237_CONFIG_RST)) {
        chip_reset(c);
        return ESP_OK;
    }
    if (reg == c->fault_reg && c->fault_count != 0) {
        if (c->fault_count > 0) c->fault_count--;
        if (c->fault == FAULT_NACK) return ESP_FAIL;
        if (c->fault == FAULT_LOST) return ESP_OK;
        v ^= 0x0001;
    }
    if (reg == INA237_REG_CONFIG) {
        c->config = v;
    } else if (reg == INA237_REG_ADC_CONFIG) {
        c->adc_config = v;
    } else if (reg == INA237_REG_SHUNT_CAL) {
        c->shunt_cal = v & 0x7FFF;
    }
    return ESP_OK;
}

static fake_ina_t *to_chip(i2c_master_dev_handle_t d) { return static_cast<fake_ina_t *>(d); }

esp_err_t bmu_i2c_add_device(i2c_master_bus_handle_t, uint8_t addr, i2c_master_dev_handle_t *dev)
{
    if (addr < 0x40 || addr >= 0x40 + NB_BAT) { *dev = NULL; return ESP_FAIL; }
    *dev = &chip[addr - 0x40];
    return ESP_OK;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t) { return ESP_OK; }
static esp_err_t tca_write(const uint8_t *tx, size_t len)
{
    if (tx[0] == TCA9535_REG_OUTPUT_PORT0) expander.writes++;
    if (expander.nack_writes != 0) {
        if (expander.nack_writes > 0) expander.nack_writes--;
        return ESP_FAIL;
    }
    for (size_t k = 1; k < len; k++) expander.reg[(tx[0] + k - 1) & 7] = tx[k];
    if (expander.late_errors > 0) { expander.late_errors--; return ESP_FAIL; }
    return ESP_OK;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t *tx, size_t len, int)
{
    if (d == &expander) return tca_write(tx, len);
    return chip_write(to_chip(d), tx[0], (uint16_t)((tx[1] << 8) | tx[2]));
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t *tx, size_t,
                                      uint8_t *rx, size_t, int)
{
    const uint16_t v = chip_read(to_chip(d), tx[0]);
    rx[0] = (uint8_t)(v >> 8);
    rx[1] = (uint8_t)(v & 0xFF);
    return ESP_OK;
}

/* ── Stubs des autres composants ───────────────────────────────────── */
esp_err_t bmu_i2c_lock(void) { return ESP_OK; }
void bmu_i2c_unlock(void) {}
void bmu_i2c_record_success(void) {}
void bmu_i2c_record_failure(void) {}
esp_err_t bmu_i2c_bus_recover(void) { return ESP_OK; }
void bmu_i2c_health_record_success(bmu_device_health_t *) {}
void bmu_i2c_health_record_failure(bmu_device_health_t *) {}
bool bmu_i2c_health_is_critical(const bmu_device_health_t *) { return false; }
bool bmu_balancer_is_off(uint8_t) { return false; }
/* Signature vérifiée contre bmu_rint.h, inclus en tête. */
void bmu_rint_on_disconnect(uint8_t, float, float) {}

/* Bus bit-bang : les mêmes puces simulées. */
esp_err_t bmu_i2c_bb_read_reg16(bmu_i2c_bb_handle_t, uint8_t addr, uint8_t reg, uint16_t *value)
{
    *value = chip_read(&chip[addr - 0x40], reg);
    return ESP_OK;
}
esp_err_t bmu_i2c_bb_write_reg16(bmu_i2c_bb_handle_t, uint8_t addr, uint8_t reg, uint16_t value)
{
    return chip_write(&chip[addr - 0x40], reg, value);
}
bool bmu_i2c_bb_probe(bmu_i2c_bb_handle_t, uint8_t addr)
{
    return addr >= 0x40 && addr < 0x40 + NB_BAT;
}

esp_err_t bmu_i2c_bb_write(bmu_i2c_bb_handle_t, uint8_t, const uint8_t *, size_t) { return ESP_OK; }

/* État du MOSFET lu dans le registre de sortie : voie n sur P0.(3-n). */
static bool mosfet_on(int ch) { return (expander.reg[TCA9535_REG_OUTPUT_PORT0] >> (3 - ch)) & 1; }

int64_t esp_timer_get_time(void) { return 0; }

/* ── Montage ───────────────────────────────────────────────────────── */
static bmu_ina237_t ina[INA237_MAX_DEVICES];
static bmu_tca9535_handle_t tca[1];
static bmu_protection_ctx_t prot;

static void boot(void)
{
    uint8_t nb = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_ina237_scan_init(NULL, INA237_SHUNT_RESISTANCE_UOHM,
                                                   TEST_MAX_CURRENT_A, ina, &nb));
    TEST_ASSERT_EQUAL(NB_BAT, nb);
    memset(tca, 0, sizeof(tca));
    tca[0].dev = &expander;
    tca[0].addr = 0x20;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_init(&prot, ina, nb, tca, 1));
}

void setUp(void)
{
    memset(&expander, 0, sizeof(expander));
    for (int i = 0; i < NB_BAT; i++) {
        chip_reset(&chip[i]);
        chip[i].current_a = 0.0;
        chip[i].bus_v = 27.0;
        chip[i].fault_reg = -1;
        chip[i].fault_count = -1;
    }
}
void tearDown(void) {}

static bmu_battery_state_t cycle(void)
{
    bmu_protection_check_battery_ex(&prot, 0, 27000.0f);
    return bmu_protection_get_state(&prot, 0);
}

/* Connecte la batterie 0 à vide puis applique un courant. */
static bmu_battery_state_t connect_then(double amps)
{
    boot();
    cycle();
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "la batterie doit se connecter à vide");
    TEST_ASSERT_EQUAL(BMU_STATE_CONNECTED, cycle());
    chip[0].current_a = amps;
    return cycle();
}

static const double LIMIT_A = BMU_MAX_CURRENT_MA / 1000.0;
static const double ERROR_A = (BMU_OVERCURRENT_FACTOR / 1000.0) * (BMU_MAX_CURRENT_MA / 1000.0);

static void expect(double amps, bmu_battery_state_t state, bool on)
{
    TEST_ASSERT_EQUAL(state, connect_then(amps));
    TEST_ASSERT_EQUAL(on, mosfet_on(0));
}

void test_just_below_limit_stays_connected(void)
{
    expect(LIMIT_A - 0.1, BMU_STATE_CONNECTED, true);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, (float)(LIMIT_A - 0.1), bmu_protection_get_current(&prot, 0));
}
void test_just_above_limit_disconnects(void)     { expect(LIMIT_A + 0.1, BMU_STATE_DISCONNECTED, false); }
void test_just_above_limit_negative(void)        { expect(-LIMIT_A - 0.1, BMU_STATE_DISCONNECTED, false); }
void test_just_below_error_disconnects_only(void){ expect(ERROR_A - 0.1, BMU_STATE_DISCONNECTED, false); }
void test_above_error_threshold(void)            { expect(ERROR_A + 0.1, BMU_STATE_ERROR, false); }
void test_above_error_threshold_negative(void)   { expect(-ERROR_A - 0.1, BMU_STATE_ERROR, false); }
void test_saturated_positive_is_overcurrent(void){ expect(45.0, BMU_STATE_ERROR, false); }
void test_saturated_negative_is_overcurrent(void){ expect(-45.0, BMU_STATE_ERROR, false); }
void test_short_circuit_range_not_discarded(void){ expect(200.0, BMU_STATE_ERROR, false); }

/* SHUNT_CAL vaut 0x1000 au reset : la reprise « déjà configuré » ne doit pas
 * sauter l'écriture de CONFIG/ADC_CONFIG sur une puce vierge. */
void test_init_from_power_on_reset(void)
{
    boot();
    TEST_ASSERT_EQUAL_HEX16(INA237_ADC_CONFIG_BMU, chip[0].adc_config);
    chip[0].current_a = 5.0;
    float i = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_ina237_read_current(&ina[0], &i));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 5.0f, i);
}

/* Reboot logiciel après mise à jour : puces encore réglées à l'ancienne échelle. */
void test_init_over_previous_10a_calibration(void)
{
    for (int k = 0; k < NB_BAT; k++) {
        chip[k].shunt_cal = 500;
        chip[k].adc_config = INA237_ADC_CONFIG_BMU;
    }
    expect(LIMIT_A + 0.1, BMU_STATE_DISCONNECTED, false);
}

/* Un capteur dont la configuration n'est pas relue à l'identique est refusé. */
static void expect_refused(int reg, int fault, esp_err_t expected)
{
    chip[0].fault_reg = reg;
    chip[0].fault = fault;
    bmu_ina237_t dev;
    TEST_ASSERT_EQUAL(expected, bmu_ina237_init(NULL, 0x40, INA237_SHUNT_RESISTANCE_UOHM,
                                                TEST_MAX_CURRENT_A, &dev));
    TEST_ASSERT_FALSE(dev.ready);
    TEST_ASSERT_NULL(dev.dev);
}

void test_config_write_nack_refused(void)
{
    expect_refused(INA237_REG_CONFIG, FAULT_NACK, ESP_FAIL);
}
void test_config_write_lost_refused(void)
{
    expect_refused(INA237_REG_CONFIG, FAULT_LOST, ESP_ERR_INVALID_RESPONSE);
}
void test_config_corrupted_refused(void)
{
    expect_refused(INA237_REG_CONFIG, FAULT_CORRUPT, ESP_ERR_INVALID_RESPONSE);
}
void test_shunt_cal_corrupted_refused(void)
{
    expect_refused(INA237_REG_SHUNT_CAL, FAULT_CORRUPT, ESP_ERR_INVALID_RESPONSE);
}
void test_adc_config_write_lost_refused(void)
{
    expect_refused(INA237_REG_ADC_CONFIG, FAULT_LOST, ESP_ERR_INVALID_RESPONSE);
}
void test_scan_skips_refused_sensor(void)
{
    chip[1].fault_reg = INA237_REG_CONFIG;
    chip[1].fault = FAULT_LOST;
    uint8_t nb = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_ina237_scan_init(NULL, INA237_SHUNT_RESISTANCE_UOHM,
                                                   TEST_MAX_CURRENT_A, ina, &nb));
    TEST_ASSERT_EQUAL(NB_BAT - 1, nb);
}

static esp_err_t bb_init(bmu_ina237_bb_t *dev)
{
    return bmu_ina237_bb_init(NULL, 0x40, INA237_SHUNT_RESISTANCE_UOHM, TEST_MAX_CURRENT_A, dev);
}

static void expect_bb_refused(int reg, int fault, esp_err_t expected)
{
    chip[0].fault_reg = reg;
    chip[0].fault = fault;
    bmu_ina237_bb_t dev;
    TEST_ASSERT_EQUAL(expected, bb_init(&dev));
    TEST_ASSERT_FALSE(dev.ready);
}

void test_bb_init_reads_current(void)
{
    bmu_ina237_bb_t dev;
    TEST_ASSERT_EQUAL(ESP_OK, bb_init(&dev));
    chip[0].current_a = 5.0;
    float i = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_ina237_bb_read_current(&dev, &i));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 5.0f, i);
}
void test_bb_config_write_lost_refused(void)
{
    expect_bb_refused(INA237_REG_CONFIG, FAULT_LOST, ESP_ERR_INVALID_RESPONSE);
}
void test_bb_shunt_cal_corrupted_refused(void)
{
    expect_bb_refused(INA237_REG_SHUNT_CAL, FAULT_CORRUPT, ESP_ERR_INVALID_RESPONSE);
}
void test_bb_adc_config_write_nack_refused(void)
{
    expect_bb_refused(INA237_REG_ADC_CONFIG, FAULT_NACK, ESP_FAIL);
}

/* ── Coupure réaffirmée ────────────────────────────────────────────── */

/* Une écriture OFF refusée est rejouée au cycle suivant, puis plus aucune
 * transaction une fois la coupure confirmée. */
static void expect_off_retried(double amps, bmu_battery_state_t state)
{
    boot();
    cycle();
    cycle();
    expander.nack_writes = 2;
    chip[0].current_a = amps;
    TEST_ASSERT_EQUAL(state, cycle());
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "le NACK doit avoir laissé la voie fermée");
    for (int k = 0; k < 3; k++) {
        chip[0].current_a = 0.0;
        cycle();
        if (!mosfet_on(0)) break;
    }
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_TRUE(bmu_protection_get_off_fail_count(&prot, 0) >= 1);
}
void test_off_retried_after_disconnect(void) { expect_off_retried(LIMIT_A + 0.1, BMU_STATE_DISCONNECTED); }
void test_off_retried_after_error(void)      { expect_off_retried(ERROR_A + 0.1, BMU_STATE_ERROR); }

void test_confirmed_off_costs_no_traffic(void)
{
    connect_then(LIMIT_A + 0.1);
    chip[0].current_a = 0.0;
    const int before = expander.writes;
    for (int k = 0; k < 5; k++) cycle();
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_EQUAL(before, expander.writes);
}

void test_off_retried_while_locked(void)
{
    boot();
    cycle();
    cycle();
    prot.nb_switch[0] = BMU_NB_SWITCH_MAX + 1;
    expander.nack_writes = 2;
    TEST_ASSERT_EQUAL(BMU_STATE_LOCKED, cycle());
    TEST_ASSERT_TRUE(mosfet_on(0));
    cycle();
    cycle();
    TEST_ASSERT_FALSE(mosfet_on(0));
}

void test_web_off_nack_is_retried(void)
{
    boot();
    cycle();
    cycle();
    expander.nack_writes = 1;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 0, false));
    TEST_ASSERT_TRUE(mosfet_on(0));
    prot.reconnect_time_ms[0] = 0;
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 0));
    cycle();
    TEST_ASSERT_FALSE(mosfet_on(0));
}

void test_all_off_nack_is_retried(void)
{
    boot();
    cycle();
    expander.nack_writes = 1;
    bmu_tca9535_all_off(&tca[0]);
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Un ON signalé en échec a pu être appliqué : le OFF suivant doit écrire. */
void test_off_after_failed_on_is_written(void)
{
    boot();
    expander.late_errors = 1;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, true));
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* ── Filtre de tension ─────────────────────────────────────────────── */
static bmu_battery_state_t connected_then_read(double volts, double amps)
{
    connect_then(0.0);
    chip[0].bus_v = volts;
    chip[0].current_a = amps;
    return cycle();
}

/* La surintensité coupe dès la première lecture, tension rejetée ou non. */
void test_overcurrent_with_collapsed_voltage(void)
{
    TEST_ASSERT_EQUAL(BMU_STATE_ERROR, connected_then_read(15.0, 18.0));
    TEST_ASSERT_FALSE(mosfet_on(0));
}
void test_overcurrent_with_voltage_above_35v(void)
{
    TEST_ASSERT_EQUAL(BMU_STATE_ERROR, connected_then_read(36.0, 12.0));
    TEST_ASSERT_FALSE(mosfet_on(0));
}
void test_current_limit_with_collapsed_voltage(void)
{
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, connected_then_read(15.0, LIMIT_A + 0.1));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Tension seule : deux lectures tolérées, la troisième coupe. */
static void expect_cut_on_third(double volts, bmu_battery_state_t state)
{
    TEST_ASSERT_EQUAL(BMU_STATE_CONNECTED, connected_then_read(volts, 0.0));
    TEST_ASSERT_EQUAL(BMU_STATE_CONNECTED, cycle());
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_EQUAL(state, cycle());
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_FLOAT_WITHIN(10.0f, (float)volts * 1000.0f, bmu_protection_get_voltage(&prot, 0));
}
void test_persistent_drop_cuts(void)       { expect_cut_on_third(15.0, BMU_STATE_DISCONNECTED); }
void test_persistent_above_35v_cuts(void)  { expect_cut_on_third(36.0, BMU_STATE_ERROR); }

void test_isolated_glitches_do_not_cut(void)
{
    connect_then(0.0);
    for (int k = 0; k < 6; k++) {
        chip[0].bus_v = (k & 1) ? 36.0 : 14.4;
        cycle();
        cycle();
        chip[0].bus_v = 27.0;
        TEST_ASSERT_EQUAL(BMU_STATE_CONNECTED, cycle());
        TEST_ASSERT_TRUE(mosfet_on(0));
    }
}

/* Saut persistant qui reste dans la plage : la voie est tout de même coupée. */
void test_persistent_jump_inside_range_cuts(void)
{
    connect_then(0.0);
    prot.battery_voltages[0] = 40000.0f;
    cycle();
    cycle();
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, cycle());
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* ── Parasite à l'initialisation ───────────────────────────────────── */
static void expect_accepted_after_glitch(int reg, int fault)
{
    chip[0].fault_reg = reg;
    chip[0].fault = fault;
    chip[0].fault_count = 1;
    bmu_ina237_t dev;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_ina237_init(NULL, 0x40, INA237_SHUNT_RESISTANCE_UOHM,
                                              TEST_MAX_CURRENT_A, &dev));
    TEST_ASSERT_TRUE(dev.ready);
}
void test_single_nack_at_init_accepted(void)   { expect_accepted_after_glitch(INA237_REG_CONFIG, FAULT_NACK); }
void test_single_lost_write_at_init_accepted(void) { expect_accepted_after_glitch(INA237_REG_ADC_CONFIG, FAULT_LOST); }
void test_bb_single_lost_write_accepted(void)
{
    chip[0].fault_reg = INA237_REG_CONFIG;
    chip[0].fault = FAULT_LOST;
    chip[0].fault_count = 1;
    bmu_ina237_bb_t dev;
    TEST_ASSERT_EQUAL(ESP_OK, bb_init(&dev));
    TEST_ASSERT_TRUE(dev.ready);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_just_below_limit_stays_connected);
    RUN_TEST(test_just_above_limit_disconnects);
    RUN_TEST(test_just_above_limit_negative);
    RUN_TEST(test_just_below_error_disconnects_only);
    RUN_TEST(test_above_error_threshold);
    RUN_TEST(test_above_error_threshold_negative);
    RUN_TEST(test_saturated_positive_is_overcurrent);
    RUN_TEST(test_saturated_negative_is_overcurrent);
    RUN_TEST(test_short_circuit_range_not_discarded);
    RUN_TEST(test_init_from_power_on_reset);
    RUN_TEST(test_init_over_previous_10a_calibration);
    RUN_TEST(test_config_write_nack_refused);
    RUN_TEST(test_config_write_lost_refused);
    RUN_TEST(test_config_corrupted_refused);
    RUN_TEST(test_shunt_cal_corrupted_refused);
    RUN_TEST(test_adc_config_write_lost_refused);
    RUN_TEST(test_scan_skips_refused_sensor);
    RUN_TEST(test_bb_init_reads_current);
    RUN_TEST(test_bb_config_write_lost_refused);
    RUN_TEST(test_bb_shunt_cal_corrupted_refused);
    RUN_TEST(test_bb_adc_config_write_nack_refused);
    RUN_TEST(test_off_retried_after_disconnect);
    RUN_TEST(test_off_retried_after_error);
    RUN_TEST(test_confirmed_off_costs_no_traffic);
    RUN_TEST(test_off_retried_while_locked);
    RUN_TEST(test_web_off_nack_is_retried);
    RUN_TEST(test_all_off_nack_is_retried);
    RUN_TEST(test_off_after_failed_on_is_written);
    RUN_TEST(test_overcurrent_with_collapsed_voltage);
    RUN_TEST(test_overcurrent_with_voltage_above_35v);
    RUN_TEST(test_current_limit_with_collapsed_voltage);
    RUN_TEST(test_persistent_drop_cuts);
    RUN_TEST(test_persistent_above_35v_cuts);
    RUN_TEST(test_isolated_glitches_do_not_cut);
    RUN_TEST(test_persistent_jump_inside_range_cuts);
    RUN_TEST(test_single_nack_at_init_accepted);
    RUN_TEST(test_single_lost_write_at_init_accepted);
    RUN_TEST(test_bb_single_lost_write_accepted);
    return UNITY_END();
}
