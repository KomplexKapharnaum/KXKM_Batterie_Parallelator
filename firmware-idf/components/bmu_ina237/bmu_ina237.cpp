/**
 * @file bmu_ina237.cpp
 * @brief Driver INA237 pour BMU — registre-level, conforme TI SBOS945.
 *
 * Toutes les operations I2C utilisent le bus master ESP-IDF v5.x.
 * La calibration et les LSB sont calcules selon les formules du datasheet.
 */

#include "bmu_ina237.h"
#include "bmu_i2c.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <cmath>
#include <cstring>

static const char *TAG = "INA237";

/* Timeout I2C en millisecondes, l'unité attendue par i2c_master_* */
#define I2C_TIMEOUT_MS  50
#define INA237_IO_RETRY_COUNT 1
/* Un parasite isolé ne doit pas faire refuser un capteur : la séquence
 * complète (reset, écritures, relecture) est rejouée. Les lectures en marche
 * restent à un seul essai pour ne pas allonger le cycle de protection ni la
 * prise du mutex I2C. */
#define INA237_INIT_ATTEMPTS 3
#define INA237_IO_RETRY_DELAY_MS 2
#define INA237_RESET_DELAY_MS 5

/* ── Fonctions I2C bas niveau ─────────────────────────────────────────────── */

/**
 * @brief Ecrit un registre 16 bits (MSB first).
 */
static esp_err_t ina237_write_reg16_raw(i2c_master_dev_handle_t dev,
                                        uint8_t reg, uint16_t value)
{
    uint8_t buf[3] = {
        reg,
        (uint8_t)(value >> 8),
        (uint8_t)(value & 0xFF)
    };
    return i2c_master_transmit(dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

/**
 * @brief Lit un registre 16 bits (MSB first).
 */
static esp_err_t ina237_read_reg16_raw(i2c_master_dev_handle_t dev,
                                       uint8_t reg, uint16_t *value)
{
    uint8_t tx = reg;
    uint8_t rx[2] = {0};

    esp_err_t ret = i2c_master_transmit_receive(dev, &tx, 1, rx, 2,
                                                I2C_TIMEOUT_MS);
    if (ret == ESP_OK) {
        *value = ((uint16_t)rx[0] << 8) | rx[1];
    }
    return ret;
}

/**
 * @brief Lit un registre 24 bits (Power register, 3 octets MSB first).
 */
static esp_err_t ina237_read_reg24_raw(i2c_master_dev_handle_t dev,
                                       uint8_t reg, uint32_t *value)
{
    uint8_t tx = reg;
    uint8_t rx[3] = {0};

    esp_err_t ret = i2c_master_transmit_receive(dev, &tx, 1, rx, 3,
                                                I2C_TIMEOUT_MS);
    if (ret == ESP_OK) {
        *value = ((uint32_t)rx[0] << 16) | ((uint32_t)rx[1] << 8) | rx[2];
    }
    return ret;
}

static esp_err_t ina237_write_reg16_retry(i2c_master_dev_handle_t dev,
                                          uint8_t reg, uint16_t value)
{
    esp_err_t ret = ESP_FAIL;
    for (int attempt = 0; attempt < INA237_IO_RETRY_COUNT; attempt++) {
        ret = ina237_write_reg16_raw(dev, reg, value);
        if (ret == ESP_OK) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(INA237_IO_RETRY_DELAY_MS));
    }
    return ret;
}

static esp_err_t ina237_read_reg16_retry(i2c_master_dev_handle_t dev,
                                         uint8_t reg, uint16_t *value)
{
    esp_err_t ret = ESP_FAIL;
    for (int attempt = 0; attempt < INA237_IO_RETRY_COUNT; attempt++) {
        ret = ina237_read_reg16_raw(dev, reg, value);
        if (ret == ESP_OK) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(INA237_IO_RETRY_DELAY_MS));
    }
    return ret;
}

static esp_err_t ina237_read_reg24_retry(i2c_master_dev_handle_t dev,
                                         uint8_t reg, uint32_t *value)
{
    esp_err_t ret = ESP_FAIL;
    for (int attempt = 0; attempt < INA237_IO_RETRY_COUNT; attempt++) {
        ret = ina237_read_reg24_raw(dev, reg, value);
        if (ret == ESP_OK) {
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(INA237_IO_RETRY_DELAY_MS));
    }
    return ret;
}

