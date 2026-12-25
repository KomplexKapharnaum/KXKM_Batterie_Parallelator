#include "bmu_protection.h"
#include "bmu_i2c.h"
#include "bmu_protection_store.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_task_wdt.h"
#include <cmath>
#include <cstring>

static const char *TAG = "BATT";

/* Un seuil au-delà de la pleine échelle INA237 ne déclencherait jamais. */
static_assert((long long)BMU_MAX_CURRENT_MA < INA237_CURRENT_FULL_SCALE_MA,
              "BMU_MAX_CURRENT_MA dépasse le courant mesurable par l'INA237");
static_assert((long long)BMU_OVERCURRENT_FACTOR * BMU_MAX_CURRENT_MA
                  <= 900LL * INA237_CURRENT_FULL_SCALE_MA,
              "seuil d'erreur de surintensité au-delà de 90 % de la pleine échelle "
              "INA237 : baisser BMU_MAX_CURRENT_MA ou BMU_OVERCURRENT_FACTOR");

/* Tension suspecte : au-delà de ce niveau, ou d'un tel saut (en dixièmes) par
 * rapport à la dernière valeur acceptée. */
#define V_SUSPECT_MV          35000
#define V_JUMP_LOW_TENTHS     7
#define V_JUMP_HIGH_TENTHS    13

/* Profil de chimie compilé : jamais plus permissif que 24 000 - 30 000 mV. */
static_assert(BMU_MIN_VOLTAGE_MV < BMU_RETURN_VOLTAGE_MV &&
                  BMU_RETURN_VOLTAGE_MV < BMU_MAX_VOLTAGE_MV,
              "seuils du profil : bas < retour < haut");
static_assert(BMU_RETURN_VOLTAGE_MV < BMU_OV_RETURN_VOLTAGE_MV &&
                  BMU_OV_RETURN_VOLTAGE_MV < BMU_MAX_VOLTAGE_MV,
              "seuils du profil : retour bas < retour haut < coupure haute");
static_assert(BMU_MIN_VOLTAGE_MV >= 24000, "seuil bas sous 24 000 mV");
static_assert(BMU_MAX_VOLTAGE_MV <= BMU_ABS_MAX_VOLTAGE_MV, "seuil haut au-dessus de 30 000 mV");
/* Un saut entre deux valeurs de la plage n'est pas tenu pour un parasite. */
static_assert(BMU_MAX_VOLTAGE_MV < V_SUSPECT_MV &&
                  BMU_MAX_VOLTAGE_MV * 10 < BMU_MIN_VOLTAGE_MV * V_JUMP_HIGH_TENTHS &&
                  BMU_MIN_VOLTAGE_MV * 10 > BMU_MAX_VOLTAGE_MV * V_JUMP_LOW_TENTHS,
              "seuils du profil incompatibles avec le filtre de tension suspecte");
static_assert(BMU_STRAY_RELEASE_MA < BMU_STRAY_CURRENT_MA &&
                  BMU_STRAY_CURRENT_MA < BMU_MAX_CURRENT_MA,
              "voie passante : retour < détection < courant maximal");

/* Milliseconds since boot */
static int64_t now_ms(void) { return esp_timer_get_time() / 1000; }

/* Ajoute les verrous mémorisés à ceux déjà posés. */
static void apply_stored(bmu_protection_ctx_t *ctx, const bmu_persist_t *stored)
{
    if (stored->fleet_overload) ctx->fleet_overload = true;
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        if (stored->flags[i] & BMU_PERSIST_ERROR) ctx->error_latched[i] = true;
        if (stored->flags[i] & BMU_PERSIST_OFF) ctx->operator_off[i] = true;
        if (stored->flags[i] & BMU_PERSIST_LOCKED) {
            ctx->locked[i] = true;
            if (stored->nb_switch[i] > ctx->nb_switch[i]) ctx->nb_switch[i] = stored->nb_switch[i];
        }
    }
}

esp_err_t bmu_protection_init(bmu_protection_ctx_t *ctx,
                               bmu_ina237_t *ina, uint8_t nb_ina,
                               bmu_tca9535_handle_t *tca, uint8_t nb_tca)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->ina_devices = ina;
    ctx->tca_devices = tca;
    ctx->nb_ina = nb_ina;
    ctx->nb_tca = nb_tca;
    ctx->state_mutex = xSemaphoreCreateMutex();
    configASSERT(ctx->state_mutex != NULL);

    /* Verrous relus avant toute fermeture */
    bmu_persist_t stored;
    const esp_err_t load = bmu_protection_store_load(&stored);
    ctx->store_ok = (load == ESP_OK);
    if (!ctx->store_ok) {
        ESP_LOGE(TAG, "Verrous illisibles (%s) : aucune fermeture", esp_err_to_name(load));
        memset(&stored, 0, sizeof(stored));
    }

    apply_stored(ctx, &stored);
    ctx->overload_worst = -1;
    ctx->deferred = -1;

    /* All batteries start DISCONNECTED, health at max */
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        ctx->battery_state[i] = ctx->error_latched[i] ? BMU_STATE_ERROR
                                : ctx->locked[i]      ? BMU_STATE_LOCKED
                                                      : BMU_STATE_DISCONNECTED;
        /* Un redémarrage a pu suivre une coupure non encore mémorisée : le
         * délai de reconnexion court depuis maintenant sur toutes les voies. */
        ctx->cut_seen[i] = true;
        ctx->cut_time_ms[i] = now_ms();
        ctx->open_since_ms[i] = now_ms();
        ctx->ina_health[i].score = BMU_HEALTH_SCORE_INIT;
        ctx->ina_health[i].consec_fails = 0;
    }

    ESP_LOGI(TAG, "Protection init: %d INA, %d TCA", nb_ina, nb_tca);
    ESP_LOGI(TAG, "Profil %s : coupure %d / %d mV, retour %d mV", BMU_CHEMISTRY_NAME,
             BMU_MIN_VOLTAGE_MV, BMU_MAX_VOLTAGE_MV, BMU_RETURN_VOLTAGE_MV);
    ESP_LOGI(TAG, "Retour après surtension : %d mV", BMU_OV_RETURN_VOLTAGE_MV);
    return ESP_OK;
}

/* ── Association par adresse ───────────────────────────────────────── */
void bmu_protection_place_by_address(bmu_ina237_t ina[BMU_MAX_BATTERIES], uint8_t *nb_ina,
                                     bmu_tca9535_handle_t tca[BMU_MAX_TCA], uint8_t *nb_tca)
{
    bmu_ina237_t found_ina[INA237_MAX_DEVICES] = {};
    bmu_tca9535_handle_t found_tca[BMU_MAX_TCA] = {};
    const int ni = *nb_ina < INA237_MAX_DEVICES ? *nb_ina : INA237_MAX_DEVICES;
    const int nt = *nb_tca < BMU_MAX_TCA ? *nb_tca : BMU_MAX_TCA;
    for (int i = 0; i < ni; i++) found_ina[i] = ina[i];
    for (int t = 0; t < nt; t++) found_tca[t] = tca[t];
    memset(ina, 0, BMU_MAX_BATTERIES * sizeof(*ina));
    memset(tca, 0, BMU_MAX_TCA * sizeof(*tca));

    int boards = 0;
    for (int i = 0; i < ni; i++) {
        const int slot = found_ina[i].addr - INA237_ADDR_MIN;
        if (!found_ina[i].ready || slot < 0 || slot >= INA237_MAX_DEVICES) continue;
        ina[slot] = found_ina[i];
        if (slot / 4 + 1 > boards) boards = slot / 4 + 1;
    }
    for (int t = 0; t < nt; t++) {
        const int board = found_tca[t].addr - TCA9535_BASE_ADDR;
        if (found_tca[t].dev == NULL || board < 0 || board >= BMU_MAX_TCA) continue;
        tca[board] = found_tca[t];
        if (board + 1 > boards) boards = board + 1;
    }
    *nb_tca = (uint8_t)boards;
    *nb_ina = (uint8_t)(boards * 4);
}

static bool tca_present(const bmu_tca9535_handle_t *tca)
{
    return tca->dev != NULL && !tca->lost;
}

bool bmu_protection_topology_complete(const bmu_ina237_t *ina, uint8_t nb_ina,
                                      const bmu_tca9535_handle_t *tca, uint8_t nb_tca)
{
    bool any = false;
    const int boards = (nb_ina + 3) / 4 > nb_tca ? (nb_ina + 3) / 4 : nb_tca;
    for (int b = 0; b < boards; b++) {
        const bool has_tca = b < nb_tca && tca_present(&tca[b]);
        int sensors = 0;
        for (int i = 4 * b; i < 4 * b + 4 && i < nb_ina; i++) {
            if (ina[i].ready) sensors++;
        }
        if (!has_tca && sensors == 0) continue; /* carte absente en entier */
        if (!has_tca || sensors != 4) return false;
        any = true;
    }
    return any;
}

/* La tâche de protection peut lire les tableaux pendant que le hotplug les
 * modifie (préemption ou second cœur) : compteur de séquence, impair pendant la
 * modification. */
bool bmu_protection_topology_ok(const bmu_protection_ctx_t *ctx)
{
    const uint32_t seq = __atomic_load_n(&ctx->topology_seq, __ATOMIC_SEQ_CST);
    if (seq & 1) return ctx->topology_held_ok;
    const bool ok = bmu_protection_topology_complete(ctx->ina_devices, ctx->nb_ina,
                                                     ctx->tca_devices, ctx->nb_tca);
    if (__atomic_load_n(&ctx->topology_seq, __ATOMIC_SEQ_CST) != seq) {
        return ctx->topology_held_ok;
    }
    return ok;
}

void bmu_protection_topology_update_begin(bmu_protection_ctx_t *ctx)
{
    ctx->topology_held_ok = bmu_protection_topology_ok(ctx);
    __atomic_add_fetch(&ctx->topology_seq, 1, __ATOMIC_SEQ_CST);
}

void bmu_protection_topology_update_end(bmu_protection_ctx_t *ctx)
{
    __atomic_add_fetch(&ctx->topology_seq, 1, __ATOMIC_SEQ_CST);
}

bool bmu_protection_channel_present(const bmu_protection_ctx_t *ctx, int idx)
{
    return idx >= 0 && idx < ctx->nb_ina && idx / 4 < ctx->nb_tca &&
           ctx->ina_devices[idx].ready && tca_present(&ctx->tca_devices[idx / 4]);
}

static bool may_switch_on(const bmu_protection_ctx_t *ctx, int idx)
{
    return bmu_protection_channel_present(ctx, idx) && !ctx->channel_hold[idx];
}

/* ── Commande OFF sans temporisation, à répéter sans crainte ────────
 * Le pilote TCA9535 ne réécrit pas une sortie déjà confirmée à OFF : tant que
 * l'écriture a réussi, l'appel ne coûte aucune transaction I2C. */
static esp_err_t force_off(bmu_protection_ctx_t *ctx, int idx)
{
    if (idx < 0 || idx / 4 >= ctx->nb_tca || ctx->tca_devices[idx / 4].dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    if (tca_present(&ctx->tca_devices[idx / 4])) ctx->removal_confirmed[idx] = false;

    esp_err_t ret = bmu_tca9535_switch_battery(&ctx->tca_devices[idx / 4], idx % 4, false);
    if (ret != ESP_OK) {
        ctx->off_fail_count[idx]++;
        /* Peut-être passante, sauf carte déclarée retirée */
        ctx->off_unconfirmed[idx] = !ctx->removal_confirmed[idx];
        if (!ctx->removal_confirmed[idx]) ctx->closed[idx] = true;
        if (ctx->off_log_ms[idx] == 0 || now_ms() - ctx->off_log_ms[idx] >= BMU_OFF_LOG_PERIOD_MS) {
            ctx->off_log_ms[idx] = now_ms() > 0 ? now_ms() : 1;
            ESP_LOGE(TAG, "BAT[%d] OFF non confirmé (%s), %lu échecs — nouvel essai à chaque cycle",
                     idx + 1, esp_err_to_name(ret), (unsigned long)ctx->off_fail_count[idx]);
        }
        return ret;
    }
    ctx->off_log_ms[idx] = 0;
    ctx->off_unconfirmed[idx] = false;
    if (ctx->closed[idx]) {
        ctx->open_since_ms[idx] = now_ms();
        ctx->quiet_count[idx] = 0;
    }
    ctx->closed[idx] = false;
    /* Seule la coupure d'une voie réellement commandée arme le délai : un échec
     * sur une voie restée ouverte ne le réarme pas. */
    if (ctx->was_on[idx]) {
        ctx->was_on[idx] = false;
        ctx->cut_done = true;
        ctx->cut_seen[idx] = true;
        ctx->cut_time_ms[idx] = now_ms(); /* le délai de reconnexion part d'ici */
    }
    return ESP_OK;
}

/* Cause d'une coupure, à noter avant l'ordre OFF : seulement pour une voie
 * commandée fermée, au premier ordre (les nouveaux essais gardent l'origine). */
static void note_cut(bmu_protection_ctx_t *ctx, int idx, bmu_cut_cause_t cause)
{
    if (!ctx->was_on[idx] || ctx->off_unconfirmed[idx]) return;
    ctx->cut_cause[idx] = cause;
    /* Le seuil de retour n'est exigé qu'après relecture, tous les OFF partis */
    if (cause == BMU_CUT_UNDERVOLTAGE) ctx->uv_check_mask |= 1u << idx;
    /* Surtension : la cause elle-même n'est posée qu'après relecture, une
     * lecture parasite coupe sans la laisser */
    if (cause == BMU_CUT_OVERVOLTAGE) {
        ctx->cut_cause[idx] = BMU_CUT_NONE;
        ctx->ov_check_mask |= 1u << idx;
    }
}

/* Lève l'alerte d'une voie ; elle ne retombe que par bmu_protection_end_forced()
 * ou au redémarrage. */
static void set_stray(bmu_protection_ctx_t *ctx, int idx)
{
    ctx->stray_count[idx] = 0;
    if (ctx->stray_current[idx]) return;
    ctx->stray_current[idx] = true;
    ESP_LOGW(TAG, "BAT[%d] passante hors commande (%.3f A) : marche forcée ou MOSFET",
             idx + 1, ctx->battery_currents[idx]);
}

/* LED d'une voie ; sans effet si le TCA9535 n'est plus là. */
static void led(bmu_protection_ctx_t *ctx, int idx, bool red, bool green)
{
    if (idx / 4 < ctx->nb_tca && tca_present(&ctx->tca_devices[idx / 4])) {
        bmu_tca9535_set_led(&ctx->tca_devices[idx / 4], idx % 4, red, green);
    }
}

static bool is_connected_state(bmu_battery_state_t st)
{
    return st == BMU_STATE_CONNECTED || st == BMU_STATE_RECONNECTING;
}

/* Un verrou l'emporte sur l'état demandé. */
static bmu_battery_state_t latched_or(const bmu_protection_ctx_t *ctx, int idx,
                                      bmu_battery_state_t st)
{
    if (ctx->error_latched[idx]) return BMU_STATE_ERROR;
    if (ctx->locked[idx]) return BMU_STATE_LOCKED;
    return st;
}

/* Connectée pour de bon : état, sortie fermée et aucun verrou. */
static bool is_live(const bmu_protection_ctx_t *ctx, int idx, bmu_battery_state_t st)
{
    return is_connected_state(st) && ctx->closed[idx] &&
           !ctx->error_latched[idx] && !ctx->locked[idx];
}

/* L'état suit la sortie : écrit même si le mutex n'est pas obtenu. */
static void set_state(bmu_protection_ctx_t *ctx, int idx, bmu_battery_state_t st)
{
    const bool taken = xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(100)) == pdTRUE;
    ctx->battery_state[idx] = latched_or(ctx, idx, st);
    if (taken) xSemaphoreGive(ctx->state_mutex);
}

