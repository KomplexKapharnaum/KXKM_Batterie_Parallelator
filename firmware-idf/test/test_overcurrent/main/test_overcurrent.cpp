/**
 * Test hôte de la chaîne de protection : compile les VRAIS bmu_i2c.cpp,
 * bmu_ina237.cpp, bmu_tca9535.cpp, bmu_i2c_hotplug.cpp et bmu_protection.cpp.
 * Seuls le matériel (puces INA237 et TCA9535 simulées au niveau registre),
 * le driver i2c_master et FreeRTOS sont remplacés.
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
#include "bmu_soh_window.h"
#include "bmu_protection_store.h"
#include "bmu_i2c.h"
#include "bmu_rint.h"
#include "bmu_battery_manager.h"
#include "bmu_ui_logic.h"
#include "bmu_i2c_hotplug.h"
#include "bmu_climate.h"
#include "esp_timer.h"
#include "nvs.h"
#include <cmath>
#include <cstring>

#ifndef TEST_MAX_CURRENT_A
#ifdef INA237_CURRENT_FULL_SCALE_A
#define TEST_MAX_CURRENT_A INA237_CURRENT_FULL_SCALE_A  /* comme main.cpp */
#else
#define TEST_MAX_CURRENT_A 10.0f                        /* code d'origine */
#endif
#endif

#define NB_BAT  4      /* une carte, montage par défaut */
#define NB_CHIP 8      /* deux cartes pour l'association par adresse */
#define R_SHUNT 0.002   /* HOVB4026 / HOSS3920 2MR, schémas hardware/ */

/* ── Puces INA237 simulées ─────────────────────────────────────────── */
typedef struct {
    uint16_t config, adc_config, shunt_cal;
    double   current_a;
    double   bus_v;
    int      fault_reg;   /* registre dont l'écriture est fautive, -1 = aucun */
    int      fault;       /* FAULT_* */
    int      fault_count; /* nombre d'écritures fautives, -1 = toujours */
    int      read_errors;   /* prochaines lectures en échec */
    int      read_error;    /* code rendu par ces lectures */
    int      corrupt_reads; /* prochaines lectures avec un bit faux */
} fake_ina_t;
enum { FAULT_NACK, FAULT_LOST, FAULT_CORRUPT };
static fake_ina_t chip[NB_CHIP];
static bool chip_present[NB_CHIP];

typedef struct {
    uint8_t reg[8];       /* registres SCPS209, adresses 0x00-0x07 */
    int     nack_writes;  /* écritures à refuser, -1 = toutes */
    int     late_errors;  /* écritures appliquées mais signalées en échec */
    int     writes;       /* écritures acquittées ou non sur OUTPUT_PORT0 */
    int     lost_writes;  /* écritures acquittées mais non mémorisées */
    int     glitches;     /* direction passée en sortie avec la broche à 1 */
    int     read_errors;  /* prochaines lectures en échec */
    int     read_error;   /* code rendu par ces lectures */
    int     corrupt_reads;/* prochaines lectures avec un bit faux */
} fake_tca_t;
#define NB_TCA_ADDR 8
static fake_tca_t expanders[NB_TCA_ADDR];
static bool tca_on_bus[NB_TCA_ADDR];
static bool probe_fails[NB_CHIP]; /* sondage raté, registres encore lisibles */
#define expander expanders[0]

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

static int aht30; /* capteur climat : seul son délai de transaction compte */

/* Plus petit délai de transaction vu, en millisecondes. */
static int min_timeout_ms;
static void note_timeout(int ms) { if (ms < min_timeout_ms) min_timeout_ms = ms; }

esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t *cfg,
                                    i2c_master_dev_handle_t *dev)
{
    /* comme ESP-IDF : ajouter un device ne prouve pas qu'il répond */
    const int addr = cfg->device_address;
    if (addr >= 0x20 && addr < 0x20 + NB_TCA_ADDR) { *dev = &expanders[addr - 0x20]; return ESP_OK; }
    if (addr >= 0x40 && addr < 0x40 + NB_CHIP) { *dev = &chip[addr - 0x40]; return ESP_OK; }
    if (addr == 0x38) { *dev = &aht30; return ESP_OK; }
    *dev = NULL;
    return ESP_FAIL;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t) { return ESP_OK; }