/* vTaskDelay(n) peut rendre la main juste avant le n-ième tick, et
 * pdMS_TO_TICKS(5) vaut 0 à 100 Hz : au moins un tick plein, plus un. */
static void ina237_wait_after_reset(void)
{
    TickType_t ticks = pdMS_TO_TICKS(INA237_RESET_DELAY_MS);
    vTaskDelay((ticks > 0 ? ticks : 1) + 1);
}

/* Une écriture acquittée ne garantit pas le contenu : CONFIG resté à 0 avec
 * SHUNT_CAL=4096 ferait lire le courant divisé par 4. Registres relus :
 * SBOSA20A Tables 7-5 (CONFIG), 7-6 (ADC_CONFIG), 7-7 (SHUNT_CAL). */
template <typename ReadReg16>
static esp_err_t ina237_verify_setup(ReadReg16 read_reg16, uint8_t addr, uint16_t shunt_cal)
{
    const struct {
        uint8_t reg;
        uint16_t expected;
        const char *name;
    } checks[] = {
        { INA237_REG_CONFIG,     INA237_CONFIG_ADCRANGE_1, "CONFIG" },
        { INA237_REG_SHUNT_CAL,  shunt_cal,                "SHUNT_CAL" },
        { INA237_REG_ADC_CONFIG, INA237_ADC_CONFIG_BMU,    "ADC_CONFIG" },
    };
    for (const auto &check : checks) {
        uint16_t value = 0;
        esp_err_t ret = read_reg16(check.reg, &value);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "[0x%02X] Echec relecture %s: %s", addr, check.name, esp_err_to_name(ret));
            /* ESP_ERR_INVALID_RESPONSE est réservé à un écart relu. */
            return ret == ESP_ERR_INVALID_RESPONSE ? ESP_FAIL : ret;
        }
        if (value != check.expected) {
            ESP_LOGE(TAG, "[0x%02X] %s relu 0x%04X, attendu 0x%04X",
                     addr, check.name, value, check.expected);
            return ESP_ERR_INVALID_RESPONSE;
        }
    }
    return ESP_OK;
}

/* ── Écriture de la configuration (appelant : verrou I2C tenu) ──────────── */

static esp_err_t ina237_write_setup(const bmu_ina237_t *ctx)
{
    /* CONFIG : ADCRANGE=1 (+-40.96 mV), pas de delai de conversion */
    esp_err_t ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_CONFIG, INA237_CONFIG_ADCRANGE_1);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "[0x%02X] Echec ecriture CONFIG: %s", ctx->addr, esp_err_to_name(ret));
        return ret;
    }
    ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_SHUNT_CAL, ctx->shunt_cal);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "[0x%02X] Echec ecriture SHUNT_CAL: %s", ctx->addr, esp_err_to_name(ret));
        return ret;
    }
    /* ADC_CONFIG optimise BMU : continu bus+shunt, 540us, 64 moyennes */
    ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_ADC_CONFIG, INA237_ADC_CONFIG_BMU);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "[0x%02X] Echec ecriture ADC_CONFIG: %s", ctx->addr, esp_err_to_name(ret));
    }
    return ret;
}

/* Bus voltage LSB = 3.125 mV, registre = voltage_mV / 3.125. Non fatal. */
static void ina237_write_default_alerts(const bmu_ina237_t *ctx)
{
    const uint16_t bovl = (uint16_t)(30000U * 1000U / 3125U);
    const uint16_t buvl = (uint16_t)(24000U * 1000U / 3125U);
    esp_err_t ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_BOVL, bovl);
    if (ret == ESP_OK) {
        ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_BUVL, buvl);
    }
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "[0x%02X] Seuils ALERT ecrits, non lus par la protection: BOVL=30000 mV (reg=%u) BUVL=24000 mV (reg=%u)",
                 ctx->addr, bovl, buvl);
    } else {
        ESP_LOGW(TAG, "[0x%02X] Echec config alertes tension (non fatal)", ctx->addr);
    }
}