/* Écrit les verrous s'ils ont changé, une fois en fin de cycle : toujours après
 * tous les ordres d'ouverture. Illisibles au démarrage, ils ne sont pas écrasés. */
static void persist_flush(bmu_protection_ctx_t *ctx)
{
    if (!ctx->store_ok || !ctx->store_dirty || now_ms() < ctx->store_retry_ms) return;

    bmu_persist_t p = {};
    p.version = BMU_PERSIST_VERSION;
    p.fleet_overload = ctx->fleet_overload;
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        if (ctx->error_latched[i]) p.flags[i] |= BMU_PERSIST_ERROR;
        /* Un ON en attente ne lève pas l'arrêt mémorisé */
        if (ctx->operator_off[i] || (ctx->pending_was_off & (1u << i))) p.flags[i] |= BMU_PERSIST_OFF;
        if (ctx->locked[i]) {
            p.flags[i] |= BMU_PERSIST_LOCKED;
            p.nb_switch[i] = (uint8_t)(ctx->nb_switch[i] > 255 ? 255 : ctx->nb_switch[i]);
        }
    }
    const esp_err_t ret = bmu_protection_store_save(&p);
    if (ret == ESP_OK) {
        ctx->store_dirty = false;
    } else {
        ctx->store_retry_ms = now_ms() + BMU_STORE_RETRY_MS;
        ESP_LOGE(TAG, "Verrous non écrits (%s) — nouvel essai", esp_err_to_name(ret));
    }
}

/* Publie une voie coupée par sa règle, l'ordre OFF étant déjà parti. */
static void publish_cut(bmu_protection_ctx_t *ctx, int idx)
{
    ctx->overload_reclose[idx] = false; /* sa refermeture sera comptée */
    led(ctx, idx, true, false);
    set_state(ctx, idx, BMU_STATE_DISCONNECTED);
}

/* Coupe la voie et la publie ouverte, ordre confirmé ou non. */
static void cut(bmu_protection_ctx_t *ctx, int idx, bmu_cut_cause_t cause)
{
    note_cut(ctx, idx, cause);
    force_off(ctx, idx);
    publish_cut(ctx, idx);
}

/* L'ordre OFF est déjà parti. */
static void latch_error(bmu_protection_ctx_t *ctx, int idx, bmu_cut_cause_t cause)
{
    if (!ctx->error_latched[idx]) {
        ctx->error_latched[idx] = true;
        ctx->error_cause[idx] = cause;
        ctx->store_dirty = true;
    }
    ctx->rint_open[idx] = false;
    ctx->overload_reclose[idx] = false;
    set_state(ctx, idx, BMU_STATE_ERROR);
}

static void latch_locked(bmu_protection_ctx_t *ctx, int idx, bool already_open)
{
    ESP_LOGW(TAG, "BAT[%d] LOCKED (nb_switch=%d, max=%d)",
             idx + 1, ctx->nb_switch[idx], BMU_NB_SWITCH_MAX);
    ctx->locked[idx] = true;
    ctx->store_dirty = true;
    ctx->rint_open[idx] = false;
    if (!already_open) {
        note_cut(ctx, idx, BMU_CUT_SWITCH_COUNT);
        force_off(ctx, idx);
    }
    publish_cut(ctx, idx);
}

/* ── Helper: is voltage within [min, max] range (mV) ──────────────── */
static bool is_voltage_in_range(float voltage_mv)
{
    return voltage_mv >= BMU_MIN_VOLTAGE_MV && voltage_mv <= BMU_MAX_VOLTAGE_MV;
}

/* ── Helper: is |current| within max (mA→A conversion) ────────────── */
static bool is_current_in_range(float current_a)
{
    return fabs(current_a) <= BMU_MAX_CURRENT_MA / 1000.0f;
}

#define CLOSE_IGNORE_OPERATOR_OFF 0x01  /* ON demandé par l'opérateur */
#define CLOSE_AFTER_RINT          0x02  /* refermeture après mesure R_int */
#define CLOSE_IGNORE_RETURN       0x04  /* ON opérateur : mise en charge sous le retour */

/* ── Référence de tension ────────────────────────────────────────────
 * Politique de fermeture, isolée du reste. Bus ouvert : le groupe le plus
 * nombreux dans une fenêtre BMU_VOLTAGE_DIFF_MV. Bus alimenté : écart avec la
 * tension de bus estimée, dans les deux sens. */

/* Au moins une voie passante hors commande : plus aucune fermeture
 * automatique. */
static bool any_stray(const bmu_protection_ctx_t *ctx)
{
    for (int j = 0; j < BMU_MAX_BATTERIES; j++) {
        if (ctx->stray_current[j]) return true;
    }
    return false;
}

/* Aucune voie commandée fermée ou peut-être passante : attente et sélection du
 * groupe, même si une voie passante hors commande alimente le bus. */
static bool no_commanded_channel(const bmu_protection_ctx_t *ctx)
{
    for (int j = 0; j < BMU_MAX_BATTERIES; j++) {
        if (ctx->closed[j]) return false;
    }
    return true;
}

/* Une voie ouverte vient de porter plus que le seuil de détection, sans alerte
 * encore confirmée. */
static bool stray_suspected(const bmu_protection_ctx_t *ctx)
{
    for (int j = 0; j < BMU_MAX_BATTERIES; j++) {
        if (ctx->stray_count[j] != 0) return true;
    }
    return false;
}

/* Chaque voie présente et ouverte a été mesurée assez de fois sous le seuil de
 * retour depuis son ouverture pour qu'on sache qu'elle n'alimente pas le bus. */
static bool open_channels_observed(const bmu_protection_ctx_t *ctx)
{
    for (int j = 0; j < ctx->nb_ina; j++) {
        if (ctx->closed[j] || !bmu_protection_channel_present(ctx, j)) continue;
        if (ctx->quiet_count[j] < BMU_STRAY_CONFIRM_CYCLES) return false;
    }
    return true;
}

/* Rien ne donne une tension au bus. */
static bool bus_unpowered(const bmu_protection_ctx_t *ctx)
{
    return no_commanded_channel(ctx) && !any_stray(ctx);
}

/* Moyenne de (tension mesurée - courant x résistance aval) sur les voies
 * commandées fermées (A x mohm = mV). Une voie passante hors commande, mesurée
 * côté batterie, peut différer du bus : elle ne sert que s'il n'y a aucune voie
 * commandée. Le signe suppose une décharge positive : sens du courant à
 * vérifier au banc. */
static esp_err_t bus_estimate(const bmu_protection_ctx_t *ctx, float *bus_mv)
{
    bool commanded = false;
    for (int j = 0; j < BMU_MAX_BATTERIES; j++) {
        /* Carte perdue : peut-être passante, mais ne donne pas la tension */
        if (ctx->closed[j] && tca_present(&ctx->tca_devices[j / 4])) commanded = true;
    }
    int references = 0;
    float sum_mv = 0;
    for (int j = 0; j < BMU_MAX_BATTERIES; j++) {
        if (!(commanded ? ctx->closed[j] : ctx->stray_current[j])) continue;
        if (!tca_present(&ctx->tca_devices[j / 4])) continue;
        /* Voie passante non mesurée : bus inconnu */
        if (!ctx->meas_ok[j] || ctx->battery_voltages[j] <= 0) return ESP_ERR_INVALID_STATE;
        sum_mv += ctx->battery_voltages[j] - ctx->battery_currents[j] * BMU_DOWNSTREAM_MOHM;
        references++;
    }
    if (references == 0) return ESP_ERR_INVALID_STATE;
    *bus_mv = sum_mv / references;
    return ESP_OK;
}

static esp_err_t reference_check(const bmu_protection_ctx_t *ctx, float v_mv)
{
    if (bus_unpowered(ctx)) return ESP_OK;
    float bus_mv = 0;
    const esp_err_t ret = bus_estimate(ctx, &bus_mv);
    if (ret != ESP_OK) return ret;
    return fabs(v_mv - bus_mv) > BMU_VOLTAGE_DIFF_MV ? ESP_ERR_INVALID_STATE : ESP_OK;
}

/* Parmi les candidates, la fenêtre qui en contient le plus. À égalité : la plus
 * haute en tension sur bus ouvert, la plus proche du bus (bus_mv > 0) sinon. */
static uint32_t largest_group(const bmu_protection_ctx_t *ctx, uint32_t candidates, float bus_mv)
{
    uint32_t best = 0;
    int best_count = 0;
    float best_score = 0;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!(candidates & (1u << i))) continue;
        const float low_mv = ctx->battery_voltages[i];
        uint32_t group = 0;
        int count = 0;
        float sum_mv = 0;
        for (int j = 0; j < ctx->nb_ina; j++) {
            const float v_mv = ctx->battery_voltages[j];
            if ((candidates & (1u << j)) && v_mv >= low_mv && v_mv - low_mv <= BMU_VOLTAGE_DIFF_MV) {
                group |= 1u << j;
                count++;
                sum_mv += v_mv;
            }
        }
        const float score = bus_mv > 0 ? -fabs(sum_mv / count - bus_mv) : low_mv;
        if (count > best_count || (count == best_count && score > best_score)) {
            best = group;
            best_count = count;
            best_score = score;
        }
    }
    return best;
}

/* ── Fermeture autorisée : seul juge de tous les chemins ──────────────
 * Reconnexion automatique, ON manuel et refermeture après R_int.
 * ESP_ERR_NOT_ALLOWED : verrou ; ESP_ERR_NOT_FINISHED : attendre (délai ou
 * ouverture non confirmée) ; ESP_ERR_INVALID_STATE : conditions non remplies. */

/* Toutes les conditions propres à la voie et au parc, hors tension de bus. */
static esp_err_t channel_ready(const bmu_protection_ctx_t *ctx, int idx, unsigned opts)
{
    if (!ctx->store_ok) return ESP_ERR_INVALID_STATE;
    if (ctx->fleet_overload || ctx->error_latched[idx] || ctx->locked[idx] ||
        ctx->nb_switch[idx] > BMU_NB_SWITCH_MAX) {
        return ESP_ERR_NOT_ALLOWED;
    }
    if (ctx->close_fail[idx] >= BMU_CLOSE_FAIL_MAX) return ESP_ERR_NOT_ALLOWED;
    if (ctx->operator_off[idx] && !(opts & CLOSE_IGNORE_OPERATOR_OFF)) return ESP_ERR_INVALID_STATE;
    if (ctx->rint_open[idx] && !(opts & CLOSE_AFTER_RINT)) return ESP_ERR_INVALID_STATE;
    if (!may_switch_on(ctx, idx) || !bmu_protection_topology_ok(ctx)) return ESP_ERR_INVALID_STATE;
    if (!ctx->meas_ok[idx]) return ESP_ERR_INVALID_STATE;

    const float v_mv = ctx->battery_voltages[idx];
    if (!is_voltage_in_range(v_mv) || !is_current_in_range(ctx->battery_currents[idx])) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Reconnexion automatique après une coupure pour sous-tension */
    if (ctx->return_required[idx] && v_mv < BMU_RETURN_VOLTAGE_MV &&
        !(opts & CLOSE_IGNORE_RETURN)) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Reconnexion automatique après une coupure pour surtension */
    if (ctx->ov_return_required[idx] && v_mv >= BMU_OV_RETURN_VOLTAGE_MV &&
        !(opts & CLOSE_IGNORE_RETURN)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!bmu_i2c_health_can_reconnect(&ctx->ina_health[idx])) return ESP_ERR_INVALID_STATE;
    if (ctx->off_unconfirmed[idx]) return ESP_ERR_NOT_FINISHED;
    if (ctx->cut_seen[idx] && now_ms() - ctx->cut_time_ms[idx] <= BMU_RECONNECT_DELAY_MS) {
        return ESP_ERR_NOT_FINISHED;
    }
    return ESP_OK;
}

