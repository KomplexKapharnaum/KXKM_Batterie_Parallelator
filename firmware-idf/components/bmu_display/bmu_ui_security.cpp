/**
 * @file bmu_ui_security.cpp
 * @brief Bandeau d'alerte, code d'appairage et actions de sécurité à l'écran.
 */

#include "bmu_ui_security.h"
#include "bmu_ble.h"
#include "bmu_display.h"

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <cmath>
#include <cstdio>

static const char *TAG = "UI_SEC";

/* Commandes postées dont le résultat reste à afficher. */
#define SEC_REQUESTS 4
typedef struct {
    bool                  used;
    bool                  pending_shown;
    bool                  counted; /**< Le résultat porte un nombre de voies */
    uint32_t              ticket;
    int64_t               posted_ms;
    bmu_protection_ctx_t *prot;
    char                  title[32];
} ui_request_t;
static ui_request_t s_requests[SEC_REQUESTS] = {};
static bool s_forget_watch = false;

static bmu_ui_ctx_t *s_ctx = NULL;
static lv_obj_t *s_banner = NULL;
static lv_obj_t *s_banner_label = NULL;
static lv_obj_t *s_code_panel = NULL;
static lv_obj_t *s_code_label = NULL;
static lv_obj_t *s_pairing_label = NULL;

/* ── Lecture de l'état (aucune écriture) ─────────────────────────── */

void bmu_ui_read_channel(bmu_protection_ctx_t *prot, int idx, ui_channel_t *out)
{
    *out = {};
    out->state = bmu_protection_get_state(prot, idx);
    out->error_latched = prot->error_latched[idx];
    out->locked = prot->locked[idx];
    out->operator_off = prot->operator_off[idx];
    out->on_pending = (prot->pending_mask & (1u << idx)) != 0;
    out->held = prot->channel_hold[idx];
    out->close_blocked = prot->close_fail[idx] >= BMU_CLOSE_FAIL_MAX;
    out->off_unconfirmed = prot->off_unconfirmed[idx];
    out->store_ok = prot->store_ok;
    out->fleet_overload = prot->fleet_overload;
    const float v_mv = bmu_protection_get_voltage(prot, idx);
    const float i_a = bmu_protection_get_current(prot, idx);
    out->v_in_range = v_mv >= BMU_MIN_VOLTAGE_MV && v_mv <= BMU_MAX_VOLTAGE_MV;
    out->i_in_range = fabsf(i_a) * 1000.0f <= BMU_MAX_CURRENT_MA;
    out->waiting_return = prot->return_required[idx] && v_mv < BMU_RETURN_VOLTAGE_MV;
    out->waiting_overvoltage = prot->ov_return_required[idx] && v_mv >= BMU_OV_RETURN_VOLTAGE_MV;
    out->last_cut = prot->cut_cause[idx];
    out->error_cause = prot->error_cause[idx];
    out->stray = prot->stray_current[idx];
    for (int i = 0; i < prot->nb_ina && i < BMU_MAX_BATTERIES; i++) {
        if (prot->stray_current[i]) out->auto_suspended = true;
    }
}

static void read_fleet(bmu_protection_ctx_t *prot, ui_fleet_t *out)
{
    *out = {};
    out->fleet_overload = prot->fleet_overload;
    out->store_ok = prot->store_ok;
    for (int b = 0; b < prot->nb_tca && b < BMU_MAX_TCA; b++) {
        const bool present = prot->tca_devices[b].dev != NULL && !prot->tca_devices[b].lost;
        uint8_t mask = 0;
        for (int ch = 0; ch < 4; ch++) {
            if (prot->off_unconfirmed[4 * b + ch]) mask |= 1u << ch;
        }
        if (ui_board_pending_removal(present, mask)) out->lost_boards |= 1u << b;
    }
    for (int i = 0; i < prot->nb_ina && i < BMU_MAX_BATTERIES; i++) {
        if (prot->stray_current[i]) out->stray_channels |= 1u << i;
    }
}

/* ── Boîtes de dialogue ──────────────────────────────────────────── */

static bmu_ui_action_fn s_confirm_fn = NULL;
static int s_confirm_arg = 0;