esp_err_t bmu_ina237_verify_config(const bmu_ina237_t *ctx)
{
    if (ctx == NULL || !ctx->ready || ctx->dev == NULL) return ESP_ERR_INVALID_ARG;
    if (bmu_i2c_lock() != ESP_OK) return ESP_ERR_TIMEOUT;
    esp_err_t ret = ina237_verify_setup(
        [ctx](uint8_t reg, uint16_t *value) { return ina237_read_reg16_retry(ctx->dev, reg, value); },
        ctx->addr, ctx->shunt_cal);
    bmu_i2c_unlock();
    return ret;
}

esp_err_t bmu_ina237_reconfigure(const bmu_ina237_t *ctx)
{
    if (ctx == NULL || !ctx->ready || ctx->dev == NULL) return ESP_ERR_INVALID_ARG;
    if (bmu_i2c_lock() != ESP_OK) return ESP_ERR_TIMEOUT;
    esp_err_t ret = ina237_write_setup(ctx);
    if (ret == ESP_OK) ina237_write_default_alerts(ctx);
    bmu_i2c_unlock();
    return ret;
}

/* ── Initialisation ───────────────────────────────────────────────────────── */

/* Pas de reprise sur argument invalide ni sur timeout (bus bloqué : chaque
 * essai coûte plusieurs secondes et le reset tente déjà une récupération). */
static bool ina237_init_retryable(esp_err_t ret)
{
    return ret != ESP_OK && ret != ESP_ERR_INVALID_ARG && ret != ESP_ERR_TIMEOUT;
}

static esp_err_t ina237_init_once(i2c_master_bus_handle_t bus, uint8_t addr,
                                  uint32_t r_shunt_uohm, float max_current_a,
                                  bmu_ina237_t *ctx);

esp_err_t bmu_ina237_init(i2c_master_bus_handle_t bus, uint8_t addr,
                          uint32_t r_shunt_uohm, float max_current_a,
                          bmu_ina237_t *ctx)
{
    esp_err_t ret = ina237_init_once(bus, addr, r_shunt_uohm, max_current_a, ctx);
    for (int attempt = 2; attempt <= INA237_INIT_ATTEMPTS && ina237_init_retryable(ret); attempt++) {
        ESP_LOGW(TAG, "[0x%02X] Init essai %d/%d", addr, attempt, INA237_INIT_ATTEMPTS);
        vTaskDelay(pdMS_TO_TICKS(INA237_IO_RETRY_DELAY_MS));
        ret = ina237_init_once(bus, addr, r_shunt_uohm, max_current_a, ctx);
    }
    return ret;
}