/* Bus ouvert : tant qu'une voie présente et utilisable a son délai en cours,
 * rien ne se ferme, sinon la première échue porterait seule la charge. Sa mesure
 * instantanée n'est pas regardée. Attente bornée par le délai : sur un bus
 * ouvert, rien ne le réarme. */
static bool bus_waiting(const bmu_protection_ctx_t *ctx, int except)
{
    for (int j = 0; j < ctx->nb_ina; j++) {
        if (j == except || !may_switch_on(ctx, j)) continue;
        if (ctx->error_latched[j] || ctx->locked[j] || ctx->operator_off[j] ||
            ctx->close_fail[j] >= BMU_CLOSE_FAIL_MAX) {
            continue;
        }
        /* Compteur au maximum : elle sera verrouillée, pas fermée */
        if (ctx->nb_switch[j] >= BMU_NB_SWITCH_MAX && !ctx->overload_reclose[j] &&
            !(ctx->charge_mask & (1u << j))) {
            continue;
        }
        if (ctx->cut_seen[j] && now_ms() - ctx->cut_time_ms[j] <= BMU_RECONNECT_DELAY_MS) return true;
    }
    return false;
}

static esp_err_t close_allowed(const bmu_protection_ctx_t *ctx, int idx, unsigned opts)
{
    const esp_err_t ret = channel_ready(ctx, idx, opts);
    if (ret != ESP_OK) return ret;
    if (any_stray(ctx)) return ESP_ERR_INVALID_STATE;
    if (stray_suspected(ctx)) return ESP_ERR_NOT_FINISHED;
    if (no_commanded_channel(ctx) && !open_channels_observed(ctx)) return ESP_ERR_NOT_FINISHED;
    if (no_commanded_channel(ctx) && bus_waiting(ctx, idx)) return ESP_ERR_NOT_FINISHED;
    return reference_check(ctx, ctx->battery_voltages[idx]);
}

/* Ferme des voies déjà autorisées : une écriture par carte, sans attente entre
 * elles, pour qu'aucune ne porte seule le courant du bus. Rend le masque des
 * voies fermées ; un ordre non confirmé est suivi d'un OFF. */
static uint32_t close_group(bmu_protection_ctx_t *ctx, uint32_t group)
{
    uint32_t done = 0;
    for (int t = 0; t < ctx->nb_tca; t++) {
        const uint8_t channels = (group >> (4 * t)) & 0x0F;
        if (channels == 0) continue;
        for (int ch = 0; ch < 4; ch++) {
            if (channels & (1u << ch)) {
                ctx->closed[4 * t + ch] = true;
                ctx->was_on[4 * t + ch] = true;
            }
        }
        const esp_err_t ret = bmu_tca9535_close_channels(&ctx->tca_devices[t], channels);
        if (ret == ESP_OK) {
            done |= (uint32_t)channels << (4 * t);
        } else {
            ESP_LOGE(TAG, "Carte %d : ON non confirmé (%s) — voies recoupées", t, esp_err_to_name(ret));
        }
    }

    uint32_t refused = 0;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!(group & (1u << i))) continue;
        /* Maintien posé par le hotplug pendant l'ordre, ou écriture refusée */
        if (!(done & (1u << i))) {
            if (ctx->close_fail[i] < BMU_CLOSE_FAIL_MAX) ctx->close_fail[i]++;
            ctx->failed_mask |= 1u << i;
        } else if (may_switch_on(ctx, i)) {
            continue;
        }
        done &= ~(1u << i);
        refused |= 1u << i;
        note_cut(ctx, i, BMU_CUT_CLOSE_FAILED);
        force_off(ctx, i);
    }
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (refused & (1u << i)) {
            led(ctx, i, true, false);
            set_state(ctx, i, BMU_STATE_DISCONNECTED);
        }
        if (!(done & (1u << i))) continue;
        ctx->closed[i] = true;
        ctx->off_unconfirmed[i] = false;
        ctx->overload_reclose[i] = false;
        ctx->close_fail[i] = 0;
        ctx->return_required[i] = false;
        ctx->ov_return_required[i] = false;
        ctx->charge_mask &= ~(1u << i);
        ctx->charge_lifted &= ~(1u << i);
        ctx->stray_count[i] = 0;
        ctx->connected_since_ms[i] = now_ms();
        set_state(ctx, i, BMU_STATE_RECONNECTING);
        led(ctx, i, false, true);
        ESP_LOGI(TAG, "Battery %d ON (TCA%d CH%d)", i + 1, i / 4, i % 4);
    }
    if (done != 0) vTaskDelay(pdMS_TO_TICKS(10)); /* MOSFET dead-time */
    return done;
}

static esp_err_t close_one(bmu_protection_ctx_t *ctx, int idx)
{
    return close_group(ctx, 1u << idx) != 0 ? ESP_OK : ESP_FAIL;
}

/* Plus haute tension connectée, référence du déséquilibre en service. */
static float fleet_max_mv(bmu_protection_ctx_t *ctx)
{
    float max_mv = 0;
    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        for (int i = 0; i < ctx->nb_ina; i++) {
            if (!is_connected_state(ctx->battery_state[i])) continue;
            if (ctx->battery_voltages[i] > max_mv) {
                max_mv = ctx->battery_voltages[i];
            }
        }
        xSemaphoreGive(ctx->state_mutex);
    }
    return max_mv;
}

/* Mesure d'une voie pendant un cycle. */
typedef struct {
    bool  decide;      /* mesure à juger */
    bool  sampled;     /* courant lu à ce cycle */
    bool  connected;
    bool  jumped;      /* saut de tension confirmé */
    bool  red;         /* LED rouge à poser après les OFF */
    bool  cut_sent;    /* ordre OFF de la coupure déjà envoyé */
    float v_mv;
    float i_a;
    bool  cut_only;  /* tension suspecte non confirmée, courant normal : pas de verrou */
} sample_t;

static float overcurrent_a(void)
{
    return (BMU_OVERCURRENT_FACTOR / 1000.0f) * (BMU_MAX_CURRENT_MA / 1000.0f);
}

/* Courant de défaut DUR :
 *  - sur-courant franc (|I| > facteur × max) ;
 *  - registre de courant saturé (valeur réelle inconnue, plus grande) ;
 *  - capteur calibré trop court pour le seuil d'erreur (fail-safe). */
static bool hard_current(const bmu_protection_ctx_t *ctx, int idx, float i_a)
{
    const float saturation_a = ctx->ina_devices[idx].current_lsb * 32767.0f;
    return fabs(i_a) > overcurrent_a() || fabs(i_a) >= saturation_a ||
           saturation_a <= overcurrent_a();
}

static bool read_channel(bmu_protection_ctx_t *ctx, int idx, float *v_mv, float *i_a)
{
    return bmu_ina237_read_voltage_current(&ctx->ina_devices[idx], v_mv, i_a) == ESP_OK &&
           !std::isnan(*v_mv) && !std::isnan(*i_a);
}

/* ── 1. Mesure d'une voie, quel que soit son état ────────────────────── */
static void measure_channel(bmu_protection_ctx_t *ctx, int idx, sample_t *s)
{
    *s = {};
    /* Lu sans mutex : la tâche de protection en est le propriétaire, et un
     * mutex occupé ne doit pas faire passer une voie fermée pour ouverte. */
    const bmu_battery_state_t prev_state = ctx->battery_state[idx];
    bool connected = is_live(ctx, idx, prev_state);
    /* État « connectée » resté alors que la voie est ouverte ou verrouillée */
    if (!connected && is_connected_state(prev_state)) set_state(ctx, idx, BMU_STATE_DISCONNECTED);

    if (ctx->rint_open[idx] && now_ms() - ctx->rint_open_ms[idx] > BMU_RINT_OPEN_MAX_MS) {
        ctx->rint_open[idx] = false; /* appelant disparu */
    }

    /* Voie sans capteur ou sans TCA9535, maintien hotplug, ou topologie
     * incomplète (audit C2) : coupée, jamais reconnectée. */
    const bool usable = may_switch_on(ctx, idx);
    const bool blocked = !usable || !bmu_protection_topology_ok(ctx);
    if (blocked) connected = false;

    /* Ouverte : l'ordre OFF est réaffirmé à chaque cycle, avant toute sortie
     * anticipée, une seule fois. Une seule erreur I2C ne doit pas laisser la
     * voie passante. */
    if (!connected) {
        if (blocked) {
            note_cut(ctx, idx, ctx->channel_hold[idx] ? BMU_CUT_HOLD
                               : !usable              ? BMU_CUT_SENSOR
                                                      : BMU_CUT_TOPOLOGY);
        }
        force_off(ctx, idx);
    }

    if (blocked) {
        ctx->rint_open[idx] = false;
        s->red = !usable;
        set_state(ctx, idx, BMU_STATE_DISCONNECTED);
    }

    if (!ctx->ina_devices[idx].ready) {
        ctx->meas_ok[idx] = false;
        ctx->ov_count[idx] = 0;
        if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            ctx->battery_voltages[idx] = 0;
            ctx->battery_currents[idx] = 0;
            xSemaphoreGive(ctx->state_mutex);
        }
        return;
    }

    /* Read voltage (mV) and current (A) from INA237 */
    float v_mv = 0, i_a = 0;
    if (!read_channel(ctx, idx, &v_mv, &i_a)) {
        ctx->meas_ok[idx] = false;
        ctx->ov_count[idx] = 0;
        bmu_i2c_health_record_failure(&ctx->ina_health[idx]);
        if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            ctx->battery_voltages[idx] = 0;
            xSemaphoreGive(ctx->state_mutex);
        }
        if (bmu_i2c_health_is_critical(&ctx->ina_health[idx]) && connected) {
            note_cut(ctx, idx, BMU_CUT_SENSOR);
            force_off(ctx, idx);
            ctx->overload_reclose[idx] = false;
            set_state(ctx, idx, BMU_STATE_DISCONNECTED);
            s->red = true;
            ESP_LOGW(TAG, "BAT[%d] health critical (score=%d), forced OFF",
                     idx + 1, ctx->ina_health[idx].score);
        } else {
            ESP_LOGW(TAG, "BAT[%d] I2C read error (health=%d)",
                     idx + 1, ctx->ina_health[idx].score);
        }
        return;
    }
    bmu_i2c_health_record_success(&ctx->ina_health[idx]);

    /* Tension suspecte (> 35 V, ou saut de plus de 30 % par rapport à la
     * dernière valeur acceptée) : parasite tant qu'elle est isolée, défaut réel
     * au bout de BMU_V_SUSPECT_CONFIRM_CYCLES lectures consécutives. Le
     * courant, lui, est toujours évalué. */
    float prev_v = 0;
    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        prev_v = ctx->battery_voltages[idx];
        xSemaphoreGive(ctx->state_mutex);
    }
    const bool v_jump = prev_v > 10000 && v_mv > 1000 &&
                        (v_mv / prev_v < V_JUMP_LOW_TENTHS / 10.0f ||
                         v_mv / prev_v > V_JUMP_HIGH_TENTHS / 10.0f);
    const bool v_suspect = v_mv > V_SUSPECT_MV || v_jump;
    bool v_confirmed = false;
    if (!v_suspect) {
        ctx->v_suspect_count[idx] = 0;
    } else {
        if (ctx->v_suspect_count[idx] < BMU_V_SUSPECT_CONFIRM_CYCLES) {
            ctx->v_suspect_count[idx]++;
        }
        v_confirmed = ctx->v_suspect_count[idx] >= BMU_V_SUSPECT_CONFIRM_CYCLES;
        ESP_LOGW(TAG, "BAT[%d] tension suspecte %.0f→%.0f mV I=%.1f (%d/%d)",
                 idx + 1, prev_v, v_mv, i_a, ctx->v_suspect_count[idx],
                 BMU_V_SUSPECT_CONFIRM_CYCLES);
    }
    const bool v_rejected = v_suspect && !v_confirmed;
    ctx->meas_ok[idx] = !v_rejected;
    if (v_confirmed) ctx->v_suspect_count[idx] = 0;

    /* Une tension non confirmée ne remplace pas la référence */
    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (!v_rejected) ctx->battery_voltages[idx] = v_mv;
        ctx->battery_currents[idx] = i_a;
        xSemaphoreGive(ctx->state_mutex);
    } else {
        ctx->meas_ok[idx] = false;
        ESP_LOGW(TAG, "BAT[%d] mutex timeout", idx + 1);
    }

    /* Surtension : cycles consécutifs, chacun sur une nouvelle conversion */
    if (!ctx->meas_ok[idx] || v_mv <= BMU_MAX_VOLTAGE_MV) {
        ctx->ov_count[idx] = 0;
    } else {
        if (ctx->ov_count[idx] == 0) ctx->ov_since_ms[idx] = now_ms();
        if (ctx->ov_count[idx] < UINT8_MAX) ctx->ov_count[idx]++;
    }

    s->sampled = true;
    s->connected = connected;
    s->jumped = v_confirmed && v_jump;
    s->v_mv = v_mv;
    s->i_a = i_a;
    s->cut_only = v_rejected && is_current_in_range(i_a) && !hard_current(ctx, idx, i_a);
    /* Au-dessus de la coupure haute, la voie est coupée dès la première
     * lecture, quelle qu'en soit la valeur : seul le verrou attend. */
    s->decide = !s->cut_only || v_mv > BMU_MAX_VOLTAGE_MV;
}

