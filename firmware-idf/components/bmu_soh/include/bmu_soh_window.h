#pragma once

/* Entrées du modèle SOH (pur, sans matériel, testé sur hôte).
 * Les définitions sont celles des scripts d'apprentissage :
 * scripts/ml/extract_features.py puis scripts/ml/adapt_features.py, dans
 * l'ordre FEATURE_COLS de scripts/ml/train_fpnn.py. La suite hôte
 * test_soh_features les compare à une référence produite par ces scripts. */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define BMU_SOH_NUM_FEATURES    13
/* Durée d'une fenêtre : extract_features.py --window 60. */
#define BMU_SOH_WINDOW_MS       60000
/* Cadence : ~60 échantillons par fenêtre à l'apprentissage (moyenne de
 * `samples` 59,8 dans la normalisation). */
#ifndef BMU_SOH_SAMPLE_MS
#ifdef CONFIG_BMU_SOH_SAMPLE_PERIOD_MS
#define BMU_SOH_SAMPLE_MS       CONFIG_BMU_SOH_SAMPLE_PERIOD_MS
#else
#define BMU_SOH_SAMPLE_MS       1000
#endif
#endif
#define BMU_SOH_WINDOW_CAPACITY 64
/* Choix firmware (pas dans les scripts) : 90 % d'une fenêtre à 1 Hz. */
#define BMU_SOH_MIN_SAMPLES     54
#define BMU_SOH_MAX_MISSING     (BMU_SOH_WINDOW_MS / BMU_SOH_SAMPLE_MS - BMU_SOH_MIN_SAMPLES)
/* extract_features.py : MIN_DELTA_I et borne haute de _estimate_r_internal. */
#define BMU_SOH_MIN_DELTA_I     0.1
#define BMU_SOH_MAX_R_OHM       10.0

static_assert(BMU_SOH_WINDOW_MS / BMU_SOH_SAMPLE_MS >= BMU_SOH_MIN_SAMPLES,
              "SOH: sample period too long to fill a training window");
static_assert(BMU_SOH_WINDOW_MS / BMU_SOH_SAMPLE_MS <= BMU_SOH_WINDOW_CAPACITY,
              "SOH: sample period too short for the window buffer");

/* Normalisation embarquée (commentaire d'origine : checkpoint fpnn_soh.pt du
 * 2026-04-08, absent du dépôt). */
static const float BMU_SOH_FEAT_MEANS[BMU_SOH_NUM_FEATURES] = {
    27.3286f, 0.3091f, 0.0820f, 0.4863f, -0.0699f, 0.0025f,
    0.1654f, 0.2979f, 27.0195f, 27.6376f, 0.9870f, 59.7926f, 0.5576f
};

static const float BMU_SOH_FEAT_STDS[BMU_SOH_NUM_FEATURES] = {
    1.5719f, 0.6584f, 0.8626f, 1.4825f, 0.5787f, 0.6206f,
    6.2368f, 5.2352f, 1.6740f, 1.7339f, 1.8827f, 21.1871f, 1.5358f
};

typedef struct {
    int64_t t_ms;
    float   v_v;             /* tension batterie, V */
    float   i_a;             /* courant, A, positif en décharge */
    float   ah_d, ah_c;      /* compteurs cumulés de décharge et de charge, Ah */
} bmu_soh_sample_t;

typedef struct {
    bmu_soh_sample_t s[BMU_SOH_WINDOW_CAPACITY];
    int n;
} bmu_soh_window_t;

static inline void bmu_soh_window_reset(bmu_soh_window_t *w) { w->n = 0; }

/* Vrai si un échantillon pris à now_ms appartient à la fenêtre suivante
 * (demi-période de marge pour la gigue d'ordonnancement). */
static inline bool bmu_soh_window_elapsed(const bmu_soh_window_t *w, int64_t now_ms)
{
    return w->n > 0 && now_ms - w->s[0].t_ms >= BMU_SOH_WINDOW_MS - BMU_SOH_SAMPLE_MS / 2;
}

static inline bool bmu_soh_window_push(bmu_soh_window_t *w, const bmu_soh_sample_t *s)
{
    if (w->n < 0 || w->n >= BMU_SOH_WINDOW_CAPACITY) return false;
    w->s[w->n++] = *s;
    return true;
}