static esp_err_t ina237_init_once(i2c_master_bus_handle_t bus, uint8_t addr,
                                  uint32_t r_shunt_uohm, float max_current_a,
                                  bmu_ina237_t *ctx)
{
    if (ctx == NULL) return ESP_ERR_INVALID_ARG;
    memset(ctx, 0, sizeof(*ctx));
    ctx->addr = addr;
    ctx->ready = false;

    /* Ajouter le device sur le bus I2C */
    esp_err_t ret = bmu_i2c_add_device(bus, addr, &ctx->dev);
    uint16_t mfr_id = 0;
    uint16_t dev_id = 0;
    float r_shunt_ohm = 0.0f;
    float shunt_cal_f = 0.0f;
    uint16_t shunt_cal = 0;
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "[0x%02X] Echec ajout device I2C: %s", addr, esp_err_to_name(ret));
        return ret;
    }

    if (bmu_i2c_lock() != ESP_OK) {
        i2c_master_bus_rm_device(ctx->dev);
        ctx->dev = NULL;
        return ESP_ERR_TIMEOUT;
    }

    /* 1. Verification identite — MANUFACTURER_ID doit etre 0x5449 ("TI") */
    ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_MANUFACTURER_ID, &mfr_id);
    if (ret != ESP_OK || mfr_id != INA237_MANUFACTURER_ID) {
        ESP_LOGE(TAG, "[0x%02X] ID fabricant invalide: 0x%04X (attendu 0x%04X)",
                 addr, mfr_id, INA237_MANUFACTURER_ID);
        ret = (ret != ESP_OK) ? ret : ESP_ERR_NOT_FOUND;
        goto fail_remove_device;
    }

    /* Verification DEVICE_ID — famille 0x23xx (INA237 = 0x2370, INA237A = 0x2381) */
    ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_DEVICE_ID, &dev_id);
    if (ret != ESP_OK || (dev_id & INA237_DEVICE_ID_MASK) != INA237_DEVICE_ID_FAMILY) {
        ESP_LOGE(TAG, "[0x%02X] Device ID invalide: 0x%04X (attendu 0x23xx)",
                 addr, dev_id);
        ret = (ret != ESP_OK) ? ret : ESP_ERR_NOT_FOUND;
        goto fail_remove_device;
    }

    ESP_LOGI(TAG, "[0x%02X] INA237 detecte (MFR=0x%04X DEV=0x%04X)", addr, mfr_id, dev_id);

    /* 2. Calcul SHUNT_CAL attendu (avant reset, pour le check survivance reboot)
     *    CURRENT_LSB = Max_Expected_Current / 2^15
     *    SHUNT_CAL   = 819.2e6 * CURRENT_LSB * R_SHUNT, x4 si ADCRANGE=1      */
    ctx->current_lsb = max_current_a / 32768.0f;
    r_shunt_ohm = (float)r_shunt_uohm / 1000000.0f;
    if (max_current_a * (float)r_shunt_uohm > INA237_ADCRANGE1_FULL_SCALE_UV * 1.0001f) {
        ESP_LOGE(TAG, "[0x%02X] %.2f A dépasse l'entrée shunt ADCRANGE=1", addr, max_current_a);
        ret = ESP_ERR_INVALID_ARG;
        goto fail_remove_device;
    }
    shunt_cal_f = 4.0f * 819.2e6f * ctx->current_lsb * r_shunt_ohm;
    shunt_cal = (uint16_t)(shunt_cal_f + 0.5f);

    if (shunt_cal == 0) {
        ESP_LOGE(TAG, "[0x%02X] SHUNT_CAL calcule a 0 — parametres invalides", addr);
        ret = ESP_ERR_INVALID_ARG;
        goto fail_remove_device;
    }

    ctx->shunt_cal = shunt_cal;

    /* Check survivance soft reboot : si CONFIG, ADC_CONFIG et SHUNT_CAL
     * correspondent aux valeurs attendues, les INA237 sont deja configures
     * (VDD non coupe). SHUNT_CAL seul ne suffit pas : 4096 est aussi sa
     * valeur de reset (SBOSA20A Table 7-7).
     * Skipper reset + writes pour eviter trafic I2C inutile et spin cumule
     * lors de la boucle retry x3 de app_main sur bus degrade.               */
    {
        uint16_t current_cfg = 0;
        uint16_t current_adc = 0;
        uint16_t current_cal = 0;
        if (ina237_read_reg16_raw(ctx->dev, INA237_REG_CONFIG, &current_cfg) == ESP_OK
            && current_cfg == INA237_CONFIG_ADCRANGE_1
            && ina237_read_reg16_raw(ctx->dev, INA237_REG_ADC_CONFIG, &current_adc) == ESP_OK
            && current_adc == INA237_ADC_CONFIG_BMU
            && ina237_read_reg16_raw(ctx->dev, INA237_REG_SHUNT_CAL, &current_cal) == ESP_OK
            && current_cal == shunt_cal) {
            ESP_LOGI(TAG, "[0x%02X] INA237 deja configure (SHUNT_CAL=0x%04X) — skip init writes",
                     addr, current_cal);
            bmu_i2c_unlock();
            ctx->ready = true;
            return ESP_OK;
        }
    }

    /* 3. Reset device (CONFIG bit 15) — fail-fast si SCL stuck.
     *    1 tentative : si echec, bus_recover + 1 retry, sinon abort immediat.
     *    Evite le spin i2c_ll_is_bus_busy ~15s du bug ESP-IDF 5.4. */
    ret = ina237_write_reg16_raw(ctx->dev, INA237_REG_CONFIG, INA237_CONFIG_RST);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "[0x%02X] Reset fail (bus potentiellement stuck): %s — bus_recover",
                 addr, esp_err_to_name(ret));
        bmu_i2c_unlock();
        bmu_i2c_bus_recover();
        vTaskDelay(pdMS_TO_TICKS(INA237_RESET_DELAY_MS));
        if (bmu_i2c_lock() != ESP_OK) goto fail_remove_device_no_unlock;
        ret = ina237_write_reg16_raw(ctx->dev, INA237_REG_CONFIG, INA237_CONFIG_RST);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "[0x%02X] Reset definitif echec — device marque init_failed: %s",
                     addr, esp_err_to_name(ret));
            goto fail_remove_device;
        }
    }
    /* Attente post-reset (datasheet : typique 1 ms) */
    ina237_wait_after_reset();

    ESP_LOGI(TAG, "[0x%02X] CURRENT_LSB=%.6f A/bit, R_SHUNT=%.4f Ohm, SHUNT_CAL=%u",
             addr, ctx->current_lsb, r_shunt_ohm, shunt_cal);

    /* 4 à 6. CONFIG, SHUNT_CAL, ADC_CONFIG */
    ret = ina237_write_setup(ctx);
    if (ret != ESP_OK) {
        goto fail_remove_device;
    }

    /* Relecture avant d'accepter le capteur */
    ret = ina237_verify_setup(
        [ctx](uint8_t reg, uint16_t *value) { return ina237_read_reg16_retry(ctx->dev, reg, value); },
        addr, shunt_cal);
    if (ret != ESP_OK) {
        goto fail_remove_device;
    }

    /* 7. Alertes bus tension : BOVL et BUVL */
    ina237_write_default_alerts(ctx);

    bmu_i2c_unlock();
    ctx->ready = true;
    ESP_LOGI(TAG, "[0x%02X] INA237 initialise OK", addr);
    return ESP_OK;