static int tca_index(const void *d)
{
    for (int b = 0; b < NB_TCA_ADDR; b++) if (d == &expanders[b]) return b;
    return -1;
}
/* Broches de commande réellement pilotées à 1 : sortie à 1 ET en sortie. */
static uint8_t driven_high(const fake_tca_t *e)
{
    return e->reg[TCA9535_REG_OUTPUT_PORT0] & (uint8_t)~e->reg[TCA9535_REG_CONFIG_PORT0] & 0x0F;
}
static double fleet_load_a; /* 0 : courants fixés voie par voie */
static int delay_calls;
static int close_writes, first_close_delay, last_close_delay;
static int64_t fake_us;
static int write_cost_us;              /* durée simulée d'une écriture TCA */
static int tx_attempts[NB_TCA_ADDR];
static int open_order[64], nb_opened;  /* voies dans l'ordre d'ouverture */
static int first_open_delay, last_open_delay;
static int led_while_closed;           /* écritures LED avec une voie fermée */
static char events[1024];              /* O ouverture, L LED, R lecture courant */
static int nb_events;
static int open_tx[NB_TCA_ADDR];       /* transactions qui ouvrent, par carte */
static void note_event(char e) { if (nb_events < (int)sizeof(events) - 1) events[nb_events++] = e; events[nb_events] = 0; }
static void after_outputs_change(int b, uint8_t before);
static esp_err_t tca_write(int b, const uint8_t *tx, size_t len)
{
    tx_attempts[b]++;
    fake_us += write_cost_us;
    if (tx[0] == TCA9535_REG_OUTPUT_PORT1) {
        note_event('L');
        for (int k = 0; k < NB_TCA_ADDR; k++) {
            if (driven_high(&expanders[k])) { led_while_closed++; break; }
        }
    }
    fake_tca_t &expander_b = expanders[b];
    if (!tca_on_bus[b]) return ESP_FAIL;
    if (tx[0] == TCA9535_REG_OUTPUT_PORT0) expander_b.writes++;
    if (expander_b.nack_writes != 0) {
        if (expander_b.nack_writes > 0) expander_b.nack_writes--;
        return ESP_FAIL;
    }
    if (expander_b.lost_writes > 0) { expander_b.lost_writes--; return ESP_OK; }
    const uint8_t before = driven_high(&expander_b);
    for (size_t k = 1; k < len; k++) expander_b.reg[(tx[0] + k - 1) & 7] = tx[k];
    if (driven_high(&expander_b) & (uint8_t)~before) {
        if (close_writes++ == 0) first_close_delay = delay_calls;
        last_close_delay = delay_calls;
    }
    after_outputs_change(b, before);
    if (tx[0] == TCA9535_REG_CONFIG_PORT0 && driven_high(&expander_b)) expander_b.glitches++;
    if (expander_b.late_errors > 0) { expander_b.late_errors--; return ESP_FAIL; }
    return ESP_OK;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t *tx, size_t len, int ms)
{
    note_timeout(ms);
    if (d == &aht30) return ESP_OK;
    if (tca_index(d) >= 0) return tca_write(tca_index(d), tx, len);
    if (!chip_present[to_chip(d) - chip]) return ESP_FAIL;
    return chip_write(to_chip(d), tx[0], (uint16_t)((tx[1] << 8) | tx[2]));
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t *tx, size_t,
                                      uint8_t *rx, size_t, int ms)
{
    note_timeout(ms);
    if (tca_index(d) >= 0) {
        fake_tca_t &e = expanders[tca_index(d)];
        if (!tca_on_bus[tca_index(d)]) return ESP_FAIL;
        if (e.read_errors > 0) { e.read_errors--; return e.read_error; }
        rx[0] = e.reg[tx[0] & 7];
        if (e.corrupt_reads > 0) { e.corrupt_reads--; rx[0] ^= 0x01; }
        return ESP_OK;
    }
    if (!chip_present[to_chip(d) - chip]) return ESP_FAIL;
    fake_ina_t *c = to_chip(d);
    if (tx[0] == INA237_REG_CURRENT) note_event('R');
    if (c->read_errors > 0) { c->read_errors--; return c->read_error; }
    uint16_t v = chip_read(c, tx[0]);
    if (c->corrupt_reads > 0) { c->corrupt_reads--; v ^= 0x0001; }
    rx[0] = (uint8_t)(v >> 8);
    rx[1] = (uint8_t)(v & 0xFF);
    return ESP_OK;
}
esp_err_t i2c_master_receive(i2c_master_dev_handle_t, uint8_t *rx, size_t len, int ms)
{
    note_timeout(ms);
    memset(rx, 0, len);
    rx[1] = rx[4] = 0x80;
    rx[3] = 0x06; /* non occupé, 50 % et 31 °C */
    return ESP_OK;
}
int esp_timer_create(const esp_timer_create_args_t *, esp_timer_handle_t *t) { *t = NULL; return ESP_OK; }
int esp_timer_start_periodic(esp_timer_handle_t, uint64_t) { return ESP_OK; }
esp_err_t i2c_master_probe(i2c_master_bus_handle_t, uint16_t addr, int ms)
{
    note_timeout(ms);
    if (addr >= 0x20 && addr < 0x20 + NB_TCA_ADDR) return tca_on_bus[addr - 0x20] ? ESP_OK : ESP_FAIL;
    if (addr >= 0x40 && addr < 0x40 + NB_CHIP) return (chip_present[addr - 0x40] && !probe_fails[addr - 0x40]) ? ESP_OK : ESP_FAIL;
    return ESP_FAIL;
}

/* ── Mutex FreeRTOS simulés ────────────────────────────────────────── */
struct fake_mutex_t { bool held; };
static fake_mutex_t *last_mutex, *i2c_mutex;
static int double_takes;
/* Point de préemption : une tâche plus prioritaire peut passer dès que le
 * verrou I2C est rendu. */
static void (*preempt_hook)(void);
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    last_mutex = new fake_mutex_t{false};
    return last_mutex;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t)
{
    fake_mutex_t *m = static_cast<fake_mutex_t *>(s);
    if (m->held) { double_takes++; return pdFALSE; }
    m->held = true;
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t s)
{
    static bool inside;
    static_cast<fake_mutex_t *>(s)->held = false;
    if (s != i2c_mutex || preempt_hook == NULL || inside) return pdTRUE;
    inside = true;
    preempt_hook();
    inside = false;
    return pdTRUE;
}

/* ── Driver de bus ─────────────────────────────────────────────────── */
static int bus_resets, unlocked_resets;
esp_err_t i2c_master_get_bus_handle(i2c_port_num_t, i2c_master_bus_handle_t *bus)
{
    static int port;
    *bus = &port;
    return ESP_OK;
}
esp_err_t i2c_master_bus_reset(i2c_master_bus_handle_t)
{
    bus_resets++;
    if (!i2c_mutex->held) unlocked_resets++;
    return ESP_OK;
}

/* ── Stubs des autres composants ───────────────────────────────────── */
/* Sortie de R_int (journal, NVS) : sans effet ici. */
extern "C" void rint_output_route(uint8_t, bmu_rint_trigger_t, const bmu_rint_result_t *) {}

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

/* MOSFET passant : commande en sortie et à 1 (pull-down 10 k en entrée) ;
 * voie n sur P0.(3-n). */
static bool mosfet_on(int idx)
{
    return (driven_high(&expanders[idx / 4]) >> (3 - idx % 4)) & 1;
}

int64_t esp_timer_get_time(void) { return fake_us; }

/* Attente FreeRTOS : un test peut y faire tourner « l'autre tâche ». */
static void (*delay_hook)(TickType_t);
void vTaskDelay(TickType_t t)
{
    static bool inside;
    delay_calls++;
    if (delay_hook == NULL || inside) return;
    inside = true;
    delay_hook(t);
    inside = false;
}

/* ── NVS simulée : un seul blob, conservé à travers les « redémarrages » ─ */
static unsigned char nvs_blob[256];
static size_t nvs_len;
static bool nvs_unreadable, nvs_write_fails, nvs_ns_exists;
static int nvs_writes, nvs_attempts;
static void (*nvs_write_hook)(void);
static void nvs_reset(void)
{
    nvs_len = 0;
    nvs_writes = nvs_attempts = 0;
    nvs_ns_exists = false;
    nvs_unreadable = nvs_write_fails = false;
    nvs_write_hook = NULL;
}
esp_err_t nvs_open(const char *, nvs_open_mode_t mode, nvs_handle_t *out)
{
    if (nvs_unreadable) return ESP_FAIL;
    /* comme IDF : l'espace de noms survit à la perte d'une clé */
    if (mode == NVS_READONLY && !nvs_ns_exists) return ESP_ERR_NVS_NOT_FOUND;
    nvs_ns_exists = true;
    *out = 1;
    return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char *, void *out, size_t *len)
{
    if (nvs_len == 0) return ESP_ERR_NVS_NOT_FOUND;
    if (*len < nvs_len) return ESP_FAIL;
    memcpy(out, nvs_blob, nvs_len);
    *len = nvs_len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char *, const void *value, size_t len)
{
    nvs_attempts++;
    if (nvs_write_fails || len > sizeof(nvs_blob)) return ESP_FAIL;
    if (nvs_write_hook) nvs_write_hook();
    memcpy(nvs_blob, value, len);
    nvs_len = len;
    nvs_writes++;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}

