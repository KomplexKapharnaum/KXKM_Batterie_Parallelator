#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

/* Durée d'une fenêtre d'apprentissage : scripts/ml/extract_features.py,
 * --window 60 (défaut, repris par remote_kxkm_ai_pipeline.sh). */
#define BMU_SOH_WINDOW_MS 60000

/* Fenêtre glissante des caractéristiques SOH d'une voie (pur, testable). */
typedef struct {
    float v_sum, v_sq_sum;
    float i_sum, i_sq_sum;
    float v_min, v_max, i_max;
    float prev_v, prev_i;
    int   n;
    int64_t start_ms;
} bmu_soh_accum_t;

static inline void bmu_soh_window_reset(bmu_soh_accum_t *a)
{
    *a = bmu_soh_accum_t{};
    a->v_min = 99999.0f;
}

/* Ajoute un échantillon. Vrai si la fenêtre permet une inférence ; dv et di
 * sont les écarts avec l'échantillon précédent. */
static inline bool bmu_soh_window_push(bmu_soh_accum_t *a, float v, float i_a, int64_t now_ms,
                                       float *dv, float *di)
{
    /* Fenêtres disjointes, comme à l'apprentissage */
    if (a->n > 0 && now_ms - a->start_ms >= BMU_SOH_WINDOW_MS) bmu_soh_window_reset(a);
    if (a->n == 0) a->start_ms = now_ms;
    const float prev_v = a->prev_v, prev_i = a->prev_i;
    a->prev_v = v;
    a->prev_i = i_a;

    a->v_sum += v;
    a->v_sq_sum += v * v;
    a->i_sum += i_a;
    a->i_sq_sum += i_a * i_a;
    if (v < a->v_min) a->v_min = v;
    if (v > a->v_max) a->v_max = v;
    if (fabsf(i_a) > a->i_max) a->i_max = fabsf(i_a);
    a->n++;

    if (a->n < 2) return false;
    *dv = v - prev_v;
    *di = i_a - prev_i;
    return true;
}