fail_remove_device:
    bmu_i2c_unlock();
fail_remove_device_no_unlock:
    if (ctx->dev != NULL) {
        i2c_master_bus_rm_device(ctx->dev);
        ctx->dev = NULL;
    }
    ctx->ready = false;
    return ret;
}

/* ── Lectures ─────────────────────────────────────────────────────────────── */

esp_err_t bmu_ina237_read_bus_voltage(const bmu_ina237_t *ctx, float *voltage_mv)
{
    if (ctx == NULL || !ctx->ready || voltage_mv == NULL) return ESP_ERR_INVALID_ARG;

    uint16_t raw = 0;
    if (bmu_i2c_lock() != ESP_OK) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_VBUS, &raw);
    bmu_i2c_unlock();
    if (ret != ESP_OK) {
        bmu_i2c_record_failure();
        return ret;
    }
    bmu_i2c_record_success();

    /* Bus voltage : unsigned, LSB = 3.125 mV */
    *voltage_mv = (float)raw * 3.125f;
    return ESP_OK;
}

esp_err_t bmu_ina237_read_current(const bmu_ina237_t *ctx, float *current_a)
{
    if (ctx == NULL || !ctx->ready || current_a == NULL) return ESP_ERR_INVALID_ARG;

    uint16_t raw = 0;
    if (bmu_i2c_lock() != ESP_OK) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_CURRENT, &raw);
    bmu_i2c_unlock();
    if (ret != ESP_OK) {
        bmu_i2c_record_failure();
        return ret;
    }
    bmu_i2c_record_success();

    /* Current : signed 16-bit, LSB = CURRENT_LSB A/bit */
    *current_a = (float)(int16_t)raw * ctx->current_lsb;
    return ESP_OK;
}

esp_err_t bmu_ina237_read_power(const bmu_ina237_t *ctx, float *power_w)
{
    if (ctx == NULL || !ctx->ready || power_w == NULL) return ESP_ERR_INVALID_ARG;

    uint32_t raw = 0;
    if (bmu_i2c_lock() != ESP_OK) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ina237_read_reg24_retry(ctx->dev, INA237_REG_POWER, &raw);
    bmu_i2c_unlock();
    if (ret != ESP_OK) {
        bmu_i2c_record_failure();
        return ret;
    }
    bmu_i2c_record_success();

    /* Power : unsigned 24-bit, LSB = 0.2 * CURRENT_LSB W/bit */
    *power_w = (float)raw * 0.2f * ctx->current_lsb;
    return ESP_OK;
}