static const char *cause_name(bmu_cut_cause_t cause)
{
    switch (cause) {
    case BMU_CUT_UNDERVOLTAGE: return "sous-tension";
    case BMU_CUT_OVERVOLTAGE:  return "surtension";
    case BMU_CUT_OVERCURRENT:  return "courant";
    case BMU_CUT_VOLTAGE_JUMP: return "saut de tension";
    case BMU_CUT_SWITCH_COUNT: return "trop de reconnexions";
    case BMU_CUT_IMBALANCE:    return "desequilibre";
    default:                   return "surcharge";
    }
}

/* Motif de la coupure que la règle de voie va décider, BMU_CUT_NONE sinon.
 * Sous surcharge parc confirmée, le courant n'est pas une règle de voie. */
static bmu_cut_cause_t cut_reason(const bmu_protection_ctx_t *ctx, int idx, const sample_t *s,
                              float max_mv, bool current_rules)
{
    if (!s->decide) return BMU_CUT_NONE;
    const bool over_current = current_rules &&
        (!is_current_in_range(s->i_a) || hard_current(ctx, idx, s->i_a));
    /* Tension non retenue : elle ne désigne pas la cause */
    if (over_current && !ctx->meas_ok[idx]) return BMU_CUT_OVERCURRENT;
    if (s->v_mv < BMU_MIN_VOLTAGE_MV) return BMU_CUT_UNDERVOLTAGE;
    if (s->v_mv > BMU_MAX_VOLTAGE_MV) return BMU_CUT_OVERVOLTAGE;
    if (over_current) return BMU_CUT_OVERCURRENT;
    if (s->jumped) return BMU_CUT_VOLTAGE_JUMP;
    if (ctx->nb_switch[idx] > BMU_NB_SWITCH_MAX) return BMU_CUT_SWITCH_COUNT;
    if (max_mv - s->v_mv > BMU_IMBALANCE_CUT_MV &&
        ctx->imbalance_count[idx] + 1 >= BMU_IMBALANCE_CONFIRM_CYCLES) {
        return BMU_CUT_IMBALANCE;
    }
    return BMU_CUT_NONE;
}

/* ── Voie passante hors commande ─────────────────────────────────────
 * Ouverture commandée et confirmée par le pilote, hors mesure R_int, et courant
 * toujours là : cavalier de marche forcée ou MOSFET passant. Alerte seule,
 * aucune commande n'en découle. Une fois levée, elle tient : sous le seuil de
 * retour ou sans mesure, rien ne dit que le cavalier a été retiré. La voie
 * compte ensuite comme sur le bus. */
static void detect_stray(bmu_protection_ctx_t *ctx, int idx, const sample_t *s)
{
    const bool commanded_open = !ctx->closed[idx] && !ctx->off_unconfirmed[idx] &&
                                !ctx->rint_open[idx];
    const bool settled = now_ms() - ctx->open_since_ms[idx] >= BMU_STRAY_SETTLE_MS;
    const float ma = fabsf(s->i_a) * 1000.0f;

    /* Mesures calmes de suite (voie fermée : courant mesuré tel quel) */
    if (!s->sampled || (!ctx->closed[idx] && !settled) || ma >= BMU_STRAY_RELEASE_MA) {
        ctx->quiet_count[idx] = 0;
    } else if (ctx->quiet_count[idx] < UINT8_MAX) {
        ctx->quiet_count[idx]++;
    }

    if (ctx->stray_current[idx] || !commanded_open ||
        !bmu_protection_channel_present(ctx, idx) ||
        bmu_i2c_health_is_critical(&ctx->ina_health[idx])) {
        ctx->stray_count[idx] = 0;
        return;
    }
    if (!s->sampled || !settled || ma <= BMU_STRAY_CURRENT_MA) {
        ctx->stray_count[idx] = 0;
    } else if (++ctx->stray_count[idx] >= BMU_STRAY_CONFIRM_CYCLES) {
        set_stray(ctx, idx);
    }
}

esp_err_t bmu_protection_end_forced(bmu_protection_ctx_t *ctx)
{
    if (!any_stray(ctx)) return ESP_ERR_INVALID_STATE;
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        /* Carte déclarée retirée : son cavalier est parti avec elle */
        if (!ctx->stray_current[i] || ctx->removal_confirmed[i]) continue;
        if (!ctx->meas_ok[i] || ctx->quiet_count[i] < BMU_STRAY_CONFIRM_CYCLES) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) ctx->stray_current[i] = false;
    ESP_LOGW(TAG, "Marche forcée terminée, confirmée par l'opérateur");
    return ESP_OK;
}

/* ── 2. Surcharge parc ───────────────────────────────────────────────
 * Le courant net des voies commandées fermées (somme signée, au moins deux)
 * dépasse ce que porteraient celles qui resteraient après les coupures par voie
 * de ce cycle : tout s'ouvre. Le verrou de parc n'est posé d'emblée que si la
 * relecture dépasse la capacité de ces voies ; sinon (voies restantes
 * insuffisantes, ou lecture non confirmée) à la seconde fois en moins de
 * BMU_OVERLOAD_REPEAT_MS. Un courant circulant entre voies relève des règles de
 * voie. Une voie passante hors commande n'entre ni dans le courant ni dans la
 * capacité. */
typedef struct {
    bool  opened;    /* tout a été ouvert */
    bool  confirmed; /* verrou de parc posé */
    float net_a;
} overload_t;

static overload_t check_fleet_overload(bmu_protection_ctx_t *ctx, const sample_t *samples,
                                       float max_mv)
{
    overload_t result = {};
    if (ctx->fleet_overload) return result;

    const float limit_a = BMU_MAX_CURRENT_MA / 1000.0f;
    uint32_t loaded = 0;
    int count = 0, cuts = 0, worst = -1;
    float sum_a = 0;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!ctx->closed[i] || !samples[i].sampled) continue;
        loaded |= 1u << i;
        count++;
        sum_a += samples[i].i_a;
        if (cut_reason(ctx, i, &samples[i], max_mv, true) != BMU_CUT_NONE) cuts++;
        if (worst < 0 || fabs(samples[i].i_a) > fabs(samples[worst].i_a)) worst = i;
    }
    if (count < 2) return result;
    /* Sans voie restante, rien n'est reporté */
    const int carriers = (cuts > 0 && cuts < count) ? count - cuts : count;
    if (fabs(sum_a) <= carriers * limit_a) return result;

    /* Toutes les cartes d'abord, une écriture chacune : aucune voie ne reprend
     * le courant des autres. */
    for (int t = 0; t < ctx->nb_tca; t++) {
        if (tca_present(&ctx->tca_devices[t])) bmu_tca9535_all_off(&ctx->tca_devices[t]);
    }

    /* Relecture immédiate : la conversion INA237 date encore d'avant */
    float v_again[BMU_MAX_BATTERIES], i_again[BMU_MAX_BATTERIES];
    float again_a = 0;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!(loaded & (1u << i))) continue;
        if (!read_channel(ctx, i, &v_again[i], &i_again[i])) {
            v_again[i] = samples[i].v_mv;
            i_again[i] = samples[i].i_a;
        }
        again_a += i_again[i];
    }

    /* Suivi (sans transaction si l'écriture a été relue), puis journal */
    for (int i = 0; i < ctx->nb_ina; i++) {
        ctx->rint_open[i] = false;
        /* Le courant est ici celui du parc, pas un motif propre à la voie */
        const bmu_cut_cause_t reason = ((loaded & (1u << i)) && ctx->meas_ok[i])
            ? cut_reason(ctx, i, &samples[i], max_mv, false) : BMU_CUT_NONE;
        note_cut(ctx, i, reason != BMU_CUT_NONE ? reason : BMU_CUT_FLEET_OVERLOAD);
        force_off(ctx, i);
    }
    ctx->charge_mask = 0;
    result.opened = true;
    result.net_a = sum_a;
    result.confirmed = fabs(again_a) > count * limit_a;
    if (!result.confirmed) {
        result.confirmed = ctx->overload_seen && now_ms() - ctx->overload_ms < BMU_OVERLOAD_REPEAT_MS;
        ctx->overload_seen = true;
        ctx->overload_ms = now_ms();
    }
    ctx->overload_worst = (int8_t)worst;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!(loaded & (1u << i))) continue;
        const bmu_cut_cause_t reason = cut_reason(ctx, i, &samples[i], max_mv, true);
        ESP_LOGW(TAG, "Surcharge parc : BAT[%d] V=%.0fmV I=%.3fA motif=%s",
                 i + 1, samples[i].v_mv, samples[i].i_a, cause_name(reason));

        /* Refermeture non comptée pour les seules voies sans coupure propre,
         * jugée sur la relecture */
        sample_t again = samples[i];
        again.v_mv = v_again[i];
        again.i_a = i_again[i];
        ctx->overload_reclose[i] =
            cut_reason(ctx, i, &again, max_mv, !result.confirmed) == BMU_CUT_NONE;
    }
    if (result.confirmed) {
        ESP_LOGE(TAG, "SURCHARGE PARC : %.1f A sur %d voies — verrou de parc", sum_a, count);
        ctx->fleet_overload = true;
        ctx->store_dirty = true;
    } else {
        ESP_LOGW(TAG, "Surcharge parc sans verrou (%.1f A, %d voies) — tout ouvert", sum_a, count);
    }
    for (int i = 0; i < ctx->nb_ina; i++) {
        led(ctx, i, true, false);
        set_state(ctx, i, BMU_STATE_DISCONNECTED);
    }
    return result;
}

/* Courant que la protection ne peut pas interrompre : voie passante hors
 * commande, ou ouverture confirmée depuis assez longtemps pour que la mesure ne
 * date plus d'avant. Il ne verrouille jamais en ERROR. */
static bool current_beyond_reach(const bmu_protection_ctx_t *ctx, int idx)
{
    return (ctx->stray_current[idx] && !ctx->closed[idx]) ||
           (!ctx->closed[idx] && !ctx->off_unconfirmed[idx] &&
            now_ms() - ctx->open_since_ms[idx] >= BMU_STRAY_SETTLE_MS);
}

static bool current_fault(const bmu_protection_ctx_t *ctx, int idx, float i_a,
                          const overload_t *overload)
{
    /* Capteur calibré trop court : défaut du capteur, pas du courant */
    const bool short_scale = ctx->ina_devices[idx].current_lsb * 32767.0f <= overcurrent_a();
    return (short_scale || !current_beyond_reach(ctx, idx)) && hard_current(ctx, idx, i_a) &&
           !(overload->confirmed && i_a * overload->net_a >= 0);
}

/* Défaut verrouillé sur relecture immédiate. */
static bool is_latching_fault(const bmu_protection_ctx_t *ctx, int idx, float v_mv, float i_a,
                              const overload_t *overload)
{
    return v_mv > BMU_ABS_MAX_VOLTAGE_MV || current_fault(ctx, idx, i_a, overload);
}

/* Surtension du profil tenue assez de cycles. La durée écarte des cycles
 * rattrapés en rafale, qui reliraient la même conversion. */
static bool overvoltage_persisted(const bmu_protection_ctx_t *ctx, int idx)
{
    return ctx->ov_count[idx] >= BMU_OVERVOLTAGE_CONFIRM_CYCLES &&
           now_ms() - ctx->ov_since_ms[idx] >=
               (int64_t)(BMU_OVERVOLTAGE_CONFIRM_CYCLES - 1) * ctx->task_period_ms;
}

/* Envoie d'abord tous les ordres OFF du cycle, défauts durs en tête : journal,
 * relectures, LED et états viennent ensuite. */
static void open_faulty_channels(bmu_protection_ctx_t *ctx, sample_t *samples, int nb,
                                 float max_mv, const overload_t *overload)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < nb; i++) {
            sample_t *s = &samples[i];
            if (!s->decide || !s->connected || !is_connected_state(ctx->battery_state[i])) continue;
            const bool hard = s->v_mv > BMU_MAX_VOLTAGE_MV ||
                              current_fault(ctx, i, s->i_a, overload);
            const bmu_cut_cause_t reason = cut_reason(ctx, i, s, max_mv, true);
            if (pass == 0 ? !hard : (hard || reason == BMU_CUT_NONE)) continue;
            ctx->rint_open[i] = false;
            note_cut(ctx, i, reason);
            force_off(ctx, i);
            s->cut_sent = true;
        }
    }
}

/* ── 3. Défauts verrouillés, jugés avant toute coupure réversible ───────
 * Au-dessus de BMU_ABS_MAX_VOLTAGE_MV ou en surintensité dure : relecture
 * immédiate. Entre la coupure haute du profil et ce plafond : seulement si la
 * surtension persiste. Sous surcharge parc confirmée, seule la voie dont le
 * courant est de signe opposé au courant net est tenue pour fautive ; les
 * défauts de tension restent jugés. */
