/**
 * @file bmu_soh.cpp
 * @brief FPNN SOH prediction via TFLite Micro (INT8 quantized).
 *
 * Model: 13 features -> polynomial expansion (degree 2) -> FC(104,64) -> ReLU -> FC(64,1) -> Sigmoid
 * Inputs: bmu_soh_window.h, one inference per battery per 60 s window.
 * Model quality on real batteries is not verified.
 */

#include "sdkconfig.h"
#include "bmu_soh.h"
#include "bmu_soh_window.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

#include <cstring>

static const char *TAG = "SOH";

/* Au-dessus de la tâche idle seulement : la protection passe toujours devant. */
#define SOH_TASK_PRIORITY 1

/* ── Embedded model binary ────────────────────────────────────────── */

extern const uint8_t model_start[] asm("_binary_fpnn_soh_int8_tflite_start");
extern const uint8_t model_end[]   asm("_binary_fpnn_soh_int8_tflite_end");

/* ── TFLite Micro state ───────────────────────────────────────────── */

static constexpr int kArenaSize = CONFIG_BMU_SOH_ARENA_KB * 1024;
static uint8_t s_arena[kArenaSize] __attribute__((aligned(16)));
static tflite::MicroInterpreter *s_interpreter = nullptr;
static bool s_ready = false;

/* ── SOH cache ────────────────────────────────────────────────────── */

static float s_soh_cache[BMU_MAX_BATTERIES];

/* ── Feature window (per battery) : bmu_soh_window.h ──────────────── */

static bmu_soh_window_t *s_win = nullptr;   /* BMU_MAX_BATTERIES fenêtres */
static uint8_t s_missing[BMU_MAX_BATTERIES];

static TaskHandle_t s_task = NULL;
static bmu_battery_manager_t *s_mgr = NULL;
static bmu_protection_ctx_t  *s_prot = NULL;

/* Voie vide ou trop de mesures manquantes : ni historique ni résultat. */
static void reset_channel(int idx)
{
    s_soh_cache[idx] = -1.0f;
    s_missing[idx] = 0;
    bmu_soh_window_reset(&s_win[idx]);
}

/* ── Init ─────────────────────────────────────────────────────────── */

esp_err_t bmu_soh_init(void)
{
    if (s_ready) return ESP_OK;

    if (!s_win) {
        const size_t size = BMU_MAX_BATTERIES * sizeof(bmu_soh_window_t);
        s_win = (bmu_soh_window_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
        if (!s_win) s_win = (bmu_soh_window_t *)heap_caps_malloc(size, MALLOC_CAP_8BIT);
        if (!s_win) return ESP_ERR_NO_MEM;
    }

    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        reset_channel(i);
    }

    const tflite::Model *model = tflite::GetModel(model_start);
    if (!model) {
        ESP_LOGE(TAG, "Failed to load TFLite model");
        return ESP_FAIL;
    }
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG, "Model schema %lu != expected %d",
                 (unsigned long)model->version(), TFLITE_SCHEMA_VERSION);
        return ESP_FAIL;
    }

    /* Register only the ops our FPNN needs */
    static tflite::MicroMutableOpResolver<6> resolver;
    resolver.AddFullyConnected();
    resolver.AddReshape();
    resolver.AddQuantize();
    resolver.AddDequantize();
    resolver.AddLogistic();  /* Sigmoid */
    resolver.AddMul();       /* Polynomial expansion element-wise multiply */

    static tflite::MicroInterpreter interpreter(model, resolver, s_arena, kArenaSize);
    if (interpreter.AllocateTensors() != kTfLiteOk) {
        ESP_LOGE(TAG, "AllocateTensors failed");
        return ESP_FAIL;
    }

    s_interpreter = &interpreter;
    s_ready = true;

    ESP_LOGI(TAG, "TFLite Micro ready — arena %zu/%d bytes",
             interpreter.arena_used_bytes(), kArenaSize);
    return ESP_OK;
}

/* ── Inference ────────────────────────────────────────────────────── */

static float infer(const float normed[BMU_SOH_NUM_FEATURES])
{
    TfLiteTensor *input = s_interpreter->input(0);
    if (input->type == kTfLiteInt8) {
        const float scale = input->params.scale;
        const int zp = input->params.zero_point;
        int8_t *data = input->data.int8;
        for (int f = 0; f < BMU_SOH_NUM_FEATURES; f++) {
            int32_t q = (int32_t)(normed[f] / scale) + zp;
            if (q < -128) q = -128;
            if (q > 127) q = 127;
            data[f] = (int8_t)q;
        }
    } else {
        memcpy(input->data.f, normed, BMU_SOH_NUM_FEATURES * sizeof(float));
    }

    if (s_interpreter->Invoke() != kTfLiteOk) {
        ESP_LOGW(TAG, "Invoke failed");
        return -1.0f;
    }

    TfLiteTensor *output = s_interpreter->output(0);
    float soh;
    if (output->type == kTfLiteInt8) {
        soh = ((float)output->data.int8[0] - output->params.zero_point)
              * output->params.scale;
    } else {
        soh = output->data.f[0];
    }

    /* Clamp to [0, 1] */
    if (soh < 0.0f) soh = 0.0f;
    if (soh > 1.0f) soh = 1.0f;

    return soh;
}