/* À chaque ouverture : ordre noté, et le courant de parc se reporte aussitôt sur
 * les voies restantes. La voie ouverte garde sa dernière conversion (registre
 * INA237) jusqu'au cycle suivant. */
static void after_outputs_change(int b, uint8_t before)
{
    const uint8_t opened = before & (uint8_t)~driven_high(&expanders[b]);
    if (!opened) return;
    note_event('O');
    open_tx[b]++;
    for (int ch = 0; ch < 4; ch++) {
        if ((opened >> (3 - ch)) & 1) {
            if (nb_opened == 0) first_open_delay = delay_calls;
            last_open_delay = delay_calls;
            if (nb_opened < 64) open_order[nb_opened++] = 4 * b + ch;
        }
    }
    if (fleet_load_a == 0.0) return;
    int n = 0;
    for (int i = 0; i < NB_CHIP; i++) n += mosfet_on(i);
    for (int i = 0; i < NB_CHIP; i++) if (mosfet_on(i)) chip[i].current_a = fleet_load_a / n;
}

/* ── Montage ───────────────────────────────────────────────────────── */
static bmu_ina237_t ina[INA237_MAX_DEVICES];
static bmu_tca9535_handle_t tca[1];
static bmu_protection_ctx_t prot;

/* Au démarrage, le délai de reconnexion est armé sur toutes les voies. */
/* Le banc saute le temps sans dérouler les cycles que la tâche réelle aurait
 * faits : les voies ouvertes y auraient été observées. Une mesure sous courant
 * l'annule dès le cycle suivant. test_e_normal_boot_is_not_delayed et les cas
 * « fenêtre aveugle » déroulent ces cycles pour de vrai. */
static void observed(void) { memset(prot.quiet_count, UINT8_MAX, sizeof(prot.quiet_count)); }
static void wait_boot_delay(void)
{
    fake_us += (BMU_RECONNECT_DELAY_MS + 1000) * 1000LL;
    observed();
}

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
    wait_boot_delay();
}

void setUp(void)
{
    memset(expanders, 0, sizeof(expanders));
    memset(tca_on_bus, 0, sizeof(tca_on_bus));
    tca_on_bus[0] = true;
    fake_us = 0;
    preempt_hook = NULL;
    delay_hook = NULL;
    delay_calls = close_writes = 0;
    fleet_load_a = 0.0;
    write_cost_us = nb_opened = led_while_closed = 0;
    memset(tx_attempts, 0, sizeof(tx_attempts));
    memset(open_tx, 0, sizeof(open_tx));
    nb_events = 0;
    events[0] = 0;
    nvs_reset();
    i2c_mutex->held = false;
    double_takes = bus_resets = unlocked_resets = 0;
    min_timeout_ms = 1000;
    bmu_i2c_record_success(); /* compteur d'échecs consécutifs à zéro */
    for (int i = 0; i < NB_CHIP; i++) {
        probe_fails[i] = false;
        chip_present[i] = i < NB_BAT;
        chip_reset(&chip[i]);
        chip[i].current_a = 0.0;
        chip[i].bus_v = 27.0;
        chip[i].fault_reg = -1;
        chip[i].fault_count = -1;
        chip[i].read_errors = chip[i].corrupt_reads = 0;
    }
}
void tearDown(void)
{
    TEST_ASSERT_EQUAL_MESSAGE(0, double_takes, "double prise d'un mutex non récursif");
}

static bmu_battery_state_t cycle(void)
{
    bmu_protection_run_cycle(&prot);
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
/* Au-dessus de la coupure haute : coupée dès la première lecture, ERROR après
 * la confirmation. */
void test_persistent_above_35v_cuts(void)
{
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, connected_then_read(36.0, 0.0));
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_FALSE(prot.error_latched[0]);
    cycle();
    TEST_ASSERT_EQUAL(BMU_STATE_ERROR, cycle());
    TEST_ASSERT_FLOAT_WITHIN(10.0f, 36000.0f, bmu_protection_get_voltage(&prot, 0));
}

void test_isolated_glitches_do_not_cut(void)
{
    connect_then(0.0);
    for (int k = 0; k < 6; k++) {
        chip[0].bus_v = 14.4; /* au-dessus de la coupure haute : voir les cas 36 V */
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

/* ── Association par adresse et hotplug ────────────────────────────── */
static bmu_ina237_t         ina2[BMU_MAX_BATTERIES];
static bmu_tca9535_handle_t tca2[BMU_MAX_TCA];
static uint8_t              nb_ina2, nb_tca2;
static bool                 topo_ok2;
static bmu_battery_manager_t mgr2;

esp_err_t bmu_battery_manager_update_nb_ina(bmu_battery_manager_t *mgr, uint8_t n);

/* Démarrage à deux cartes comme app_main : scans, rangement, protection,
 * hotplug. Les capteurs retirés de chip_present avant l'appel manquent. */
static void boot2(void)
{
    tca_on_bus[1] = true;
    for (int i = NB_BAT; i < NB_CHIP; i++) chip_present[i] = true;
}

static void start2(void)
{
    memset(ina2, 0, sizeof(ina2));
    memset(tca2, 0, sizeof(tca2));
    nb_ina2 = nb_tca2 = 0;
    bmu_ina237_scan_init(NULL, INA237_SHUNT_RESISTANCE_UOHM, TEST_MAX_CURRENT_A, ina2, &nb_ina2);
    bmu_tca9535_scan_init(NULL, tca2, BMU_MAX_TCA, &nb_tca2);
    bmu_protection_place_by_address(ina2, &nb_ina2, tca2, &nb_tca2);
    topo_ok2 = bmu_protection_topology_complete(ina2, nb_ina2, tca2, nb_tca2);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_init(&prot, ina2, nb_ina2, tca2, nb_tca2));
    wait_boot_delay();
    bmu_battery_manager_init(&mgr2, ina2, nb_ina2);
    bmu_hotplug_cfg_t cfg = {};
    cfg.bus = &prot; /* non nul, inutilisé par le modèle */
    cfg.ina_devices = ina2;
    cfg.tca_devices = tca2;
    cfg.nb_ina = &nb_ina2;
    cfg.nb_tca = &nb_tca2;
    cfg.topology_ok = &topo_ok2;
    cfg.prot = &prot;
    cfg.mgr = &mgr2;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_hotplug_init(&cfg));
}