static void judge_hard_fault(bmu_protection_ctx_t *ctx, int idx, sample_t *s,
                             const overload_t *overload)
{
    if (!s->decide || ctx->error_latched[idx]) return;

    const float v_mv = s->v_mv, i_a = s->i_a;
    const bool latching = is_latching_fault(ctx, idx, v_mv, i_a, overload);
    const bool persisted = !latching && overvoltage_persisted(ctx, idx);
    if (!latching && !persisted) return;
    /* Tension suspecte non confirmée : la voie est coupée, le verrou attend */
    if (s->cut_only) return;

    /* La voie est ouverte avant tout verrou. Sur-tension : une source en
     * sur-tension déversée sur le bus parallèle est dangereuse (audit C1). */
    ctx->rint_open[idx] = false;
    if (!s->cut_sent) {
        note_cut(ctx, idx, v_mv > BMU_MAX_VOLTAGE_MV ? BMU_CUT_OVERVOLTAGE : BMU_CUT_OVERCURRENT);
        force_off(ctx, idx);
    }
    if (persisted) {
        ESP_LOGE(TAG, "BAT[%d] ERROR surtension persistante V=%.0fmV", idx + 1, v_mv);
        latch_error(ctx, idx, BMU_CUT_OVERVOLTAGE);
        return;
    }
    /* La conversion INA237 en cours (64 × 1,08 ms) date encore d'avant la
     * coupure. ERROR (acquittement à l'écran) seulement si elle confirme. */
    float v2 = 0, i2 = 0;
    const bool read_ok = read_channel(ctx, idx, &v2, &i2);
    if (read_ok && is_latching_fault(ctx, idx, v2, i2, overload)) {
        ESP_LOGE(TAG, "BAT[%d] ERROR V=%.0fmV I=%.3fA — immediate OFF", idx + 1, v_mv, i_a);
        latch_error(ctx, idx, v2 > BMU_ABS_MAX_VOLTAGE_MV ? BMU_CUT_OVERVOLTAGE
                                                          : BMU_CUT_OVERCURRENT);
        return;
    }
    ESP_LOGW(TAG, "BAT[%d] défaut non confirmé V=%.0fmV I=%.3fA — coupée", idx + 1, v_mv, i_a);
    s->decide = false;
    led(ctx, idx, true, false);
    set_state(ctx, idx, BMU_STATE_DISCONNECTED);
    if (!read_ok) {
        ctx->meas_ok[idx] = false;
    } else if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        ctx->battery_voltages[idx] = v2;
        ctx->battery_currents[idx] = i2;
        xSemaphoreGive(ctx->state_mutex);
    }
}

/* ── 4. Coupures réversibles et déséquilibre d'une voie ──────────────── */
static void judge_channel(bmu_protection_ctx_t *ctx, int idx, sample_t *s, float max_mv)
{
    if (!s->decide) return;
    s->decide = false; /* redevient vrai si la voie reste candidate */

    const float v_mv = s->v_mv, i_a = s->i_a;
    /* La voie peut déjà être ouverte : son état dit encore ce qu'elle était */
    const bool connected = s->connected && is_connected_state(ctx->battery_state[idx]);

    if (ctx->error_latched[idx]) {
        /* Clignotement LED rouge (toggle à chaque cycle) */
        static bool s_blink_phase[BMU_MAX_BATTERIES] = {};
        s_blink_phase[idx] = !s_blink_phase[idx];
        led(ctx, idx, s_blink_phase[idx], false);
        set_state(ctx, idx, BMU_STATE_ERROR);
        return;
    }
    if (ctx->locked[idx]) return;

    const bool present_voltage = v_mv >= 1000; /* < 1 V : pas de batterie */
    if (present_voltage && ctx->nb_switch[idx] > BMU_NB_SWITCH_MAX) {
        latch_locked(ctx, idx, s->cut_sent);
        return;
    }

    if (!is_voltage_in_range(v_mv) || !is_current_in_range(i_a) || s->jumped) {
        ctx->imbalance_count[idx] = 0;
        ctx->rint_open[idx] = false;
        if (connected) {
            ESP_LOGW(TAG, "BAT[%d] PROT: V=%.0f I=%.3f — hors range", idx + 1, v_mv, i_a);
            if (s->cut_sent) {
                publish_cut(ctx, idx);
            } else {
                cut(ctx, idx, !is_voltage_in_range(v_mv) &&
                                  (ctx->meas_ok[idx] || is_current_in_range(i_a))
                        ? (v_mv < BMU_MIN_VOLTAGE_MV ? BMU_CUT_UNDERVOLTAGE : BMU_CUT_OVERVOLTAGE)
                        : !is_current_in_range(i_a) ? BMU_CUT_OVERCURRENT : BMU_CUT_VOLTAGE_JUMP);
            }
        } else {
            set_state(ctx, idx, BMU_STATE_DISCONNECTED);
        }
        return;
    }

    if (connected) {
        /* Déconnexion sur écart seulement après N cycles consécutifs */
        if (max_mv - v_mv > BMU_IMBALANCE_CUT_MV) {
            if (++ctx->imbalance_count[idx] >= BMU_IMBALANCE_CONFIRM_CYCLES) {
                ESP_LOGW(TAG, "BAT[%d] IMBALANCE confirme: V=%.0f fleet=%.0f",
                         idx + 1, v_mv, max_mv);
                ctx->imbalance_count[idx] = 0;
                if (s->cut_sent) publish_cut(ctx, idx); else cut(ctx, idx, BMU_CUT_IMBALANCE);
            }
        } else {
            ctx->imbalance_count[idx] = 0;
            set_state(ctx, idx, BMU_STATE_CONNECTED);
            if (ctx->nb_switch[idx] > 0 &&
                now_ms() - ctx->connected_since_ms[idx] >= BMU_SWITCH_COUNT_RESET_MS) {
                ctx->nb_switch[idx] = 0;
            }
        }
        return;
    }

    /* Ouverte et dans les limites : candidate à la reconnexion */
    ctx->imbalance_count[idx] = 0;
    s->decide = true;
}

/* Confirme par une relecture immédiate les sous-tensions de ce cycle, tous les
 * ordres OFF partis : une lecture isolée coupe sans exiger le retour. */
static void confirm_undervoltage(bmu_protection_ctx_t *ctx)
{
    for (int i = 0; i < ctx->nb_ina; i++) {
        float v_mv = 0, i_a = 0;
        if ((ctx->uv_check_mask & (1u << i)) && read_channel(ctx, i, &v_mv, &i_a) &&
            v_mv < BMU_MIN_VOLTAGE_MV) {
            ctx->return_required[i] = true;
        }
    }
    ctx->uv_check_mask = 0;
}

/* Même principe pour la surtension. La relecture est jugée sur le seuil de
 * retour haut : la batterie isolée du chargeur a pu retomber sous la coupure,
 * une lecture parasite redonne la tension ordinaire. */
static void confirm_overvoltage(bmu_protection_ctx_t *ctx)
{
    for (int i = 0; i < ctx->nb_ina; i++) {
        float v_mv = 0, i_a = 0;
        if ((ctx->ov_check_mask & (1u << i)) && read_channel(ctx, i, &v_mv, &i_a) &&
            v_mv > BMU_OV_RETURN_VOLTAGE_MV) {
            ctx->ov_return_required[i] = true;
            ctx->cut_cause[i] = BMU_CUT_OVERVOLTAGE;
        }
    }
    ctx->ov_check_mask = 0;
}

/* Une voie libérée par une mise en charge et pas fermée à son expiration (ou
 * son annulation) retrouve l'exigence du seuil de retour. */
static void restore_charge_return(bmu_protection_ctx_t *ctx)
{
    const uint32_t wanted = ctx->charge_mask | ctx->pending_mask;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if ((ctx->charge_lifted & ~wanted & (1u << i)) && !ctx->closed[i]) {
            ctx->return_required[i] = true;
        }
    }
    ctx->charge_lifted &= wanted;
}

/* ── 5. Reconnexion automatique ──────────────────────────────────────
 * Une voie passante hors commande la suspend : seules les voies demandées par
 * l'opérateur (ON différé, mise en charge du parc) se ferment. */
static void reconnect(bmu_protection_ctx_t *ctx, const sample_t *samples)
{
    if (now_ms() - ctx->charge_ms > BMU_CHARGE_WAIT_MS) ctx->charge_mask = 0;

    const bool empty = no_commanded_channel(ctx);
    /* Fermetures automatiques suspendues : alerte, mesure suspecte, ou bus vidé
     * dont les voies ouvertes n'ont pas encore été observées */
    const bool held = any_stray(ctx) || stray_suspected(ctx) ||
                      (empty && !open_channels_observed(ctx));
    const uint32_t requested = (ctx->pending_mask & ctx->explicit_mask) | ctx->charge_mask;
    if (held && requested == 0) return;

    const bool powered = !bus_unpowered(ctx);
    float bus_mv = 0;
    if (empty) {
        /* Tout le bus est tombé : une mesure R_int en cours est sans objet, sa
         * voie rejoint le groupe au lieu de se refermer seule. */
        for (int i = 0; i < ctx->nb_ina; i++) {
            if (!ctx->rint_open[i]) continue;
            ctx->rint_open[i] = false;
            ctx->rint_rejoin |= 1u << i;
            ctx->overload_reclose[i] = true; /* refermeture R_int : non comptée */
        }
        if (bus_waiting(ctx, -1)) return;
    }
    if (powered && bus_estimate(ctx, &bus_mv) != ESP_OK) return;

    uint32_t candidates = 0;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!samples[i].decide || channel_ready(ctx, i, 0) != ESP_OK) continue;
        if (held && !(requested & (1u << i))) continue;
        if (ctx->nb_switch[i] >= BMU_NB_SWITCH_MAX && !ctx->overload_reclose[i] &&
            !((ctx->pending_mask | ctx->charge_mask) & (1u << i))) {
            latch_locked(ctx, i, false);
            continue;
        }
        /* Jugées une à une sur le bus d'avant toute fermeture de ce cycle */
        if (powered && reference_check(ctx, ctx->battery_voltages[i]) != ESP_OK) continue;
        candidates |= 1u << i;
    }
    /* Les voies fermées ensemble tiennent entre elles dans une fenêtre */
    candidates = largest_group(ctx, candidates, bus_mv);
    if (candidates == 0) return;

    /* Non comptées : refermetures qui suivent une surcharge parc, et celles
     * demandées par l'opérateur ou R_int */
    uint32_t uncounted = ctx->pending_mask | ctx->charge_mask;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (ctx->overload_reclose[i]) uncounted |= 1u << i;
    }
    const uint32_t done = close_group(ctx, candidates);
    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        for (int i = 0; i < ctx->nb_ina; i++) {
            if (done & ~uncounted & (1u << i)) ctx->nb_switch[i]++; /* seule transition comptée */
        }
        xSemaphoreGive(ctx->state_mutex);
    }
}

esp_err_t bmu_protection_all_off(bmu_protection_ctx_t *ctx)
{
    esp_err_t result = ESP_OK;
    for (int t = 0; t < ctx->nb_tca; t++) {
        if (ctx->tca_devices[t].dev == NULL) continue;
        const esp_err_t ret = bmu_tca9535_all_off(&ctx->tca_devices[t]);
        if (ret != ESP_OK) result = ret;
        ctx->charge_mask = 0;
        for (int i = 4 * t; i < 4 * t + 4; i++) {
            if (ret != ESP_OK) {
                if (ctx->closed[i]) ctx->off_unconfirmed[i] = true;
                continue;
            }
            force_off(ctx, i); /* sans transaction : met le suivi à jour */
            set_state(ctx, i, BMU_STATE_DISCONNECTED);
        }
    }
    return result;
}

/* Mesure courante dans les limites : la cause d'un verrou a disparu. */
static bool cause_gone(const bmu_protection_ctx_t *ctx, int idx)
{
    return ctx->meas_ok[idx] &&
           is_voltage_in_range(ctx->battery_voltages[idx]) &&
           is_current_in_range(ctx->battery_currents[idx]) &&
           bmu_i2c_health_can_reconnect(&ctx->ina_health[idx]);
}

esp_err_t bmu_protection_reset_switch_count(bmu_protection_ctx_t *ctx, int idx)
{
    if (idx < 0 || idx >= BMU_MAX_BATTERIES) return ESP_ERR_INVALID_ARG;
    if (ctx->error_latched[idx]) return ESP_ERR_NOT_ALLOWED;

    const bool was_locked = ctx->locked[idx];
    if (was_locked && !cause_gone(ctx, idx)) return ESP_ERR_INVALID_STATE;

    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    ctx->nb_switch[idx] = 0;
    ctx->close_fail[idx] = 0; /* voie écartée : remise dans la sélection */
    if (was_locked) {
        ctx->locked[idx] = false;
        ctx->battery_state[idx] = BMU_STATE_DISCONNECTED;
        ctx->store_dirty = true;
    }
    xSemaphoreGive(ctx->state_mutex);
    return ESP_OK;
}

esp_err_t bmu_protection_ack_error(bmu_protection_ctx_t *ctx, int idx)
{
    if (idx < 0 || idx >= BMU_MAX_BATTERIES) return ESP_ERR_INVALID_ARG;
    if (!ctx->error_latched[idx] || !cause_gone(ctx, idx)) return ESP_ERR_INVALID_STATE;

    ctx->error_latched[idx] = false;
    ctx->error_cause[idx] = BMU_CUT_NONE;
    ctx->ov_count[idx] = 0;
    ctx->store_dirty = true;
    set_state(ctx, idx, BMU_STATE_DISCONNECTED);
    led(ctx, idx, true, false);
    ESP_LOGW(TAG, "BAT[%d] ERROR acquitté", idx + 1);
    return ESP_OK;
}

void bmu_protection_set_channel_hold(bmu_protection_ctx_t *ctx, int idx, bool hold)
{
    if (idx < 0 || idx >= BMU_MAX_BATTERIES) return;
    const bool was = ctx->channel_hold[idx];
    ctx->channel_hold[idx] = hold;
    if (!hold || was) return;

    ESP_LOGW(TAG, "BAT[%d] voie coupée : capteur ou TCA9535 ne répond pas", idx + 1);
    ctx->rint_open[idx] = false;
    note_cut(ctx, idx, BMU_CUT_HOLD);
    force_off(ctx, idx);
    led(ctx, idx, true, false);
    set_state(ctx, idx, BMU_STATE_DISCONNECTED);
}