void bmu_ui_message(const char *title, const char *text)
{
    lv_obj_t *box = lv_msgbox_create(NULL);
    lv_msgbox_add_title(box, title);
    lv_msgbox_add_text(box, text);
    lv_msgbox_add_close_button(box);
    lv_obj_center(box);
}

static void confirm_yes_cb(lv_event_t *e)
{
    lv_obj_t *box = (lv_obj_t *)lv_event_get_user_data(e);
    const bmu_ui_action_fn fn = s_confirm_fn;
    s_confirm_fn = NULL;
    lv_msgbox_close_async(box);
    if (fn) fn(s_confirm_arg);
}

static void confirm_no_cb(lv_event_t *e)
{
    s_confirm_fn = NULL;
    lv_msgbox_close_async((lv_obj_t *)lv_event_get_user_data(e));
}

void bmu_ui_confirm(const char *title, const char *text, bmu_ui_action_fn fn, int arg)
{
    s_confirm_fn = fn;
    s_confirm_arg = arg;

    lv_obj_t *box = lv_msgbox_create(NULL);
    lv_msgbox_add_title(box, title);
    lv_msgbox_add_text(box, text);
    lv_obj_t *yes = lv_msgbox_add_footer_button(box, "Oui");
    lv_obj_t *no = lv_msgbox_add_footer_button(box, "Non");
    lv_obj_add_event_cb(yes, confirm_yes_cb, LV_EVENT_CLICKED, box);
    lv_obj_add_event_cb(no, confirm_no_cb, LV_EVENT_CLICKED, box);
    lv_obj_center(box);
}

static const char *result_text(esp_err_t ret)
{
    switch (ret) {
    case ESP_OK:                return "Fait";
    case ESP_ERR_NOT_ALLOWED:   return "Refuse : verrou actif";
    case ESP_ERR_INVALID_STATE: return "Refuse : cause presente ou sans objet";
    case ESP_ERR_NOT_FINISHED:  return "En attente du groupe";
    case ESP_ERR_NOT_FOUND:     return "Refuse : aucune voie concernee";
    case ESP_ERR_TIMEOUT:       return "Pas de reponse de la protection";
    default:                    return esp_err_to_name(ret);
    }
}

void bmu_ui_request(bmu_protection_ctx_t *prot, bmu_cmd_type_t type, int idx, bool on,
                    const char *title)
{
    /* Sans attendre : ce rappel tient le verrou LVGL */
    uint32_t ticket = 0;
    const esp_err_t ret = bmu_protection_post(prot, type, (uint8_t)idx, on, &ticket);
    ESP_LOGI(TAG, "%s (voie %d) : %s", title, idx + 1, esp_err_to_name(ret));
    if (ret != ESP_OK) {
        bmu_ui_message(title, result_text(ret));
        return;
    }
    /* Toutes les places prises : la plus ancienne n'est plus suivie */
    ui_request_t *slot = &s_requests[0];
    for (ui_request_t &r : s_requests) {
        if (!r.used) { slot = &r; break; }
        if (r.posted_ms < slot->posted_ms) slot = &r;
    }
    *slot = {};
    slot->used = true;
    slot->ticket = ticket;
    slot->posted_ms = esp_timer_get_time() / 1000;
    slot->prot = prot;
    slot->counted = type == CMD_CHARGE_FLEET;
    snprintf(slot->title, sizeof(slot->title), "%s", title);
}