static void run_cycles(int n)
{
    for (int k = 0; k < n; k++) bmu_protection_run_cycle(&prot);
}
static void later(void) { wait_boot_delay(); }
/* Voies ouvertes : plus de courant (sinon c'est une marche forcée). */
static void no_current(void) { for (int i = 0; i < NB_CHIP; i++) chip[i].current_a = 0.0; }
static void scans(int n) { for (int k = 0; k < n; k++) bmu_hotplug_scan_once(); }

static void expect_on_mask(unsigned mask)
{
    unsigned got = 0;
    for (int i = 0; i < NB_CHIP; i++) if (mosfet_on(i)) got |= 1u << i;
    TEST_ASSERT_EQUAL_HEX16(mask, got);
}

static void connected2(void)
{
    boot2();
    start2();
    run_cycles(NB_CHIP + 1); /* une fermeture par cycle */
    expect_on_mask(0xFF);
}

void test_boot_places_by_address(void)
{
    boot2();
    chip_present[1] = false;
    start2();
    TEST_ASSERT_EQUAL(8, nb_ina2);
    TEST_ASSERT_FALSE(ina2[1].ready);
    TEST_ASSERT_EQUAL_HEX8(0x42, ina2[2].addr);
    TEST_ASSERT_EQUAL_HEX8(0x47, ina2[7].addr);
    TEST_ASSERT_FALSE(topo_ok2);
    run_cycles(3);
    expect_on_mask(0x00);
}

/* La mesure d'un pack commande son propre interrupteur, sur les deux cartes. */
void test_each_sensor_drives_its_own_switch(void)
{
    for (int k = 0; k < NB_CHIP; k++) {
        setUp();
        connected2();
        chip[k].current_a = LIMIT_A + 0.1;
        run_cycles(1);
        expect_on_mask(0xFF & ~(1u << k));
    }
}

void test_one_missed_probe_cuts_that_channel_only(void)
{
    connected2();
    chip_present[2] = false;
    scans(1);
    expect_on_mask(0xFB);
    TEST_ASSERT_TRUE(ina2[2].ready); /* pas encore retiré */
    later();
    run_cycles(2);
    expect_on_mask(0xFB);
    chip_present[2] = true;
    scans(1);
    run_cycles(2);
    expect_on_mask(0xFF);
}

/* Sondage raté alors que les lectures passent encore : la voie reste coupée
 * tant que le hotplug doute. */
void test_held_channel_stays_off_although_readable(void)
{
    connected2();
    probe_fails[6] = true;
    scans(1);
    later();
    run_cycles(3);
    expect_on_mask(0xBF);
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 6));
    TEST_ASSERT_EQUAL(1, prot.nb_switch[6]); /* aucune reconnexion comptée */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_web_switch(&prot, 6, true));
    TEST_ASSERT_FALSE(bmu_protection_may_close(&prot, 6));
}

void test_removal_needs_three_misses_and_leaves_a_hole(void)
{
    connected2();
    chip_present[2] = false;
    scans(2);
    TEST_ASSERT_TRUE(ina2[2].ready);
    scans(1);
    TEST_ASSERT_FALSE(ina2[2].ready);
    TEST_ASSERT_EQUAL_HEX8(0x43, ina2[3].addr);
    TEST_ASSERT_EQUAL_HEX8(0x47, ina2[7].addr);
    TEST_ASSERT_EQUAL(8, nb_ina2);
    TEST_ASSERT_FALSE(topo_ok2);
    later();
    run_cycles(3);
    expect_on_mask(0x00); /* dernière voie comprise */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_web_switch(&prot, 2, true));
    TEST_ASSERT_FALSE(bmu_protection_may_close(&prot, 2));
    expect_on_mask(0x00);
}

void test_returning_sensor_keeps_its_slot_and_lock(void)
{
    connected2();
    prot.nb_switch[2] = BMU_NB_SWITCH_MAX + 1;
    run_cycles(1);
    TEST_ASSERT_EQUAL(BMU_STATE_LOCKED, bmu_protection_get_state(&prot, 2));
    chip_present[2] = false;
    scans(3);
    chip_present[2] = true;
    scans(1);
    TEST_ASSERT_EQUAL_HEX8(0x42, ina2[2].addr);
    TEST_ASSERT_TRUE(topo_ok2);
    TEST_ASSERT_EQUAL(BMU_STATE_LOCKED, bmu_protection_get_state(&prot, 2));
    later();
    run_cycles(2);
    expect_on_mask(0xFB);
}

/* Un retrait et un retour dans le même sondage : même compte, deux voies
 * signalées. */
void test_swap_with_same_count_is_notified(void)
{
    connected2();
    chip_present[1] = false;
    scans(3);
    chip_present[2] = false;
    scans(2);
    chip_present[1] = true;
    prot.battery_voltages[1] = 12345.0f;
    scans(1);
    TEST_ASSERT_TRUE(ina2[1].ready);
    TEST_ASSERT_FALSE(ina2[2].ready);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, bmu_protection_get_voltage(&prot, 1));
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 2));
    expect_on_mask(0xF9); /* le hotplug coupe les voies 2 et 3 lui-même */
    run_cycles(1);
    expect_on_mask(0x00); /* carte incomplète : la protection coupe tout */
}

/* Retrait puis retour vus entre deux cycles de protection : la voie revenue est
 * signalée même si l'état mémorisé disait encore « connectée ». */
void test_return_resets_a_stale_connected_state(void)
{
    connected2();
    chip_present[2] = false;
    scans(3);
    chip_present[2] = true;
    prot.battery_state[2] = BMU_STATE_CONNECTED;
    scans(1);
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 2));
}

void test_protection_never_closes_an_empty_slot(void)
{
    connected2();
    chip_present[5] = false;
    scans(3);
    bmu_protection_reset_switch_count(&prot, 5);
    later();
    run_cycles(3);
    TEST_ASSERT_FALSE(mosfet_on(5));
    TEST_ASSERT_EQUAL(BMU_STATE_DISCONNECTED, bmu_protection_get_state(&prot, 5));
}