void bmu_protection_channel_changed(bmu_protection_ctx_t *ctx, int idx)
{
    if (idx < 0 || idx >= BMU_MAX_BATTERIES) return;
    ctx->rint_open[idx] = false;
    ctx->meas_ok[idx] = false;
    ctx->cut_cause[idx] = BMU_CUT_NONE;
    note_cut(ctx, idx, BMU_CUT_SENSOR);
    force_off(ctx, idx);
    ctx->return_required[idx] = false; /* la batterie a pu changer */
    ctx->ov_return_required[idx] = false;
    ctx->uv_check_mask &= ~(1u << idx);
    ctx->ov_check_mask &= ~(1u << idx);
    ctx->charge_mask &= ~(1u << idx);
    ctx->charge_lifted &= ~(1u << idx);
    ctx->ov_count[idx] = 0;
    /* L'alerte « passante » reste : une mesure absente ne la lève pas */
    ctx->stray_count[idx] = 0;
    ctx->quiet_count[idx] = 0;
    const bool taken = xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(100)) == pdTRUE;
    ctx->battery_state[idx] = latched_or(ctx, idx, BMU_STATE_DISCONNECTED);
    ctx->battery_voltages[idx] = 0;
    ctx->battery_currents[idx] = 0;
    ctx->imbalance_count[idx] = 0;
    ctx->v_suspect_count[idx] = 0;
    ctx->ina_health[idx].score = BMU_HEALTH_SCORE_INIT;
    ctx->ina_health[idx].consec_fails = 0;
    if (taken) xSemaphoreGive(ctx->state_mutex);
}

/* ── Actions de déblocage et levée groupée ─────────────────────────── */
esp_err_t bmu_protection_unlock_all(bmu_protection_ctx_t *ctx)
{
    esp_err_t result = ESP_OK;
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (ctx->locked[i] && bmu_protection_reset_switch_count(ctx, i) != ESP_OK) {
            result = ESP_ERR_INVALID_STATE;
        }
    }
    return result;
}

esp_err_t bmu_protection_confirm_board_removed(bmu_protection_ctx_t *ctx, int idx)
{
    if (idx < 0 || idx >= ctx->nb_ina) return ESP_ERR_INVALID_ARG;
    const int first = idx - idx % 4;
    if (tca_present(&ctx->tca_devices[idx / 4])) return ESP_ERR_INVALID_STATE;
    for (int i = first; i < first + 4; i++) {
        if (ctx->ina_devices[i].ready) return ESP_ERR_INVALID_STATE;
    }
    for (int i = first; i < first + 4; i++) {
        ctx->removal_confirmed[i] = true;
        ctx->closed[i] = false;
        ctx->off_unconfirmed[i] = false;
        ctx->rint_open[i] = false;
    }
    ESP_LOGW(TAG, "Carte %d déclarée retirée par l'opérateur", idx / 4);
    return ESP_OK;
}

bool bmu_protection_fleet_overload(const bmu_protection_ctx_t *ctx)
{
    return ctx != NULL && ctx->fleet_overload;
}

esp_err_t bmu_protection_ack_overload(bmu_protection_ctx_t *ctx)
{
    if (!ctx->fleet_overload) return ESP_ERR_INVALID_STATE;
    /* Cause encore là : une voie commandée porte toujours plus que le seuil.
     * Une voie passante hors commande n'est pas jugée : le firmware ne peut pas
     * l'ouvrir, et la refuser ici interdirait aussi tout ON manuel. */
    for (int i = 0; i < ctx->nb_ina; i++) {
        if (ctx->meas_ok[i] && !(ctx->stray_current[i] && !ctx->closed[i]) &&
            !is_current_in_range(ctx->battery_currents[i])) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    ctx->fleet_overload = false;
    ctx->overload_seen = false;
    ctx->overload_worst = -1;
    ctx->store_dirty = true;
    ESP_LOGW(TAG, "Surcharge parc acquittée");
    return ESP_OK;
}

esp_err_t bmu_protection_reset_store(bmu_protection_ctx_t *ctx)
{
    if (ctx->store_ok) return ESP_ERR_INVALID_STATE;
    /* Redevenue lisible : ses verrous sont gardés. Ceux posés depuis le
     * démarrage sont conservés dans tous les cas. */
    bmu_persist_t stored;
    if (bmu_protection_store_load(&stored) == ESP_OK) apply_stored(ctx, &stored);
    for (int i = 0; i < ctx->nb_ina; i++) set_state(ctx, i, ctx->battery_state[i]);
    ctx->store_ok = true;
    ctx->store_dirty = true;
    ctx->store_retry_ms = 0;
    persist_flush(ctx);
    if (ctx->store_dirty) {
        ctx->store_ok = false;
        return ESP_FAIL;
    }
    ESP_LOGW(TAG, "Verrous réinitialisés par l'opérateur");
    return ESP_OK;
}

bool bmu_protection_may_close(bmu_protection_ctx_t *ctx, int idx)
{
    return idx >= 0 && idx < ctx->nb_ina && close_allowed(ctx, idx, 0) == ESP_OK;
}

bmu_battery_state_t bmu_protection_get_state(bmu_protection_ctx_t *ctx, int idx)
{
    bmu_battery_state_t s = BMU_STATE_DISCONNECTED;
    if (idx >= 0 && idx < BMU_MAX_BATTERIES) {
        if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            s = ctx->battery_state[idx];
            xSemaphoreGive(ctx->state_mutex);
        }
    }
    return s;
}

uint32_t bmu_protection_get_off_fail_count(const bmu_protection_ctx_t *ctx, int idx)
{
    return (ctx != NULL && idx >= 0 && idx < BMU_MAX_BATTERIES) ? ctx->off_fail_count[idx] : 0;
}

float bmu_protection_get_voltage(bmu_protection_ctx_t *ctx, int idx)
{
    float v = 0;
    if (idx >= 0 && idx < BMU_MAX_BATTERIES) {
        if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            v = ctx->battery_voltages[idx];
            xSemaphoreGive(ctx->state_mutex);
        }
    }
    return v;
}

float bmu_protection_get_current(bmu_protection_ctx_t *ctx, int idx)
{
    float i_a = 0;
    if (idx >= 0 && idx < BMU_MAX_BATTERIES) {
        if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
            i_a = ctx->battery_currents[idx];
            xSemaphoreGive(ctx->state_mutex);
        }
    }
    return i_a;
}

esp_err_t bmu_protection_get_switch_count(bmu_protection_ctx_t *ctx, int idx,
                                          int *switch_count_out)
{
    if (ctx == NULL || switch_count_out == NULL ||
        idx < 0 || idx >= BMU_MAX_BATTERIES) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    *switch_count_out = ctx->nb_switch[idx];
    xSemaphoreGive(ctx->state_mutex);
    return ESP_OK;
}

/* ── Mise en charge du parc ────────────────────────────────────────── */
esp_err_t bmu_protection_charge_fleet(bmu_protection_ctx_t *ctx, int *count)
{
    *count = 0;
    if (ctx->fleet_overload) return ESP_ERR_NOT_ALLOWED;
    if (!ctx->store_ok || !bmu_protection_topology_ok(ctx)) return ESP_ERR_INVALID_STATE;

    for (int i = 0; i < ctx->nb_ina; i++) {
        if (!ctx->return_required[i] || ctx->error_latched[i] || ctx->locked[i] ||
            ctx->operator_off[i] || ctx->nb_switch[i] > BMU_NB_SWITCH_MAX ||
            ctx->close_fail[i] >= BMU_CLOSE_FAIL_MAX || !may_switch_on(ctx, i) ||
            !ctx->meas_ok[i]) {
            continue;
        }
        const float v_mv = ctx->battery_voltages[i];
        if (v_mv < BMU_MIN_VOLTAGE_MV || v_mv >= BMU_RETURN_VOLTAGE_MV) continue;
        ctx->return_required[i] = false;
        ctx->charge_mask |= 1u << i;
        ctx->charge_lifted |= 1u << i;
        (*count)++;
    }
    if (*count == 0) return ESP_ERR_NOT_FOUND;
    ctx->charge_ms = now_ms();
    ESP_LOGW(TAG, "Mise en charge du parc : %d voie(s)", *count);
    return ESP_OK;
}

bool bmu_protection_get_count(bmu_protection_ctx_t *ctx, uint32_t ticket, int *count)
{
    bool done = false;
    if (ticket != 0 && xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (ctx->results[ticket % BMU_CMD_RESULTS].ticket == ticket) {
            *count = ctx->results[ticket % BMU_CMD_RESULTS].count;
            done = true;
        }
        xSemaphoreGive(ctx->state_mutex);
    }
    return done;
}

/* ── Motif d'un refus ──────────────────────────────────────────────
 * Diagnostic seulement : relit, dans la tâche de protection et sans rien
 * modifier, les conditions de channel_ready() dans le même ordre. Aucune
 * décision ne s'en sert. */
static bmu_refusal_t channel_refusal(const bmu_protection_ctx_t *ctx, int idx)
{
    if (!ctx->store_ok) return BMU_REFUSAL_STORE_LOST;
    if (ctx->fleet_overload) return BMU_REFUSAL_FLEET_OVERLOAD;
    if (ctx->error_latched[idx]) return BMU_REFUSAL_ERROR;
    if (ctx->locked[idx] || ctx->nb_switch[idx] > BMU_NB_SWITCH_MAX) return BMU_REFUSAL_LOCKED;
    if (ctx->close_fail[idx] >= BMU_CLOSE_FAIL_MAX) return BMU_REFUSAL_SET_ASIDE;
    if (ctx->rint_open[idx]) return BMU_REFUSAL_RINT_BUSY;
    if (ctx->channel_hold[idx]) return BMU_REFUSAL_HOLD;
    if (!bmu_protection_channel_present(ctx, idx) || !bmu_protection_topology_ok(ctx)) {
        return BMU_REFUSAL_TOPOLOGY;
    }
    if (!ctx->meas_ok[idx]) return BMU_REFUSAL_UNKNOWN;
    if (!is_voltage_in_range(ctx->battery_voltages[idx])) return BMU_REFUSAL_VOLTAGE_RANGE;
    if (!is_current_in_range(ctx->battery_currents[idx])) return BMU_REFUSAL_CURRENT_RANGE;
    if (!bmu_i2c_health_can_reconnect(&ctx->ina_health[idx]) || ctx->off_unconfirmed[idx]) {
        return BMU_REFUSAL_UNKNOWN;
    }
    if (ctx->cut_seen[idx] && now_ms() - ctx->cut_time_ms[idx] <= BMU_RECONNECT_DELAY_MS) {
        return BMU_REFUSAL_RECONNECT_DELAY;
    }
    /* Seul un ON de l'opérateur passe une voie passante */
    if (any_stray(ctx) && !(ctx->explicit_mask & (1u << idx)) &&
        (ctx->pending_mask & (1u << idx))) {
        return BMU_REFUSAL_STRAY;
    }
    if (reference_check(ctx, ctx->battery_voltages[idx]) != ESP_OK) return BMU_REFUSAL_BUS_GAP;
    return BMU_REFUSAL_UNKNOWN;
}

static bmu_refusal_t command_refusal(const bmu_protection_ctx_t *ctx, const bmu_cmd_t *cmd,
                                     esp_err_t result, uint8_t *channel)
{
    const int idx = cmd->payload.web_switch.battery_idx;
    *channel = BMU_REFUSAL_NO_CHANNEL;
    if (result == ESP_OK) return BMU_REFUSAL_NONE;

    switch (cmd->type) {
    case CMD_WEB_SWITCH:
    case CMD_RESET:
    case CMD_CONFIRM_BOARD_REMOVED:
        *channel = (uint8_t)idx;
        if (idx >= ctx->nb_ina) return BMU_REFUSAL_INVALID_REQUEST;
        break;
    default:
        break;
    }
    if (result == ESP_ERR_TIMEOUT) return BMU_REFUSAL_UNKNOWN; /* périmée */

    switch (cmd->type) {
    case CMD_WEB_SWITCH:
        /* OFF non confirmé, ou ON dont la fermeture a échoué : écriture I2C */
        if (!cmd->payload.web_switch.on || result == ESP_FAIL) return BMU_REFUSAL_UNKNOWN;
        return channel_refusal(ctx, idx);
    case CMD_RESET:
        if (ctx->error_latched[idx]) return BMU_REFUSAL_ERROR;
        if (ctx->meas_ok[idx] && !is_voltage_in_range(ctx->battery_voltages[idx])) {
            return BMU_REFUSAL_VOLTAGE_RANGE;
        }
        if (ctx->meas_ok[idx] && !is_current_in_range(ctx->battery_currents[idx])) {
            return BMU_REFUSAL_CURRENT_RANGE;
        }
        return BMU_REFUSAL_UNKNOWN;
    case CMD_UNLOCK_ALL:
        for (int i = 0; i < ctx->nb_ina; i++) { /* la première restée LOCKED */
            if (!ctx->locked[i]) continue;
            bmu_cmd_t one = *cmd;
            one.type = CMD_RESET;
            one.payload.web_switch.battery_idx = (uint8_t)i;
            return command_refusal(ctx, &one, result, channel);
        }
        return BMU_REFUSAL_UNKNOWN;
    case CMD_CONFIRM_BOARD_REMOVED: /* la carte répond : pas de carte perdue */
        return BMU_REFUSAL_NOTHING_CONCERNED;
    case CMD_RESET_STORE:
        return result == ESP_ERR_INVALID_STATE ? BMU_REFUSAL_NOTHING_CONCERNED
                                               : BMU_REFUSAL_STORE_LOST;
    case CMD_CHARGE_FLEET:
        if (result == ESP_ERR_NOT_ALLOWED) return BMU_REFUSAL_FLEET_OVERLOAD;
        if (result == ESP_ERR_NOT_FOUND) return BMU_REFUSAL_NOTHING_CONCERNED;
        return !ctx->store_ok ? BMU_REFUSAL_STORE_LOST : BMU_REFUSAL_TOPOLOGY;
    default:
        return BMU_REFUSAL_UNKNOWN;
    }
}