/* Résultats des commandes postées, à chaque rafraîchissement. */
static void poll_requests(void)
{
    const int64_t now = esp_timer_get_time() / 1000;
    for (ui_request_t &r : s_requests) {
        if (!r.used) continue;
        esp_err_t result = ESP_OK;
        bool done = bmu_protection_get_result(r.prot, r.ticket, &result);
        bool deferred = false;
        if (!done && now - r.posted_ms >= UI_REQUEST_ANSWER_MS) {
            /* Attente nulle : dit seulement si la demande est différée */
            const esp_err_t ret = bmu_protection_wait(r.prot, r.ticket, 0);
            deferred = ret == ESP_ERR_NOT_FINISHED;
            if (ret != ESP_ERR_NOT_FINISHED && ret != ESP_ERR_TIMEOUT) {
                done = true;
                result = ret;
            }
        }
        switch (ui_request_step(done, deferred, now - r.posted_ms, r.pending_shown)) {
        case UI_REQ_SHOW_RESULT: {
            char text[48];
            int count = 0;
            if (r.counted && result == ESP_OK &&
                bmu_protection_get_count(r.prot, r.ticket, &count)) {
                ui_charge_done_text(count, text, sizeof(text));
                bmu_ui_message(r.title, text);
            } else {
                bmu_ui_message(r.title, result_text(result));
            }
            r.used = false;
            break;
        }
        case UI_REQ_SHOW_PENDING:
            bmu_ui_message(r.title, result_text(ESP_ERR_NOT_FINISHED));
            r.pending_shown = true;
            break;
        case UI_REQ_SHOW_TIMEOUT:
            bmu_ui_message(r.title, result_text(ESP_ERR_TIMEOUT));
            r.used = false;
            break;
        case UI_REQ_DROP:
            r.used = false;
            break;
        default:
            break;
        }
    }
}

/* ── Section « Securite » ────────────────────────────────────────── */

enum sec_action {
    SEC_ACK_OVERLOAD = 0,
    SEC_UNLOCK_ALL,
    SEC_RESET_STORE,
    SEC_BOARD_REMOVED,
    SEC_PAIRING,
    SEC_FORGET,
    SEC_CHARGE_FLEET,
    SEC_END_FORCED,
};

static void do_ack_overload(int)
{
    bmu_ui_request(s_ctx->prot, CMD_ACK_OVERLOAD, 0, false, "Surcharge parc");
}

static void do_unlock_all(int)
{
    bmu_ui_request(s_ctx->prot, CMD_UNLOCK_ALL, 0, false, "Levee des verrous");
}

static void do_reset_store(int)
{
    bmu_ui_request(s_ctx->prot, CMD_RESET_STORE, 0, false, "Memoire des verrous");
}

static void do_charge_fleet(int)
{
    bmu_ui_request(s_ctx->prot, CMD_CHARGE_FLEET, 0, true, "Mise en charge");
}

static void do_end_forced(int)
{
    bmu_ui_request(s_ctx->prot, CMD_END_FORCED, 0, false, "Marche forcee");
}

static void do_board_removed(int idx)
{
    bmu_ui_request(s_ctx->prot, CMD_CONFIRM_BOARD_REMOVED, idx, false, "Carte retiree");
}

static void do_pairing(int)
{
    if (bmu_ble_open_pairing_window() != ESP_OK) {
        bmu_ui_message("Appairage", "BLE non demarre");
    }
}

static void do_forget(int)
{
    if (bmu_ble_forget_all_start() != ESP_OK) {
        bmu_ui_message("Appareils BLE", "Effacement impossible");
        return;
    }
    s_forget_watch = true;
}