void test_lost_expander_is_cut_retried_and_reinitialised(void)
{
    connected2();
    tca_on_bus[1] = false; /* ne répond plus, sorties restées à ON */
    scans(3);
    TEST_ASSERT_TRUE(tca2[1].lost);
    TEST_ASSERT_TRUE(mosfet_on(4));
    tca_on_bus[1] = true; /* le même composant revient sans avoir redémarré */
    run_cycles(1);        /* l'ordre OFF passe sur le handle conservé */
    TEST_ASSERT_FALSE(mosfet_on(4));
    scans(1);
    TEST_ASSERT_FALSE(tca2[1].lost);
    TEST_ASSERT_TRUE(topo_ok2);
    later();
    run_cycles(NB_CHIP + 1); /* une fermeture par cycle */
    expect_on_mask(0xFF);
}

/* Carte 2 retirée puis revenue en entier : la protection, qui préempte le
 * hotplug à tout moment, ne doit ni couper la carte 1 ni ouvrir une voie de la
 * carte 2 tant qu'elle n'est pas complète. */
static bool board1_cut, board2_closed_early;
static void protection_preempts(void)
{
    run_cycles(1);
    for (int i = 0; i < NB_BAT; i++) if (!mosfet_on(i)) board1_cut = true;
    if (!bmu_protection_topology_complete(&ina2[4], 4, &tca2[1], 1)) {
        for (int i = NB_BAT; i < NB_CHIP; i++) if (mosfet_on(i)) board2_closed_early = true;
    }
}

static void board2_on_bus(bool present)
{
    tca_on_bus[1] = present;
    for (int i = NB_BAT; i < NB_CHIP; i++) chip_present[i] = present;
}

static void expect_board1_untouched(void)
{
    TEST_ASSERT_FALSE_MESSAGE(board1_cut, "une voie de la carte 1 a été coupée");
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_EQUAL(1, prot.nb_switch[i]);
}

void test_whole_board_removal_leaves_other_board_alone(void)
{
    connected2();
    later();
    board1_cut = board2_closed_early = false;
    board2_on_bus(false);
    preempt_hook = protection_preempts;
    scans(3);
    preempt_hook = NULL;
    run_cycles(2);
    TEST_ASSERT_TRUE(tca2[1].lost);
    TEST_ASSERT_FALSE(ina2[4].ready);
    expect_board1_untouched();
}

void test_whole_board_return_leaves_other_board_alone(void)
{
    connected2();
    board2_on_bus(false);
    scans(3);
    later();
    run_cycles(2);
    /* La carte 1 est coupée à son tour : les MOSFET de la carte perdue sont
     * peut-être passants et plus rien ne donne la tension du bus. */
    for (int i = 0; i < NB_BAT; i++) { prot.nb_switch[i] = 0; prot.battery_state[i] = BMU_STATE_DISCONNECTED; }
    run_cycles(1); /* coupure, d'où part le délai */
    later();
    run_cycles(NB_BAT);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(mosfet_on(i));
    /* carte retirée confirmée : la carte 1 repart avant le retour */
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_confirm_board_removed(&prot, NB_BAT));
    run_cycles(NB_BAT);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_TRUE(mosfet_on(i));
    later();
    board1_cut = board2_closed_early = false;
    board2_on_bus(true);
    preempt_hook = protection_preempts;
    scans(1);
    preempt_hook = NULL;
    TEST_ASSERT_TRUE(topo_ok2);
    expect_board1_untouched();
    TEST_ASSERT_FALSE_MESSAGE(board2_closed_early, "carte incomplète avec une voie fermée");
    later(); /* l'OFF de la carte revenue n'est confirmé que maintenant */
    run_cycles(NB_BAT + 1);
    expect_on_mask(0xFF);
}

/* Une carte qui revient incomplète coupe tout, comme avant. */
void test_board_returning_incomplete_cuts_everything(void)
{
    connected2();
    board2_on_bus(false);
    scans(3);
    board2_on_bus(true);
    chip_present[6] = false;
    scans(1);
    TEST_ASSERT_FALSE(topo_ok2);
    run_cycles(1);
    expect_on_mask(0x00);
}

void test_bus_error_removes_nothing(void)
{
    connected2();
    for (int i = 0; i < NB_CHIP; i++) chip_present[i] = false;
    tca_on_bus[0] = tca_on_bus[1] = false;
    scans(5);
    TEST_ASSERT_TRUE(ina2[0].ready);
    TEST_ASSERT_FALSE(tca2[0].lost);
}

void test_empty_slot_reports_no_stale_measure(void)
{
    connected2();
    chip[2].current_a = 3.0;
    bmu_battery_manager_sample(&mgr2, 1.0f);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.0f, bmu_battery_manager_get_last_current_a(&mgr2, 2));
    chip_present[2] = false;
    scans(3);
    bmu_battery_manager_sample(&mgr2, 1.0f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, bmu_battery_manager_get_last_current_a(&mgr2, 2));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, bmu_battery_manager_get_last_voltage_mv(&mgr2, 2));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 3.0f, bmu_battery_manager_get_ah_discharge(&mgr2, 2));
}

/* ── Délais I2C ────────────────────────────────────────────────────── */

/* Le driver attend des millisecondes : au moins 20 ms sur toute transaction. */
void test_i2c_timeouts_are_milliseconds(void)
{
    connected2();
    chip[0].current_a = LIMIT_A + 0.1;
    run_cycles(1);
    scans(1);
    TEST_ASSERT_GREATER_OR_EQUAL(20, min_timeout_ms);
}

/* ── TCA9535 : écriture confirmée et atomique ──────────────────────── */

void test_tca_normal_write_is_confirmed(void)
{
    boot();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, true));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 1, true));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_set_led(&tca[0], 0, false, true));
    TEST_ASSERT_EQUAL_HEX8(0x0C, expander.reg[TCA9535_REG_OUTPUT_PORT0]);
    TEST_ASSERT_EQUAL_HEX8(0x0C, tca[0].out_p0);
    TEST_ASSERT_EQUAL_HEX8(0x02, tca[0].out_p1);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_all_off(&tca[0]));
    TEST_ASSERT_EQUAL_HEX8(0x00, expander.reg[TCA9535_REG_OUTPUT_PORT0]);
}

/* Écriture acquittée mais non mémorisée : seule la relecture le voit. */
void test_tca_lost_write_is_not_confirmed(void)
{
    boot();
    expander.lost_writes = 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, bmu_tca9535_switch_battery(&tca[0], 0, true));
    TEST_ASSERT_EQUAL_HEX8(0x00, tca[0].out_p0);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, true));
    TEST_ASSERT_TRUE(mosfet_on(0));
    expander.lost_writes = 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_TRUE(mosfet_on(0));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