bool bmu_protection_get_refusal(bmu_protection_ctx_t *ctx, uint32_t ticket,
                                bmu_refusal_t *cause, uint8_t *channel)
{
    bool done = false;
    if (ticket != 0 && xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (ctx->results[ticket % BMU_CMD_RESULTS].ticket == ticket) {
            *cause = (bmu_refusal_t)ctx->results[ticket % BMU_CMD_RESULTS].refusal;
            *channel = ctx->results[ticket % BMU_CMD_RESULTS].refusal_channel;
            done = true;
        }
        xSemaphoreGive(ctx->state_mutex);
    }
    return done;
}

static void store_result(bmu_protection_ctx_t *ctx, uint32_t ticket, esp_err_t result,
                         bmu_refusal_t refusal, uint8_t channel)
{
    if (ticket != 0 && xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        ctx->results[ticket % BMU_CMD_RESULTS].ticket = ticket;
        ctx->results[ticket % BMU_CMD_RESULTS].result = result;
        ctx->results[ticket % BMU_CMD_RESULTS].count = ctx->command_count;
        ctx->results[ticket % BMU_CMD_RESULTS].refusal = (uint8_t)refusal;
        ctx->results[ticket % BMU_CMD_RESULTS].refusal_channel = channel;
        xSemaphoreGive(ctx->state_mutex);
    }
}

/* Clôt une demande différée et répond à son ticket. */
static void drop_pending(bmu_protection_ctx_t *ctx, int idx, esp_err_t result)
{
    if (result != ESP_OK && (ctx->pending_was_return & (1u << idx))) {
        ctx->return_required[idx] = true;
    }
    if (result != ESP_OK && (ctx->pending_was_ov & (1u << idx))) {
        ctx->ov_return_required[idx] = true;
    }
    ctx->pending_was_return &= ~(1u << idx);
    ctx->pending_was_ov &= ~(1u << idx);
    store_result(ctx, ctx->pending_ticket[idx], result,
                 result == ESP_OK ? BMU_REFUSAL_NONE
                 : (result == ESP_ERR_INVALID_STATE || result == ESP_ERR_NOT_ALLOWED)
                     ? channel_refusal(ctx, idx) : BMU_REFUSAL_UNKNOWN,
                 (uint8_t)idx);
    ctx->pending_ticket[idx] = 0;
    ctx->pending_mask &= ~(1u << idx);
    ctx->explicit_mask &= ~(1u << idx);
}

/* ── ON / OFF demandé par l'opérateur (écran, BLE) ─────────────────── */
esp_err_t bmu_protection_web_switch(bmu_protection_ctx_t *ctx, int idx, bool on)
{
    if (idx < 0 || idx >= ctx->nb_ina || idx / 4 >= ctx->nb_tca) return ESP_ERR_INVALID_ARG;

    if (!on) {
        ctx->rint_open[idx] = false;
        ctx->rint_rejoin &= ~(1u << idx);
        ctx->charge_mask &= ~(1u << idx);
        if (ctx->pending_mask & (1u << idx)) {
            drop_pending(ctx, idx, ESP_ERR_INVALID_STATE); /* annulé */
        }
        note_cut(ctx, idx, BMU_CUT_OPERATOR);
        const esp_err_t ret = force_off(ctx, idx);
        led(ctx, idx, true, false);
        set_state(ctx, idx, BMU_STATE_DISCONNECTED);
        if (!ctx->operator_off[idx]) {
            ctx->operator_off[idx] = true;
            ctx->store_dirty = true;
        }
        return ret;
    }

    /* Déjà connectée : rien ne change */
    if (is_live(ctx, idx, bmu_protection_get_state(ctx, idx))) return ESP_OK;

    esp_err_t ret = channel_ready(ctx, idx, CLOSE_IGNORE_OPERATOR_OFF | CLOSE_IGNORE_RETURN);
    if (ret == ESP_ERR_NOT_FINISHED) {
        ret = ESP_ERR_INVALID_STATE; /* son propre délai */
    } else if (ret == ESP_OK) {
        ret = reference_check(ctx, ctx->battery_voltages[idx]);
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "BAT[%d] ON refusé (%s)", idx + 1, esp_err_to_name(ret));
        return ret;
    }
    /* Aucune voie commandée fermée : la voie ne se ferme pas seule. L'arrêt est
     * levé et la reconnexion ferme le groupe en fin de cycle, qui rend le
     * résultat. */
    if (no_commanded_channel(ctx)) {
        if (ctx->operator_off[idx]) {
            ctx->operator_off[idx] = false; /* mémorisé arrêté jusqu'à la fermeture */
            ctx->pending_was_off |= 1u << idx;
        }
        if (ctx->return_required[idx]) {
            ctx->return_required[idx] = false; /* rendu si le ON est abandonné */
            ctx->pending_was_return |= 1u << idx;
        }
        if (ctx->ov_return_required[idx]) {
            ctx->ov_return_required[idx] = false;
            ctx->pending_was_ov |= 1u << idx;
        }
        ctx->pending_mask |= 1u << idx;
        ctx->explicit_mask |= 1u << idx;
        ctx->pending_since_ms[idx] = now_ms();
        ctx->deferred = (int8_t)idx;
        return ESP_ERR_NOT_FINISHED;
    }

    /* Fermeture confirmée : close_group lève l'exigence de retour */
    ret = close_one(ctx, idx);
    if (ret == ESP_OK && ctx->operator_off[idx]) {
        ctx->operator_off[idx] = false;
        ctx->store_dirty = true;
    }
    return ret;
}

/* ── R_int : ouverture et refermeture demandées à la protection ────── */
static esp_err_t rint_open_channel(bmu_protection_ctx_t *ctx, int idx)
{
    if (!ctx->store_ok || !may_switch_on(ctx, idx) || !bmu_protection_topology_ok(ctx) ||
        !ctx->meas_ok[idx] || ctx->off_unconfirmed[idx] ||
        any_stray(ctx) || /* la voie ne pourrait pas être refermée */
        !is_live(ctx, idx, bmu_protection_get_state(ctx, idx))) {
        return ESP_ERR_INVALID_STATE;
    }

    int others = 0;
    for (int j = 0; j < ctx->nb_ina; j++) {
        if (ctx->error_latched[j] || ctx->locked[j] || ctx->rint_open[j]) {
            return ESP_ERR_INVALID_STATE;
        }
        if (j != idx && is_live(ctx, j, bmu_protection_get_state(ctx, j))) others++;
    }
    if (others == 0) return ESP_ERR_INVALID_STATE;

    /* La charge de la voie, répartie sur les autres, doit laisser chacune sous
     * BMU_RINT_TRANSFER_RATIO du seuil de courant réversible. */
    const float limit_a = BMU_RINT_TRANSFER_RATIO * BMU_MAX_CURRENT_MA / 1000.0f;
    const float share_a = ctx->battery_currents[idx] / others;
    for (int j = 0; j < ctx->nb_ina; j++) {
        if (j == idx || !is_live(ctx, j, bmu_protection_get_state(ctx, j))) continue;
        if (!ctx->meas_ok[j] || fabs(ctx->battery_currents[j] + share_a) > limit_a) {
            ESP_LOGW(TAG, "BAT[%d] R_int refusée : charge non reportable sur BAT[%d]",
                     idx + 1, j + 1);
            return ESP_ERR_INVALID_STATE;
        }
    }

    ctx->rint_open[idx] = true;
    ctx->rint_rejoin &= ~(1u << idx);
    ctx->rint_open_ms[idx] = now_ms();
    set_state(ctx, idx, BMU_STATE_DISCONNECTED);
    note_cut(ctx, idx, BMU_CUT_RINT);
    const esp_err_t ret = force_off(ctx, idx);
    led(ctx, idx, true, false);
    return ret;
}

/* ESP_ERR_NOT_FINISHED : la voie reste réservée, redemander plus tard. */
static esp_err_t rint_close_channel(bmu_protection_ctx_t *ctx, int idx)
{
    if (!ctx->rint_open[idx]) {
        /* Rendue à la reconnexion quand le bus est tombé : fin normale */
        if (!(ctx->rint_rejoin & (1u << idx))) return ESP_ERR_INVALID_STATE;
        if (is_live(ctx, idx, ctx->battery_state[idx])) return ESP_OK;
        if (any_stray(ctx)) return ESP_ERR_INVALID_STATE;
        const esp_err_t ready = channel_ready(ctx, idx, 0);
        return (ready == ESP_OK || ready == ESP_ERR_NOT_FINISHED) ? BMU_ERR_JOINS_GROUP : ready;
    }

    /* Voie passante apparue pendant la mesure : pas de refermeture automatique */
    if (any_stray(ctx)) {
        ctx->rint_open[idx] = false;
        ctx->overload_reclose[idx] = true;
        return ESP_ERR_INVALID_STATE;
    }

    if (no_commanded_channel(ctx)) { /* comme un ON manuel : jamais seule */
        const esp_err_t ready = channel_ready(ctx, idx, CLOSE_AFTER_RINT);
        if (ready == ESP_ERR_NOT_FINISHED) return ready; /* son propre délai */
        ctx->rint_open[idx] = false;
        if (ready != ESP_OK) return ready;
        ctx->rint_rejoin |= 1u << idx;
        ctx->overload_reclose[idx] = true;
        if (bus_waiting(ctx, idx)) return BMU_ERR_JOINS_GROUP;
        ctx->pending_mask |= 1u << idx;
        ctx->pending_since_ms[idx] = now_ms();
        ctx->deferred = (int8_t)idx;
        return ESP_ERR_NOT_FINISHED;
    }

    const esp_err_t ret = close_allowed(ctx, idx, CLOSE_AFTER_RINT);
    if (ret == ESP_ERR_NOT_FINISHED) return ret;
    ctx->rint_open[idx] = false;
    return ret == ESP_OK ? close_one(ctx, idx) : ret;
}

/* ── File de commandes ─────────────────────────────────────────────── */
static esp_err_t post_cmd(bmu_protection_ctx_t *ctx, bmu_cmd_type_t type, uint8_t battery_idx,
                          bool on, uint32_t ttl_ms, uint32_t *ticket)
{
    if (ctx == NULL || ctx->queues.q_cmd == NULL) return ESP_ERR_INVALID_STATE;

    bmu_cmd_t cmd = {};
    cmd.type = type;
    cmd.ticket = __atomic_add_fetch(&ctx->next_ticket, 1, __ATOMIC_SEQ_CST);
    cmd.deadline_ms = now_ms() + ttl_ms;
    cmd.payload.web_switch.battery_idx = battery_idx;
    cmd.payload.web_switch.on = on;
    if (xQueueSend(ctx->queues.q_cmd, &cmd, 0) != pdTRUE) return ESP_ERR_NO_MEM;
    if (ticket != NULL) *ticket = cmd.ticket;
    return ESP_OK;
}

esp_err_t bmu_protection_post(bmu_protection_ctx_t *ctx, bmu_cmd_type_t type,
                              uint8_t battery_idx, bool on, uint32_t *ticket)
{
    return post_cmd(ctx, type, battery_idx, on, BMU_CMD_TTL_MS, ticket);
}

bool bmu_protection_get_result(bmu_protection_ctx_t *ctx, uint32_t ticket, esp_err_t *out)
{
    bool done = false;
    if (ticket != 0 && xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        if (ctx->results[ticket % BMU_CMD_RESULTS].ticket == ticket) {
            *out = ctx->results[ticket % BMU_CMD_RESULTS].result;
            done = true;
        }
        xSemaphoreGive(ctx->state_mutex);
    }
    return done;
}

esp_err_t bmu_protection_wait(bmu_protection_ctx_t *ctx, uint32_t ticket, uint32_t timeout_ms)
{
    esp_err_t ret = ESP_ERR_TIMEOUT;
    for (uint32_t waited = 0; waited < timeout_ms; waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (bmu_protection_get_result(ctx, ticket, &ret)) return ret;
    }
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        if (ticket != 0 && ctx->pending_ticket[i] == ticket) return ESP_ERR_NOT_FINISHED;
    }
    /* Répondue entre la dernière lecture et le contrôle ci-dessus */
    return bmu_protection_get_result(ctx, ticket, &ret) ? ret : ESP_ERR_TIMEOUT;
}

esp_err_t bmu_protection_request(bmu_protection_ctx_t *ctx, bmu_cmd_type_t type,
                                 uint8_t battery_idx, bool on, uint32_t timeout_ms)
{
    uint32_t ticket = 0;
    const esp_err_t ret = post_cmd(ctx, type, battery_idx, on, timeout_ms, &ticket);
    if (ret != ESP_OK) return ret;
    return bmu_protection_wait(ctx, ticket, timeout_ms);
}