/* Les 13 entrées brutes d'une fenêtre. Faux si l'une d'elles n'est pas
 * définie (NaN à l'apprentissage, ligne écartée) : moins de deux
 * échantillons, aucun intervalle de temps, ou aucune transition de charge
 * pour estimer R_internal. Double : l'écart-type d'une tension autour de 27 V
 * se perd en float. */
static inline bool bmu_soh_features(const bmu_soh_sample_t *s, int n,
                                    float out[BMU_SOH_NUM_FEATURES])
{
    if (!s || !out || n < 2 || n > BMU_SOH_WINDOW_CAPACITY) return false;

    double v_mean = 0, i_mean = 0;
    for (int k = 0; k < n; k++) {
        if (!isfinite(s[k].v_v) || !isfinite(s[k].i_a) ||
            !isfinite(s[k].ah_d) || !isfinite(s[k].ah_c)) return false;
        v_mean += s[k].v_v;
        i_mean += s[k].i_a;
    }
    v_mean /= n;
    i_mean /= n;

    double v_var = 0, i_var = 0;
    for (int k = 0; k < n; k++) {
        v_var += (s[k].v_v - v_mean) * (s[k].v_v - v_mean);
        i_var += (s[k].i_a - i_mean) * (s[k].i_a - i_mean);
    }
    const double v_std = sqrt(v_var / n);   /* np.nanstd : population */
    const double i_std = sqrt(i_var / n);

    double dv_dt = 0, di_dt = 0;
    double r[BMU_SOH_WINDOW_CAPACITY];
    int n_dt = 0, n_r = 0;
    for (int k = 1; k < n; k++) {
        const double dv = (double)s[k].v_v - s[k - 1].v_v;
        const double di = (double)s[k].i_a - s[k - 1].i_a;
        const double dt = (s[k].t_ms - s[k - 1].t_ms) / 1000.0;
        if (dt > 0) {
            dv_dt += dv / dt;
            di_dt += di / dt;
            n_dt++;
        }
        if (fabs(di) > BMU_SOH_MIN_DELTA_I) {
            const double est = fabs(dv / di);
            if (est > 0 && est < BMU_SOH_MAX_R_OHM) {
                int j = n_r++;               /* insertion triée */
                for (; j > 0 && r[j - 1] > est; j--) r[j] = r[j - 1];
                r[j] = est;
            }
        }
    }
    if (n_dt == 0 || n_r == 0) return false;

    out[0]  = (float)v_mean;
    out[1]  = (float)v_std;
    out[2]  = (float)i_mean;
    out[3]  = (float)i_std;
    out[4]  = (float)(dv_dt / n_dt);
    out[5]  = (float)(di_dt / n_dt);
    out[6]  = (float)((double)s[n - 1].ah_d - s[0].ah_d);
    out[7]  = (float)((double)s[n - 1].ah_c - s[0].ah_c);
    out[8]  = (float)(v_mean - v_std);       /* V_min d'adapt_features.py */
    out[9]  = (float)(v_mean + v_std);       /* V_max */
    out[10] = (float)(fabs(i_mean) + i_std); /* I_max */
    out[11] = (float)n;
    out[12] = (float)((r[(n_r - 1) / 2] + r[n_r / 2]) / 2.0); /* médiane */
    return true;
}

static inline void bmu_soh_normalise(const float raw[BMU_SOH_NUM_FEATURES],
                                     float normed[BMU_SOH_NUM_FEATURES])
{
    for (int f = 0; f < BMU_SOH_NUM_FEATURES; f++) {
        normed[f] = (raw[f] - BMU_SOH_FEAT_MEANS[f]) / BMU_SOH_FEAT_STDS[f];
    }
}

/* Entrées normalisées d'une fenêtre terminée. Faux (aucune inférence) si elle
 * est incomplète, si un compteur Ah a reculé (remise à zéro au hotplug) ou si
 * une entrée n'est pas définie. */
static inline bool bmu_soh_window_inputs(const bmu_soh_window_t *w,
                                         float normed[BMU_SOH_NUM_FEATURES])
{
    if (!w || w->n < BMU_SOH_MIN_SAMPLES || w->n > BMU_SOH_WINDOW_CAPACITY) return false;
    for (int k = 1; k < w->n; k++) {
        if (w->s[k].ah_d < w->s[k - 1].ah_d || w->s[k].ah_c < w->s[k - 1].ah_c) return false;
    }
    float raw[BMU_SOH_NUM_FEATURES];
    if (!bmu_soh_features(w->s, w->n, raw)) return false;
    bmu_soh_normalise(raw, normed);
    return true;
}