void test_tca_lost_all_off_is_not_confirmed(void)
{
    boot();
    bmu_tca9535_switch_battery(&tca[0], 0, true);
    expander.lost_writes = 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, bmu_tca9535_all_off(&tca[0]));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* Une autre tâche commute la voie 1 dès que le verrou est rendu pendant la
 * commande de la voie 0 : aucune des deux commandes ne doit être perdue. */
static void other_task_switches_ch1(void)
{
    static bool done;
    if (done) return;
    done = true;
    bmu_tca9535_switch_battery(&tca[0], 1, true);
    done = false;
    preempt_hook = NULL;
}
void test_tca_preemption_loses_no_command(void)
{
    boot();
    preempt_hook = other_task_switches_ch1;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, true));
    preempt_hook = NULL;
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "commande voie 0 écrasée");
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(1), "commande voie 1 écrasée");
}

/* OFF appliqué mais signalé en échec : la commande d'une autre voie ne doit pas
 * refermer celle-ci à partir du cache. */
void test_tca_unconfirmed_off_is_never_reclosed(void)
{
    boot();
    bmu_tca9535_switch_battery(&tca[0], 0, true);
    expander.late_errors = 1;
    TEST_ASSERT_NOT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, false));
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 1, true));
    TEST_ASSERT_FALSE_MESSAGE(mosfet_on(0), "voie coupée refermée par une autre commande");
    TEST_ASSERT_TRUE(mosfet_on(1));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca[0], 0, true));
    TEST_ASSERT_TRUE(mosfet_on(0));
}

/* ── Récupération du bus sous verrou ───────────────────────────────── */

void test_bus_recover_takes_the_lock(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_bus_recover());
    TEST_ASSERT_EQUAL(1, bus_resets);
    TEST_ASSERT_EQUAL(0, unlocked_resets);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_lock()); /* rendu */
    bmu_i2c_unlock();
}

void test_bus_recover_waits_for_the_owner(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_lock());
    const esp_err_t ret = bmu_i2c_bus_recover(); /* une autre tâche */
    bmu_i2c_unlock();
    double_takes = 0;                            /* attendu ici */
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, ret);
    TEST_ASSERT_EQUAL(0, bus_resets);
}

/* Cinq lectures ratées, comptées verrou tenu : un seul reset, sans double prise. */
void test_recovery_from_a_locked_reader(void)
{
    boot();
    chip_present[0] = false;
    float v, i;
    for (int k = 0; k < 5; k++) bmu_ina237_read_voltage_current(&ina[0], &v, &i);
    TEST_ASSERT_EQUAL(1, bus_resets);
    TEST_ASSERT_EQUAL(0, unlocked_resets);
}

void test_recovery_from_an_unlocked_reader(void)
{
    boot();
    chip_present[0] = false;
    float v;
    for (int k = 0; k < 5; k++) bmu_ina237_read_bus_voltage(&ina[0], &v);
    TEST_ASSERT_EQUAL(1, bus_resets);
    TEST_ASSERT_EQUAL(0, unlocked_resets);
}

/* ── Coupure à l'aveugle au démarrage ──────────────────────────────── */

void test_blind_off_opens_every_answering_board(void)
{
    const int present[] = { 0, 1, 5 }; /* aucun scan préalable */
    for (int b : present) {
        tca_on_bus[b] = true;
        expanders[b].reg[TCA9535_REG_OUTPUT_PORT0] = 0xFF;
        expanders[b].reg[TCA9535_REG_OUTPUT_PORT1] = 0xA5;
        expanders[b].reg[TCA9535_REG_CONFIG_PORT0] = BMU_TCA_CONFIG_PORT0;
    }
    TEST_ASSERT_EQUAL(3, bmu_tca9535_blind_all_off(NULL));
    for (int b : present) {
        TEST_ASSERT_EQUAL_HEX8(0x00, driven_high(&expanders[b]));
        TEST_ASSERT_EQUAL_HEX8(0xA5, expanders[b].reg[TCA9535_REG_OUTPUT_PORT1]);
    }
}

void test_blind_off_on_empty_bus_reports_none(void)
{
    tca_on_bus[0] = false;
    TEST_ASSERT_EQUAL(0, bmu_tca9535_blind_all_off(NULL));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_i2c_lock()); /* rendu */
    bmu_i2c_unlock();
}

/* ── Configuration vérifiée en marche ──────────────────────────────── */

/* Composant réinitialisé en service. Les valeurs de reset du TCA9535 ne sont
 * pas dans le dépôt : toutes broches en entrée (bit de config à 1), et sorties
 * à 1, le cas le plus défavorable pour la réinitialisation. */
static void tca_reset(int b)
{
    memset(expanders[b].reg, 0, sizeof(expanders[b].reg));
    expanders[b].reg[TCA9535_REG_OUTPUT_PORT0] = 0xFF;
    expanders[b].reg[TCA9535_REG_OUTPUT_PORT1] = 0xFF;
    expanders[b].reg[TCA9535_REG_CONFIG_PORT0] = 0xFF;
    expanders[b].reg[TCA9535_REG_CONFIG_PORT1] = 0xFF;
}

void test_healthy_scans_change_nothing(void)
{
    connected2();
    scans(3);
    run_cycles(2);
    expect_on_mask(0xFF);
    for (int i = 0; i < NB_CHIP; i++) {
        TEST_ASSERT_FALSE(prot.channel_hold[i]);
        TEST_ASSERT_EQUAL(1, prot.nb_switch[i]);
    }
}

void test_ina_reset_in_service_is_cut_then_restored(void)
{
    connected2();
    chip_reset(&chip[2]); /* ADCRANGE revenu à 0 : courant lu divisé par 4 */
    scans(1);
    expect_on_mask(0xFB);
    TEST_ASSERT_EQUAL_HEX16(INA237_CONFIG_ADCRANGE_1, chip[2].config);
    TEST_ASSERT_EQUAL_HEX16(INA237_ADC_CONFIG_BMU, chip[2].adc_config);
    later();
    run_cycles(2);
    expect_on_mask(0xFB); /* pas encore revérifié */
    scans(1);
    run_cycles(2);
    expect_on_mask(0xFF);
    chip[2].current_a = LIMIT_A + 0.1; /* la mesure est de nouveau juste */
    run_cycles(1);
    expect_on_mask(0xFB);
}