esp_err_t bmu_ina237_read_temperature(const bmu_ina237_t *ctx, float *temp_c)
{
    if (ctx == NULL || !ctx->ready || temp_c == NULL) return ESP_ERR_INVALID_ARG;

    uint16_t raw = 0;
    if (bmu_i2c_lock() != ESP_OK) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_DIETEMP, &raw);
    bmu_i2c_unlock();
    if (ret != ESP_OK) {
        bmu_i2c_record_failure();
        return ret;
    }
    bmu_i2c_record_success();

    /* Temperature : signed 16-bit, bits 15-4 valides, right-shift 4.
     * LSB = 125 m degC/bit apres shift.                                     */
    int16_t raw_signed = (int16_t)raw;
    *temp_c = (float)(raw_signed >> 4) * 0.125f;
    return ESP_OK;
}

esp_err_t bmu_ina237_read_voltage_current(const bmu_ina237_t *ctx,
                                          float *voltage_mv, float *current_a)
{
    if (ctx == NULL || !ctx->ready || voltage_mv == NULL || current_a == NULL)
        return ESP_ERR_INVALID_ARG;

    /* Sortie NAN par défaut : aucun chemin d'échec ne doit laisser une
     * donnée capteur fantôme en sortie (audit C4). */
    *voltage_mv = NAN;
    *current_a  = NAN;

    /* Acquire I2C bus mutex for atomic V+I read (audit H-01) */
    if (bmu_i2c_lock() != ESP_OK) {
        *voltage_mv = NAN;
        *current_a = NAN;
        return ESP_ERR_TIMEOUT;
    }

    uint16_t raw_v = 0;
    uint16_t raw_i = 0;
    esp_err_t ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_VBUS, &raw_v);
    if (ret != ESP_OK) {
        bmu_i2c_record_failure_locked();
        bmu_i2c_unlock();
        return ret;
    }

    ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_CURRENT, &raw_i);
    if (ret == ESP_OK) {
        *voltage_mv = (float)raw_v * 3.125f;
        *current_a = (float)(int16_t)raw_i * ctx->current_lsb;
        bmu_i2c_record_success();
    } else {
        bmu_i2c_record_failure_locked();
    }
    bmu_i2c_unlock();
    return ret;
}

/* ── Configuration alertes ────────────────────────────────────────────────── */

esp_err_t bmu_ina237_set_bus_voltage_alerts(const bmu_ina237_t *ctx,
                                            uint32_t overvoltage_mv,
                                            uint32_t undervoltage_mv)
{
    if (ctx == NULL || ctx->dev == NULL) return ESP_ERR_INVALID_ARG;

    /* BOVL/BUVL : tension en mV / 3.125 mV/LSB, unsigned 16-bit */
    uint16_t bovl = (uint16_t)(overvoltage_mv * 1000U / 3125U);
    uint16_t buvl = (uint16_t)(undervoltage_mv * 1000U / 3125U);

    if (bmu_i2c_lock() != ESP_OK) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_BOVL, bovl);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "[0x%02X] Echec ecriture BOVL: %s", ctx->addr, esp_err_to_name(ret));
        bmu_i2c_unlock();
        return ret;
    }

    ret = ina237_write_reg16_retry(ctx->dev, INA237_REG_BUVL, buvl);
    bmu_i2c_unlock();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "[0x%02X] Echec ecriture BUVL: %s", ctx->addr, esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "[0x%02X] Alertes bus: BOVL=%" PRIu32 " mV (reg=%u) BUVL=%" PRIu32 " mV (reg=%u)",
             ctx->addr, overvoltage_mv, bovl, undervoltage_mv, buvl);
    return ESP_OK;
}

esp_err_t bmu_ina237_read_diag_alert(const bmu_ina237_t *ctx, uint16_t *flags)
{
    if (ctx == NULL || !ctx->ready || flags == NULL) return ESP_ERR_INVALID_ARG;

    if (bmu_i2c_lock() != ESP_OK) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t ret = ina237_read_reg16_retry(ctx->dev, INA237_REG_DIAG_ALRT, flags);
    bmu_i2c_unlock();
    return ret;
}

/* ── Scan et initialisation en masse ──────────────────────────────────────── */