static esp_err_t execute_channel_cmd(bmu_protection_ctx_t *ctx, const bmu_cmd_t *cmd)
{
    /* Un appelant qui n'attend plus ne doit pas voir sa commande s'exécuter
     * plus tard. Un OFF est toujours exécuté. */
    const bool is_off = cmd->type == CMD_WEB_SWITCH && !cmd->payload.web_switch.on;
    if (!is_off && cmd->deadline_ms != 0 && now_ms() > cmd->deadline_ms) return ESP_ERR_TIMEOUT;

    if (cmd->type == CMD_UNLOCK_ALL) return bmu_protection_unlock_all(ctx);
    if (cmd->type == CMD_RESET_STORE) return bmu_protection_reset_store(ctx);
    if (cmd->type == CMD_ACK_OVERLOAD) return bmu_protection_ack_overload(ctx);
    if (cmd->type == CMD_END_FORCED) return bmu_protection_end_forced(ctx);
    if (cmd->type == CMD_CHARGE_FLEET) return bmu_protection_charge_fleet(ctx, &ctx->command_count);

    const int idx = cmd->payload.web_switch.battery_idx;
    if (idx >= ctx->nb_ina) return ESP_ERR_INVALID_ARG;

    switch (cmd->type) {
    case CMD_WEB_SWITCH:
        ESP_LOGI(TAG, "CMD switch bat=%d on=%d", idx, cmd->payload.web_switch.on);
        return bmu_protection_web_switch(ctx, idx, cmd->payload.web_switch.on);
    case CMD_RESET:      return bmu_protection_reset_switch_count(ctx, idx);
    case CMD_ACK_ERROR:  return bmu_protection_ack_error(ctx, idx);
    case CMD_RINT_OPEN:  return rint_open_channel(ctx, idx);
    case CMD_RINT_CLOSE: return rint_close_channel(ctx, idx);
    case CMD_RINT_ABORT: ctx->rint_open[idx] = false; return ESP_OK;
    case CMD_CONFIRM_BOARD_REMOVED: return bmu_protection_confirm_board_removed(ctx, idx);
    default:             return ESP_ERR_INVALID_ARG;
    }
}

esp_err_t bmu_protection_update_topology(bmu_protection_ctx_t *ctx,
                                          uint8_t new_nb_ina,
                                          uint8_t new_nb_tca)
{
    if (new_nb_ina > BMU_MAX_BATTERIES || new_nb_tca > BMU_MAX_TCA) {
        return ESP_ERR_INVALID_ARG;
    }

    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    uint8_t old_nb_ina = ctx->nb_ina;

    /* Emplacements ajoutés ou retirés : mesures remises à zéro. Les verrous
     * suivent l'emplacement ; le compteur reste avec LOCKED. */
    const int low = old_nb_ina < new_nb_ina ? old_nb_ina : new_nb_ina;
    const int high = old_nb_ina < new_nb_ina ? new_nb_ina : old_nb_ina;
    for (int i = low; i < high; i++) {
        ctx->battery_state[i] = latched_or(ctx, i, BMU_STATE_DISCONNECTED);
        ctx->battery_voltages[i] = 0;
        ctx->meas_ok[i] = false;
        ctx->cut_cause[i] = BMU_CUT_NONE;
        ctx->return_required[i] = false;
        ctx->ov_return_required[i] = false;
        ctx->stray_count[i] = 0; /* l'alerte, elle, reste */
        ctx->quiet_count[i] = 0;
        ctx->charge_mask &= ~(1u << i);
        ctx->charge_lifted &= ~(1u << i);
        ctx->ov_count[i] = 0;
        if (!ctx->locked[i]) ctx->nb_switch[i] = 0;
    }

    ctx->nb_ina = new_nb_ina;
    ctx->nb_tca = new_nb_tca;

    xSemaphoreGive(ctx->state_mutex);

    if (new_nb_ina != old_nb_ina) {
        ESP_LOGI(TAG, "Topology updated: %d→%d INA, %d TCA",
                 old_nb_ina, new_nb_ina, new_nb_tca);
    }

    return ESP_OK;
}

// ── RTOS queue / task API (Phase 2) ─────────────────────────────────

esp_err_t bmu_protection_set_queues(bmu_protection_ctx_t *ctx,
                                     const bmu_protection_queues_t *queues) {
    if (!ctx || !queues) return ESP_ERR_INVALID_ARG;
    ctx->queues = *queues;
    ctx->cycle_count = 0;
    return ESP_OK;
}

void bmu_protection_publish_snapshot(bmu_protection_ctx_t *ctx) {
    bmu_snapshot_t snap = {};
    snap.timestamp_ms = (uint32_t)(esp_timer_get_time() / 1000);
    snap.cycle_count = ctx->cycle_count++;

    float max_v = 0, sum_v = 0;
    int count_connected = 0;

    /* Copie de tout l'état partagé sous state_mutex (audit H1) : sans cela,
     * la lecture concurrente avec la mesure / le hotplug (qui compacte
     * les tableaux) produit un snapshot incohérent diffusé au
     * display et BLE. xQueueOverwrite est fait hors mutex ensuite. */
    if (xSemaphoreTake(ctx->state_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return; /* mutex indisponible — on saute la publication de ce cycle */
    }
    snap.nb_batteries = ctx->nb_ina;
    snap.topology_ok = bmu_protection_topology_ok(ctx);
    snap.store_ok = ctx->store_ok;
    snap.chemistry = BMU_CHEMISTRY;
    snap.overload_worst = ctx->overload_worst;
    snap.fleet_overload = ctx->fleet_overload;
    for (int i = 0; i < ctx->nb_ina; i++) {
        snap.battery[i].voltage_mv  = ctx->battery_voltages[i];
        snap.battery[i].state       = ctx->battery_state[i];
        snap.battery[i].nb_switches = (uint8_t)ctx->nb_switch[i];
        snap.battery[i].health_score = ctx->ina_health[i].score;
        snap.battery[i].balancer_active = false;
        snap.battery[i].off_unconfirmed = ctx->off_unconfirmed[i];
        snap.battery[i].close_blocked = ctx->close_fail[i] >= BMU_CLOSE_FAIL_MAX;
        snap.battery[i].current_a = ctx->battery_currents[i];
        snap.battery[i].cut_cause = ctx->cut_cause[i];
        snap.battery[i].stray_current = ctx->stray_current[i];

        if (ctx->battery_state[i] == BMU_STATE_CONNECTED ||
            ctx->battery_state[i] == BMU_STATE_RECONNECTING) {
            if (ctx->battery_voltages[i] > max_v)
                max_v = ctx->battery_voltages[i];
            sum_v += ctx->battery_voltages[i];
            count_connected++;
        }
    }
    xSemaphoreGive(ctx->state_mutex);

    snap.fleet_max_mv = max_v;
    snap.fleet_mean_mv = count_connected > 0 ? sum_v / count_connected : 0;

    if (ctx->queues.q_display)
        xQueueOverwrite(ctx->queues.q_display, &snap);
    if (ctx->queues.q_ble)
        xQueueOverwrite(ctx->queues.q_ble, &snap);
}

/* Résultat réel des commandes différées, après la reconnexion du cycle. Une
 * demande reste en attente tant que la voie pourrait encore se fermer avec le
 * groupe (une autre attend son délai), au plus le délai de reconnexion. Un refus
 * repose l'arrêt qui précédait le ON. */
static void resolve_pending(bmu_protection_ctx_t *ctx)
{
    for (int i = 0; i < BMU_MAX_BATTERIES; i++) {
        const uint32_t bit = 1u << i;
        if (!(ctx->pending_mask & bit)) continue;

        if (is_live(ctx, i, ctx->battery_state[i])) {
            if (ctx->pending_was_off & bit) {
                ctx->pending_was_off &= ~bit;
                ctx->store_dirty = true;
            }
            drop_pending(ctx, i, ESP_OK);
            continue;
        }

        esp_err_t result = ESP_FAIL;
        if (!(ctx->failed_mask & bit)) {
            /* Une refermeture R_int différée ne passe pas une voie passante */
            result = any_stray(ctx) && !(ctx->explicit_mask & bit)
                         ? ESP_ERR_INVALID_STATE : channel_ready(ctx, i, 0);
            if (result == ESP_OK) {
                result = reference_check(ctx, ctx->battery_voltages[i]);
            }
            if (result == ESP_OK) {
                if (now_ms() - ctx->pending_since_ms[i] <= BMU_RECONNECT_DELAY_MS) continue;
                result = ESP_ERR_TIMEOUT;
            } else if (result == ESP_ERR_NOT_FINISHED) {
                result = ESP_ERR_INVALID_STATE; /* recoupée : son propre délai */
            }
        }
        if (ctx->pending_was_off & bit) {
            ctx->pending_was_off &= ~bit;
            ctx->operator_off[i] = true;
        }
        drop_pending(ctx, i, result);
    }
}

void bmu_protection_process_commands(bmu_protection_ctx_t *ctx) {
    if (!ctx->queues.q_cmd) return;
    bmu_cmd_t cmd;
    while (xQueueReceive(ctx->queues.q_cmd, &cmd, 0) == pdTRUE) {
        esp_err_t result = ESP_OK;
        ctx->deferred = -1;
        ctx->command_count = 0;
        switch (cmd.type) {
        case CMD_TOPOLOGY_CHANGED:
            ESP_LOGI(TAG, "CMD topology nb_ina=%d nb_tca=%d",
                     cmd.payload.topology.nb_ina,
                     cmd.payload.topology.nb_tca);
            result = bmu_protection_update_topology(ctx,
                                                    cmd.payload.topology.nb_ina,
                                                    cmd.payload.topology.nb_tca);
            break;
        case CMD_CONFIG_UPDATE:
            ESP_LOGI(TAG, "CMD config_update");
            break;
        case CMD_BUS_RECOVERY:
            ESP_LOGW(TAG, "CMD bus_recovery bus=%d",
                     cmd.payload.bus_recovery.bus_id);
            result = bmu_i2c_bus_recover();
            break;
        default:
            result = execute_channel_cmd(ctx, &cmd);
            break;
        }
        if (ctx->deferred >= 0) {
            /* Répondu plus tard ; la demande précédente sur la voie d'abord */
            const uint32_t older = ctx->pending_ticket[ctx->deferred];
            if (older != 0 && older != cmd.ticket) {
                store_result(ctx, older, ESP_ERR_INVALID_STATE, BMU_REFUSAL_UNKNOWN,
                             (uint8_t)ctx->deferred); /* remplacée */
            }
            ctx->pending_ticket[ctx->deferred] = cmd.ticket;
        } else {
            uint8_t channel = BMU_REFUSAL_NO_CHANNEL;
            const bmu_refusal_t refusal = command_refusal(ctx, &cmd, result, &channel);
            store_result(ctx, cmd.ticket, result, refusal, channel);
        }
    }
    ctx->command_count = 0;
}

void bmu_protection_run_cycle(bmu_protection_ctx_t *ctx)
{
    const float max_mv = fleet_max_mv(ctx);
    ctx->failed_mask = 0;

    bmu_protection_process_commands(ctx);

    /* Toutes les voies sont mesurées avant de juger : la surcharge parc se lit
     * sur l'ensemble. */
    sample_t samples[BMU_MAX_BATTERIES] = {};
    const int nb = ctx->nb_ina; /* le hotplug peut l'augmenter pendant le cycle */
    for (int i = 0; i < nb; i++) measure_channel(ctx, i, &samples[i]);
    for (int i = 0; i < nb; i++) detect_stray(ctx, i, &samples[i]);

    const overload_t overload = check_fleet_overload(ctx, samples, max_mv);
    open_faulty_channels(ctx, samples, nb, max_mv, &overload);
    for (int i = 0; i < nb; i++) {
        if (samples[i].red) led(ctx, i, true, false);
    }
    for (int i = 0; i < nb; i++) judge_hard_fault(ctx, i, &samples[i], &overload);
    for (int i = 0; i < nb; i++) judge_channel(ctx, i, &samples[i], max_mv);
    /* Aucune attente entre deux coupures ; une seule avant de refermer */
    if (ctx->cut_done) vTaskDelay(pdMS_TO_TICKS(5));
    ctx->cut_done = false;
    confirm_undervoltage(ctx);
    confirm_overvoltage(ctx);
    if (!overload.opened) reconnect(ctx, samples);
    resolve_pending(ctx);
    restore_charge_return(ctx);

    persist_flush(ctx); /* après toutes les ouvertures du cycle */
    bmu_protection_publish_snapshot(ctx);

    // Yield to avoid starving lower-prio tasks (display, IDLE)
    vTaskDelay(1);
}

static void protection_task(void *arg) {
    bmu_protection_ctx_t *ctx = (bmu_protection_ctx_t *)arg;
    const TickType_t period = pdMS_TO_TICKS(ctx->task_period_ms);

    ESP_LOGI(TAG, "Protection task started (period=%lums, prio=%d)",
             (unsigned long)ctx->task_period_ms, (int)uxTaskPriorityGet(NULL));

    /* S'enregistrer au WDT pour detecter les spins I2C */
    esp_err_t wdt_ret = esp_task_wdt_add(NULL);
    if (wdt_ret != ESP_OK && wdt_ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "WDT register failed: %s", esp_err_to_name(wdt_ret));
    }

    // Warm-up: 5 cycles to stabilize INA237 voltage cache
    for (int w = 0; w < 5; w++) {
        for (int i = 0; i < ctx->nb_ina; i++) {
            float v, c;
            if (bmu_ina237_read_voltage_current(&ctx->ina_devices[i], &v, &c) == ESP_OK && v > 0) ctx->battery_voltages[i] = v;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    // Reset last_wake AFTER warm-up so vTaskDelayUntil doesn't try to catch up
    TickType_t last_wake = xTaskGetTickCount();

    while (true) {
        esp_task_wdt_reset();  /* feed watchdog — debut de cycle */

        bmu_protection_run_cycle(ctx);

        esp_task_wdt_reset();  /* feed watchdog — fin de cycle */

        vTaskDelayUntil(&last_wake, period);
    }
}

esp_err_t bmu_protection_start_task(bmu_protection_ctx_t *ctx,
                                     uint32_t period_ms,
                                     UBaseType_t priority,
                                     uint32_t stack_size) {
    ctx->task_period_ms = period_ms;
    BaseType_t ret = xTaskCreate(protection_task, "protection",
                                  stack_size, ctx, priority, &ctx->task_handle);
    return (ret == pdPASS) ? ESP_OK : ESP_FAIL;
}