void test_ina_refusing_reconfiguration_stays_open(void)
{
    connected2();
    chip_reset(&chip[2]);
    chip[2].fault_reg = INA237_REG_CONFIG;
    chip[2].fault = FAULT_LOST;
    for (int k = 0; k < 3; k++) {
        scans(1);
        later();
        run_cycles(2);
        expect_on_mask(0xFB);
    }
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bmu_protection_web_switch(&prot, 2, true));
}

void test_tca_reset_in_service_is_held_then_restored(void)
{
    connected2();
    tca_reset(1);
    scans(1);
    for (int i = 0; i < NB_CHIP; i++) TEST_ASSERT_EQUAL(i >= NB_BAT, prot.channel_hold[i]);
    TEST_ASSERT_EQUAL_HEX8(BMU_TCA_CONFIG_PORT0, expanders[1].reg[TCA9535_REG_CONFIG_PORT0]);
    TEST_ASSERT_EQUAL(0, expanders[1].glitches);
    later();
    run_cycles(2);
    expect_on_mask(0x0F);
    scans(1);
    run_cycles(NB_BAT + 1);
    expect_on_mask(0xFF);
}

void test_tca_refusing_reinitialisation_stays_held(void)
{
    connected2();
    tca_reset(1);
    expanders[1].nack_writes = -1;
    for (int k = 0; k < 3; k++) {
        scans(1);
        later();
        run_cycles(2);
        expect_on_mask(0x0F);
        for (int i = NB_BAT; i < NB_CHIP; i++) TEST_ASSERT_TRUE(prot.channel_hold[i]);
    }
}

/* ── Lecture ratée ou écart avéré ──────────────────────────────────── */

static void expect_nothing_cut(void)
{
    for (int i = 0; i < NB_CHIP; i++) TEST_ASSERT_FALSE(prot.channel_hold[i]);
    expect_on_mask(0xFF);
    for (int i = 0; i < NB_CHIP; i++) TEST_ASSERT_EQUAL(1, prot.nb_switch[i]);
}

/* NACK (ESP_ERR_INVALID_STATE en IDF 5.4) et, par prudence, le code qui désigne
 * aussi un écart. */
static const int READ_ERRORS[] = { ESP_ERR_INVALID_STATE, ESP_ERR_TIMEOUT, ESP_ERR_INVALID_RESPONSE };

void test_single_ina_read_error_cuts_nothing(void)
{
    connected2();
    for (int err : READ_ERRORS) {
        chip[2].read_errors = 1;
        chip[2].read_error = err;
        scans(1);
        expect_nothing_cut();
    }
}

void test_single_tca_read_error_cuts_nothing(void)
{
    connected2();
    for (int err : READ_ERRORS) {
        expanders[1].read_errors = 1;
        expanders[1].read_error = err;
        scans(1);
        expect_nothing_cut();
    }
}

/* Une valeur fausse que la relecture immédiate ne confirme pas. */
void test_single_corrupted_read_cuts_nothing(void)
{
    connected2();
    chip[2].corrupt_reads = 1;
    scans(1);
    expect_nothing_cut();
    expanders[1].corrupt_reads = 1;
    scans(1);
    expect_nothing_cut();
}

/* Voie tenue : une lecture ratée ne la libère pas. */
void test_read_error_does_not_lift_a_hold(void)
{
    connected2();
    chip_reset(&chip[2]);
    scans(1); /* détecté et reconfiguré */
    chip[2].read_errors = 1;
    chip[2].read_error = ESP_ERR_INVALID_STATE;
    scans(1);
    TEST_ASSERT_TRUE(prot.channel_hold[2]);
    scans(1);
    TEST_ASSERT_FALSE(prot.channel_hold[2]);
}

/* ── Registre de sortie surveillé ──────────────────────────────────── */

void test_rogue_output_is_detected_and_cleared(void)
{
    connected2();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 5, false));
    expanders[1].reg[TCA9535_REG_OUTPUT_PORT0] |= 1 << 2; /* voie 5 refermée */
    TEST_ASSERT_TRUE(mosfet_on(5));
    scans(1);
    TEST_ASSERT_FALSE(mosfet_on(5));
    for (int i = NB_BAT; i < NB_CHIP; i++) TEST_ASSERT_TRUE(prot.channel_hold[i]);
    for (int i = 0; i < NB_BAT; i++) TEST_ASSERT_FALSE(prot.channel_hold[i]);
}

void test_expected_outputs_cut_nothing(void)
{
    connected2();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_web_switch(&prot, 5, false));
    scans(1);
    for (int i = 0; i < NB_CHIP; i++) TEST_ASSERT_FALSE(prot.channel_hold[i]);
    expect_on_mask(0xDF);
}

/* OFF appliqué mais signalé en échec : bit inconnu, pas un écart. */
void test_unconfirmed_output_is_not_a_mismatch(void)
{
    boot();
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_reconfigure(&tca[0]));
    bmu_tca9535_switch_battery(&tca[0], 0, true);
    expander.late_errors = 1;
    bmu_tca9535_switch_battery(&tca[0], 0, false);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_verify_config(&tca[0]));
}

/* ── R_int : OFF non confirmé ──────────────────────────────────────── */

/* La tâche de protection tourne pendant les attentes de R_int ; la batterie 0
 * remonte de 100 mV quand elle est ouverte. */
static bool rint_saw_open;
static void protection_during_rint(TickType_t t)
{
    fake_us += (int64_t)t * 10000;
    bmu_protection_run_cycle(&prot);
    const bool closed = mosfet_on(0);
    if (!closed) rint_saw_open = true;
    chip[0].bus_v = closed ? 27.0 : 27.1;
}

static void rint_ready(void)
{
    connected2();
    bmu_protection_queues_t q = {};
    q.q_cmd = xQueueCreate(8, sizeof(bmu_cmd_t));
    TEST_ASSERT_EQUAL(ESP_OK, bmu_protection_set_queues(&prot, &q));
    delay_hook = protection_during_rint;
    bmu_rint_set_ctx(&prot);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_rint_init());
    chip[0].current_a = 1.0;
    rint_saw_open = false;
}