static void sec_button_cb(lv_event_t *e)
{
    if (s_ctx == NULL) return;
    char text[128];
    ui_fleet_t fleet;
    read_fleet(s_ctx->prot, &fleet);

    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case SEC_ACK_OVERLOAD: {
        const int worst = s_ctx->prot->overload_worst;
        if (!fleet.fleet_overload) {
            bmu_ui_message("Surcharge parc", "Aucune surcharge a acquitter");
            return;
        }
        if (worst >= 0) {
            snprintf(text, sizeof(text), "Voie la plus chargee : %s (%d).\nAcquitter ?",
                     bmu_config_get_battery_label(worst), worst + 1);
        } else {
            snprintf(text, sizeof(text), "Voie la plus chargee inconnue.\nAcquitter ?");
        }
        bmu_ui_confirm("Surcharge parc", text, do_ack_overload, 0);
        break;
    }
    case SEC_UNLOCK_ALL:
        bmu_ui_confirm("Levee des verrous", "Deverrouiller toutes les voies LOCKED ?",
                       do_unlock_all, 0);
        break;
    case SEC_END_FORCED:
        if (fleet.stray_channels == 0) {
            bmu_ui_message("Marche forcee", "Aucune voie passante a confirmer");
            return;
        }
        bmu_ui_confirm("Marche forcee",
                       "Le cavalier de marche forcee\nest-il retire ?",
                       do_end_forced, 0);
        break;
    case SEC_CHARGE_FLEET:
        bmu_ui_confirm("Mise en charge",
                       "Fermer les voies sous le seuil de retour\npour les recharger ?",
                       do_charge_fleet, 0);
        break;
    case SEC_RESET_STORE:
        bmu_ui_confirm("Memoire des verrous",
                       "Reinitialiser les verrous ?\nLes verrous perdus ne reviennent pas.",
                       do_reset_store, 0);
        break;
    case SEC_BOARD_REMOVED: {
        int board = 0;
        while (board < BMU_MAX_TCA && !(fleet.lost_boards & (1u << board))) board++;
        if (board == BMU_MAX_TCA) {
            bmu_ui_message("Carte retiree", "Aucune carte en attente");
            return;
        }
        snprintf(text, sizeof(text),
                 "La carte %d (voies %d a %d) est-elle\nphysiquement retiree ?",
                 board + 1, 4 * board + 1, 4 * board + 4);
        bmu_ui_confirm("Carte retiree", text, do_board_removed, 4 * board);
        break;
    }
#if CONFIG_BMU_BLE_ENABLED
    case SEC_PAIRING:
        snprintf(text, sizeof(text), "Accepter un nouvel appareil\npendant %d s ?",
                 CONFIG_BMU_BLE_PAIRING_WINDOW_S);
        bmu_ui_confirm("Appairage", text, do_pairing, 0);
        break;
    case SEC_FORGET:
        bmu_ui_confirm("Appareils BLE", "Oublier tous les appareils appaires ?", do_forget, 0);
        break;
#endif
    default:
        break;
    }
}

static void add_button(lv_obj_t *parent, const char *text, sec_action action)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, lv_pct(100), 30);
    lv_obj_set_style_bg_color(btn, UI_COLOR_CARD_ALT, 0);
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, UI_COLOR_TEXT, 0);
    lv_obj_center(lbl);
    lv_obj_add_event_cb(btn, sec_button_cb, LV_EVENT_CLICKED, (void *)(intptr_t)action);
}

void bmu_ui_security_create(lv_obj_t *parent, bmu_ui_ctx_t *ctx)
{
    s_ctx = ctx;

    lv_obj_t *title = lv_label_create(parent);
    lv_label_set_text(title, "SECURITE");
    lv_obj_set_style_text_color(title, UI_COLOR_WARN, 0);

    add_button(parent, "Acquitter surcharge parc", SEC_ACK_OVERLOAD);
    add_button(parent, "Lever tous les verrous", SEC_UNLOCK_ALL);
    add_button(parent, "Reinitialiser les verrous", SEC_RESET_STORE);
    add_button(parent, "Confirmer carte retiree", SEC_BOARD_REMOVED);
    add_button(parent, "Mise en charge du parc", SEC_CHARGE_FLEET);
    add_button(parent, "Marche forcee terminee", SEC_END_FORCED);
#if CONFIG_BMU_BLE_ENABLED
    add_button(parent, LV_SYMBOL_BLUETOOTH " Appairer un appareil", SEC_PAIRING);
    add_button(parent, "Oublier tous les appareils", SEC_FORGET);
    s_pairing_label = lv_label_create(parent);
    lv_label_set_text(s_pairing_label, "");
    lv_obj_set_style_text_color(s_pairing_label, UI_COLOR_TEXT_SEC, 0);
#endif
}

/* ── Bandeau et code d'appairage ─────────────────────────────────── */