esp_err_t bmu_ina237_scan_init(i2c_master_bus_handle_t bus,
                               uint32_t r_shunt_uohm, float max_current_a,
                               bmu_ina237_t devices[], uint8_t *count)
{
    if (devices == NULL || count == NULL) return ESP_ERR_INVALID_ARG;

    *count = 0;
    ESP_LOGI(TAG, "Scan INA237 sur bus I2C (0x%02X-0x%02X)...", INA237_ADDR_MIN, INA237_ADDR_MAX);

    for (uint8_t addr = INA237_ADDR_MIN; addr <= INA237_ADDR_MAX; addr++) {
        vTaskDelay(pdMS_TO_TICKS(1));  // yield CPU pour task watchdog
        if (*count >= INA237_MAX_DEVICES) break;

        /* Quick check : ajouter le device, lire MFR_ID, retirer si absent.
         * Plus rapide que bmu_ina237_init() complet pour les adresses vides.
         * N'utilise PAS bmu_i2c_probe() qui pollue le driver ESP-IDF v5.4. */
        i2c_master_dev_handle_t tmp_dev = NULL;
        if (bmu_i2c_add_device(bus, addr, &tmp_dev) != ESP_OK) continue;
        uint8_t reg = INA237_REG_MANUFACTURER_ID;
        uint8_t rx[2] = {0};
        esp_err_t probe_ret = i2c_master_transmit_receive(tmp_dev, &reg, 1, rx, 2,
                                                           20);
        i2c_master_bus_rm_device(tmp_dev);
        if (probe_ret != ESP_OK) continue; /* Adresse absente — pas de log */

        uint16_t mfr = ((uint16_t)rx[0] << 8) | rx[1];
        if (mfr != INA237_MANUFACTURER_ID) continue; /* Pas un INA237 */

        /* Device confirme — init complete.
         * Si init echoue (ex: SCL stuck), logger et passer au suivant
         * sans incrementer nb_ina (evite le WDT spin). */
        esp_err_t ret = bmu_ina237_init(bus, addr, r_shunt_uohm, max_current_a,
                                        &devices[*count]);
        if (ret == ESP_OK) {
            (*count)++;
        } else {
            ESP_LOGW(TAG, "[0x%02X] Init echec (%s) — device ignore", addr, esp_err_to_name(ret));
        }
    }

    ESP_LOGI(TAG, "Scan termine: %u INA237 initialise(s)", (unsigned)*count);
    return (*count > 0) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

/* ── Variantes bit-bang ───────────────────────────────────────────────────── */

#if CONFIG_BMU_I2C_BB_ENABLED

static esp_err_t ina237_bb_init_once(bmu_i2c_bb_handle_t bb, uint8_t addr,
                                     uint32_t r_shunt_uohm, float max_current_a,
                                     bmu_ina237_bb_t *ctx);

esp_err_t bmu_ina237_bb_init(bmu_i2c_bb_handle_t bb, uint8_t addr,
                              uint32_t r_shunt_uohm, float max_current_a,
                              bmu_ina237_bb_t *ctx)
{
    esp_err_t ret = ina237_bb_init_once(bb, addr, r_shunt_uohm, max_current_a, ctx);
    for (int attempt = 2; attempt <= INA237_INIT_ATTEMPTS && ina237_init_retryable(ret); attempt++) {
        ret = ina237_bb_init_once(bb, addr, r_shunt_uohm, max_current_a, ctx);
    }
    return ret;
}

static esp_err_t ina237_bb_init_once(bmu_i2c_bb_handle_t bb, uint8_t addr,
                                     uint32_t r_shunt_uohm, float max_current_a,
                                     bmu_ina237_bb_t *ctx)
{
    ctx->bb = bb;
    ctx->addr = addr;
    ctx->ready = false;

    uint16_t mfr = 0;
    esp_err_t ret = bmu_i2c_bb_read_reg16(bb, addr, INA237_REG_MANUFACTURER_ID, &mfr);
    if (ret != ESP_OK || mfr != INA237_MANUFACTURER_ID) {
        ESP_LOGW(TAG, "[0x%02X] BB not INA237 (MFR=0x%04X)", addr, mfr);
        return ESP_ERR_NOT_FOUND;
    }

    bmu_i2c_bb_write_reg16(bb, addr, INA237_REG_CONFIG, INA237_CONFIG_RST);
    ina237_wait_after_reset();

    ctx->current_lsb = max_current_a / 32768.0f;
    if (max_current_a * (float)r_shunt_uohm > INA237_ADCRANGE1_FULL_SCALE_UV * 1.0001f) {
        return ESP_ERR_INVALID_ARG;
    }
    float shunt_cal = 4.0f * 819.2e6f * ctx->current_lsb * (float)r_shunt_uohm / 1e6f;
    uint16_t cal_reg = (uint16_t)(shunt_cal + 0.5f);
    /* CONFIG et SHUNT_CAL doivent concorder, sinon le courant est lu /4 */
    ret = bmu_i2c_bb_write_reg16(bb, addr, INA237_REG_CONFIG, INA237_CONFIG_ADCRANGE_1);
    if (ret == ESP_OK) {
        ret = bmu_i2c_bb_write_reg16(bb, addr, INA237_REG_SHUNT_CAL, cal_reg);
    }
    if (ret == ESP_OK) {
        ret = bmu_i2c_bb_write_reg16(bb, addr, INA237_REG_ADC_CONFIG, INA237_ADC_CONFIG_BMU);
    }
    if (ret == ESP_OK) {
        ret = ina237_verify_setup(
            [bb, addr](uint8_t reg, uint16_t *value) {
                return bmu_i2c_bb_read_reg16(bb, addr, reg, value);
            },
            addr, cal_reg);
    }
    if (ret != ESP_OK) return ret;

    ctx->ready = true;
    ESP_LOGI(TAG, "[0x%02X] BB INA237 init OK", addr);
    return ESP_OK;
}

esp_err_t bmu_ina237_bb_read_bus_voltage(const bmu_ina237_bb_t *ctx, float *voltage_mv)
{
    if (!ctx->ready) return ESP_ERR_INVALID_STATE;
    uint16_t raw;
    esp_err_t ret = bmu_i2c_bb_read_reg16(ctx->bb, ctx->addr, INA237_REG_VBUS, &raw);
    /* VBUS est NON signé : pas de cast (int16_t) qui produirait une tension
     * négative aberrante pour raw >= 0x8000 (audit C5). */
    if (ret == ESP_OK) *voltage_mv = (float)raw * (float)INA237_VBUS_LSB_UV / 1000.0f;
    return ret;
}

esp_err_t bmu_ina237_bb_read_current(const bmu_ina237_bb_t *ctx, float *current_a)
{
    if (!ctx->ready) return ESP_ERR_INVALID_STATE;
    uint16_t raw;
    esp_err_t ret = bmu_i2c_bb_read_reg16(ctx->bb, ctx->addr, INA237_REG_CURRENT, &raw);
    if (ret == ESP_OK) *current_a = (float)(int16_t)raw * ctx->current_lsb;
    return ret;
}

esp_err_t bmu_ina237_bb_read_voltage_current(const bmu_ina237_bb_t *ctx,
                                              float *voltage_mv, float *current_a)
{
    esp_err_t ret = bmu_ina237_bb_read_bus_voltage(ctx, voltage_mv);
    if (ret != ESP_OK) return ret;
    return bmu_ina237_bb_read_current(ctx, current_a);
}

esp_err_t bmu_ina237_bb_scan_init(bmu_i2c_bb_handle_t bb,
                                   uint32_t r_shunt_uohm, float max_current_a,
                                   bmu_ina237_bb_t devices[], uint8_t *count)
{
    *count = 0;
    ESP_LOGI(TAG, "BB scan INA237 (0x%02X-0x%02X)...", INA237_ADDR_MIN, INA237_ADDR_MAX);
    for (uint8_t addr = INA237_ADDR_MIN; addr <= INA237_ADDR_MAX; addr++) {
        if (!bmu_i2c_bb_probe(bb, addr)) continue;
        if (*count >= INA237_MAX_DEVICES) break;
        if (bmu_ina237_bb_init(bb, addr, r_shunt_uohm, max_current_a, &devices[*count]) == ESP_OK)
            (*count)++;
    }
    ESP_LOGI(TAG, "BB scan: %d INA237", *count);
    return (*count > 0) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

#endif /* CONFIG_BMU_I2C_BB_ENABLED */