/* Après la mesure, la commande d'une autre voie ne doit pas ouvrir la voie 0. */
static void expect_still_closed_after_rint(esp_err_t expected)
{
    TEST_ASSERT_EQUAL(expected, bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND));
    delay_hook = NULL;
    run_cycles(1);
    TEST_ASSERT_EQUAL(ESP_OK, bmu_tca9535_switch_battery(&tca2[0], 1, false));
    TEST_ASSERT_TRUE_MESSAGE(mosfet_on(0), "voie ouverte mais toujours CONNECTED");
    TEST_ASSERT_EQUAL(BMU_STATE_CONNECTED, bmu_protection_get_state(&prot, 0));
}
void test_rint_nacked_off_leaves_channel_closed(void)
{
    rint_ready();
    expanders[0].nack_writes = 1;
    const int before = expanders[0].writes;
    expect_still_closed_after_rint(ESP_FAIL);
    TEST_ASSERT_TRUE_MESSAGE(expanders[0].writes > before, "aucun ordre envoyé");
}
void test_rint_unacknowledged_off_leaves_channel_closed(void)
{
    rint_ready();
    expanders[0].late_errors = 1;
    expect_still_closed_after_rint(ESP_FAIL);
    TEST_ASSERT_TRUE_MESSAGE(rint_saw_open, "la voie n'a jamais été ouverte");
}
void test_rint_normal_measure_recloses(void)
{
    rint_ready();
    expect_still_closed_after_rint(ESP_OK);
    TEST_ASSERT_TRUE_MESSAGE(rint_saw_open, "la voie n'a jamais été ouverte");
}
void test_rint_never_recloses_a_held_channel(void)
{
    rint_ready();
    expanders[0].late_errors = 1;
    prot.channel_hold[0] = true;
    bmu_rint_measure(0, BMU_RINT_TRIGGER_ON_DEMAND);
    TEST_ASSERT_FALSE(mosfet_on(0));
}

/* ── Climat : délais ───────────────────────────────────────────────── */
void test_climate_timeouts_are_milliseconds(void)
{
    i2c_master_bus_handle_t bus = &prot;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_climate_init(bus));
    float t = 0, h = 0;
    TEST_ASSERT_EQUAL(ESP_OK, bmu_climate_read(&t, &h));
    TEST_ASSERT_GREATER_OR_EQUAL(20, min_timeout_ms);
}

/* ── Première coupure à l'aveugle répétée ──────────────────────────── */
void test_blind_off_retries_until_a_board_answers(void)
{
    expander.reg[TCA9535_REG_OUTPUT_PORT0] = 0x0F;
    expander.nack_writes = 2; /* esclaves pas encore prêts */
    TEST_ASSERT_EQUAL(1, bmu_tca9535_blind_all_off_retry(NULL));
    TEST_ASSERT_FALSE(mosfet_on(0));
    TEST_ASSERT_EQUAL(3, expander.writes);
}
void test_blind_off_answering_board_gets_one_pass(void)
{
    TEST_ASSERT_EQUAL(1, bmu_tca9535_blind_all_off_retry(NULL));
    TEST_ASSERT_EQUAL(1, expander.writes);
}
void test_blind_off_retry_is_bounded(void)
{
    expander.nack_writes = -1;
    TEST_ASSERT_EQUAL(0, bmu_tca9535_blind_all_off_retry(NULL));
    TEST_ASSERT_EQUAL(3, expander.writes);
}

#include "test_protection_logique.inc"
#include "test_chimie_passante.inc"
#include "test_decisions.inc"

int main(void)
{
    i2c_master_bus_handle_t bus = NULL;
    if (bmu_i2c_init(&bus) != ESP_OK) return 1;
    i2c_mutex = last_mutex;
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
    RUN_TEST(test_boot_places_by_address);
    RUN_TEST(test_each_sensor_drives_its_own_switch);
    RUN_TEST(test_one_missed_probe_cuts_that_channel_only);
    RUN_TEST(test_held_channel_stays_off_although_readable);
    RUN_TEST(test_removal_needs_three_misses_and_leaves_a_hole);
    RUN_TEST(test_returning_sensor_keeps_its_slot_and_lock);
    RUN_TEST(test_swap_with_same_count_is_notified);
    RUN_TEST(test_return_resets_a_stale_connected_state);
    RUN_TEST(test_protection_never_closes_an_empty_slot);
    RUN_TEST(test_lost_expander_is_cut_retried_and_reinitialised);
    RUN_TEST(test_whole_board_removal_leaves_other_board_alone);
    RUN_TEST(test_whole_board_return_leaves_other_board_alone);
    RUN_TEST(test_board_returning_incomplete_cuts_everything);
    RUN_TEST(test_bus_error_removes_nothing);
    RUN_TEST(test_empty_slot_reports_no_stale_measure);
    RUN_TEST(test_i2c_timeouts_are_milliseconds);
    RUN_TEST(test_tca_normal_write_is_confirmed);
    RUN_TEST(test_tca_lost_write_is_not_confirmed);
    RUN_TEST(test_tca_lost_all_off_is_not_confirmed);
    RUN_TEST(test_tca_preemption_loses_no_command);
    RUN_TEST(test_tca_unconfirmed_off_is_never_reclosed);
    RUN_TEST(test_bus_recover_takes_the_lock);
    RUN_TEST(test_bus_recover_waits_for_the_owner);
    RUN_TEST(test_recovery_from_a_locked_reader);
    RUN_TEST(test_recovery_from_an_unlocked_reader);
    RUN_TEST(test_blind_off_opens_every_answering_board);
    RUN_TEST(test_blind_off_on_empty_bus_reports_none);
    RUN_TEST(test_healthy_scans_change_nothing);
    RUN_TEST(test_ina_reset_in_service_is_cut_then_restored);
    RUN_TEST(test_ina_refusing_reconfiguration_stays_open);
    RUN_TEST(test_tca_reset_in_service_is_held_then_restored);
    RUN_TEST(test_tca_refusing_reinitialisation_stays_held);
    RUN_TEST(test_single_ina_read_error_cuts_nothing);
    RUN_TEST(test_single_tca_read_error_cuts_nothing);
    RUN_TEST(test_single_corrupted_read_cuts_nothing);
    RUN_TEST(test_read_error_does_not_lift_a_hold);
    RUN_TEST(test_rogue_output_is_detected_and_cleared);
    RUN_TEST(test_expected_outputs_cut_nothing);
    RUN_TEST(test_unconfirmed_output_is_not_a_mismatch);
    RUN_TEST(test_rint_nacked_off_leaves_channel_closed);
    RUN_TEST(test_rint_unacknowledged_off_leaves_channel_closed);
    RUN_TEST(test_rint_normal_measure_recloses);
    RUN_TEST(test_rint_never_recloses_a_held_channel);
    RUN_TEST(test_climate_timeouts_are_milliseconds);
    RUN_TEST(test_blind_off_retries_until_a_board_answers);
    RUN_TEST(test_blind_off_answering_board_gets_one_pass);
    RUN_TEST(test_blind_off_retry_is_bounded);
    run_logic_tests();
    run_chemistry_stray_tests();
    run_decision_tests();
    return UNITY_END();
}