/* ── Sampling ─────────────────────────────────────────────────────── */

/* Dernière mesure de la tâche de protection (200 ms) et compteurs Ah de la
 * tâche Ah : aucune lecture I2C supplémentaire. Faux si la mesure manque. */
static bool take_sample(bmu_battery_manager_t *mgr, bmu_protection_ctx_t *prot,
                        int idx, bmu_soh_sample_t *s)
{
    /* Une lecture en échec n'est pas 0 A : meas_ok tombe à faux. */
    if (!prot->meas_ok[idx]) return false;
    const float v_mv = bmu_protection_get_voltage(prot, idx);
    if (v_mv <= 1000.0f) return false; /* pas de tension connue */

    s->t_ms = esp_timer_get_time() / 1000;
    s->v_v  = v_mv / 1000.0f;
    s->i_a  = bmu_protection_get_current(prot, idx);
    /* Lus sous le mutex ici : les accesseurs rendent 0 s'il est occupé. */
    if (xSemaphoreTake(mgr->mutex, pdMS_TO_TICKS(20)) != pdTRUE) return false;
    s->ah_d = mgr->ah_discharge[idx];
    s->ah_c = mgr->ah_charge[idx];
    xSemaphoreGive(mgr->mutex);
    return true;
}

/* Un pas d'échantillonnage d'une voie. Le cache ne change qu'à la fin d'une
 * fenêtre (résultat ou -1), ou quand la voie est perdue. Vrai si une
 * inférence a tourné. */
static bool step_channel(bmu_battery_manager_t *mgr, bmu_protection_ctx_t *prot, int idx)
{
    if (!mgr->ina_devices[idx].ready) {
        reset_channel(idx);
        return false;
    }
    bmu_soh_sample_t sample;
    if (!take_sample(mgr, prot, idx, &sample)) {
        if (s_missing[idx] < BMU_SOH_MAX_MISSING) s_missing[idx]++;
        else reset_channel(idx);
        return false;
    }
    s_missing[idx] = 0;

    bool inferred = false;
    bmu_soh_window_t *w = &s_win[idx];
    if (bmu_soh_window_elapsed(w, sample.t_ms)) {
        /* Fenêtres disjointes, comme à l'apprentissage */
        float normed[BMU_SOH_NUM_FEATURES];
        float soh = -1.0f;
        if (bmu_soh_window_inputs(w, normed)) {
            soh = infer(normed);
            inferred = true;
        }
        s_soh_cache[idx] = soh;
        bmu_soh_window_reset(w);
    }
    bmu_soh_window_push(w, &sample);
    return inferred;
}

float bmu_soh_predict(bmu_battery_manager_t *mgr,
                      bmu_protection_ctx_t *prot,
                      int idx)
{
    if (!s_ready || !mgr || !prot || idx < 0 || idx >= mgr->nb_ina ||
        idx >= BMU_MAX_BATTERIES)
        return -1.0f;
    step_channel(mgr, prot, idx);
    return s_soh_cache[idx];
}

/* ── Batch update ─────────────────────────────────────────────────── */

void bmu_soh_update_all(bmu_battery_manager_t *mgr,
                        bmu_protection_ctx_t *prot,
                        int nb_ina)
{
    if (!s_ready || !mgr || !prot) return;
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        if (i >= nb_ina) {
            reset_channel(i);
        } else if (step_channel(mgr, prot, i)) {
            /* Durée d'une inférence non mesurée : la tâche idle (surveillée
             * par le chien de garde) tourne entre deux inférences. */
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

/* ── Task ─────────────────────────────────────────────────────────── */

static void soh_task(void *pv)
{
    (void)pv;
    bool stack_logged = false;
    TickType_t last_wake = xTaskGetTickCount();
    for (;;) {
        /* En retard : repartir de maintenant plutôt que rattraper en rafale
         * des échantillons sans intervalle de temps. */
        if (xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(BMU_SOH_SAMPLE_MS)) == pdFALSE) {
            last_wake = xTaskGetTickCount();
            vTaskDelay(1);
        }
        const int nb = s_mgr->nb_ina; /* suit le hotplug */
        bmu_soh_update_all(s_mgr, s_prot, nb);

        /* Une inférence a tourné dès qu'un résultat est en cache */
        bool inferred = false;
        for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
            if (s_soh_cache[i] >= 0.0f) inferred = true;
        }
        if (!stack_logged && inferred) {
            stack_logged = true;
            ESP_LOGI(TAG, "Pile libre minimale : %u octets",
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }
    }
}

esp_err_t bmu_soh_start_task(bmu_battery_manager_t *mgr,
                             bmu_protection_ctx_t *prot)
{
    if (!s_ready || !mgr || !prot) return ESP_ERR_INVALID_STATE;
    if (s_task != NULL) return ESP_OK;

    s_mgr = mgr;
    s_prot = prot;
    if (xTaskCreate(soh_task, "soh", CONFIG_BMU_SOH_TASK_STACK, NULL,
                    SOH_TASK_PRIORITY, &s_task) != pdPASS) {
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

float bmu_soh_get_cached(int idx)
{
    if (!s_ready || idx < 0 || idx >= BMU_MAX_BATTERIES) return -1.0f;
    return s_soh_cache[idx];
}