void bmu_ui_banner_create(void)
{
    /* Sur la couche supérieure : visible de tous les onglets et du détail. Le
     * bouton « Ret » du détail, à gauche, reste dégagé, et le bandeau ne prend
     * aucun appui. */
    s_banner = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_banner, 256, LV_SIZE_CONTENT);
    lv_obj_align(s_banner, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_remove_flag(s_banner, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_banner, UI_COLOR_ERR, 0);
    lv_obj_set_style_bg_opa(s_banner, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_banner, 0, 0);
    lv_obj_set_style_radius(s_banner, 0, 0);
    lv_obj_set_style_pad_all(s_banner, 2, 0);
    s_banner_label = lv_label_create(s_banner);
    lv_label_set_text(s_banner_label, "");
    lv_obj_set_width(s_banner_label, lv_pct(100)); /* lignes longues : à la ligne */
    lv_obj_set_style_text_color(s_banner_label, UI_COLOR_TEXT, 0);
    lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN);

    /* Code d'appairage : par-dessus tout, quel que soit l'onglet */
    s_code_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_code_panel, 260, 130);
    lv_obj_center(s_code_panel);
    lv_obj_set_style_bg_color(s_code_panel, UI_COLOR_CARD, 0);
    lv_obj_set_style_border_color(s_code_panel, UI_COLOR_INFO, 0);
    lv_obj_set_style_border_width(s_code_panel, 2, 0);
    lv_obj_t *hint = lv_label_create(s_code_panel);
    lv_label_set_text(hint, "Code a saisir sur le telephone");
    lv_obj_set_style_text_color(hint, UI_COLOR_TEXT_SEC, 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 0);
    s_code_label = lv_label_create(s_code_panel);
    lv_label_set_text(s_code_label, "");
    lv_obj_set_style_text_color(s_code_label, UI_COLOR_TEXT, 0);
#if LV_FONT_MONTSERRAT_32
    lv_obj_set_style_text_font(s_code_label, &lv_font_montserrat_32, 0);
#endif
    lv_obj_align(s_code_label, LV_ALIGN_CENTER, 0, 10);
    lv_obj_add_flag(s_code_panel, LV_OBJ_FLAG_HIDDEN);
}

void bmu_ui_banner_update(bmu_ui_ctx_t *ctx)
{
    if (s_banner == NULL || ctx == NULL || ctx->prot == NULL) return;

    poll_requests();

    ui_fleet_t fleet;
    read_fleet(ctx->prot, &fleet);

#if CONFIG_BMU_BLE_ENABLED
    bmu_ble_pairing_status_t ble;
    bmu_ble_get_pairing_status(&ble);
    fleet.pairing = ble.code_visible;
    fleet.pairing_blocked = ble.blocked;
    fleet.pairing_refused_other = ble.refused_other;

    if (s_forget_watch && ble.forget != BMU_BLE_FORGET_RUNNING) {
        s_forget_watch = false;
        bmu_ui_message("Appareils BLE", ble.forget == BMU_BLE_FORGET_DONE
                                            ? "Tous oublies" : "Echec de l'effacement");
    }

    if (ble.code_visible) {
        if (lv_obj_has_flag(s_code_panel, LV_OBJ_FLAG_HIDDEN)) {
            bmu_display_wake();
            lv_obj_remove_flag(s_code_panel, LV_OBJ_FLAG_HIDDEN);
        }
        lv_label_set_text_fmt(s_code_label, "%03u %03u",
                              (unsigned)(ble.code / 1000), (unsigned)(ble.code % 1000));
        lv_obj_move_foreground(s_code_panel);
    } else if (!lv_obj_has_flag(s_code_panel, LV_OBJ_FLAG_HIDDEN)) {
        lv_label_set_text(s_code_label, "");
        lv_obj_add_flag(s_code_panel, LV_OBJ_FLAG_HIDDEN);
    }

    if (s_pairing_label != NULL) {
        if (ble.blocked) {
            lv_label_set_text(s_pairing_label, "Appairage ferme : 3 echecs de code");
        } else if (ble.window_open) {
            lv_label_set_text_fmt(s_pairing_label, "Appairage ouvert : %u s (echecs %u/3)",
                                  (unsigned)ble.window_remaining_s, (unsigned)ble.failures);
        } else {
            lv_label_set_text_fmt(s_pairing_label, "Appareils appaires : %u",
                                  (unsigned)ble.bonds);
        }
    }
#endif

    char text[384];
    if (ui_banner_text(&fleet, text, sizeof(text))) {
        lv_label_set_text(s_banner_label, text);
        lv_obj_remove_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_banner, LV_OBJ_FLAG_HIDDEN);
    }
}
