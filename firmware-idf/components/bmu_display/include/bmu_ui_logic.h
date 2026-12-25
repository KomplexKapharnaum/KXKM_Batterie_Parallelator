#pragma once

/**
 * @file bmu_ui_logic.h
 * @brief Ce que l'écran dit d'une voie et du parc, et l'action qu'il propose.
 *        Sans LVGL ni matériel (testé sur hôte). La protection reste seule
 *        juge : une action proposée peut être refusée.
 *
 * Libellés sans accents : la police LVGL intégrée ne les a pas.
 */

#include "bmu_types.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    bmu_battery_state_t state;
    bool  error_latched;
    bool  locked;
    bool  operator_off;
    bool  on_pending;      /**< ON accepté, en attente du groupe */
    bool  held;            /**< Capteur ou TCA9535 muet : voie tenue coupée */
    bool  close_blocked;   /**< Écartée après des fermetures non confirmées */
    bool  off_unconfirmed;
    bool  store_ok;
    bool  fleet_overload;
    bool  v_in_range;      /**< Dernière mesure de tension dans les seuils */
    bool  i_in_range;
} ui_channel_t;

typedef enum {
    UI_ACTION_NONE = 0,
    UI_ACTION_ACK,         /**< « Acquitter » un ERROR (CMD_ACK_ERROR) */
    UI_ACTION_UNLOCK,      /**< « Deverrouiller » un LOCKED (CMD_RESET) */
    UI_ACTION_REINTEGRATE, /**< « Reintegrer » une voie écartée (CMD_RESET) */
} ui_action_t;

typedef struct {
    const char *etat;
    const char *cause;
    ui_action_t action;
} ui_channel_view_t;

static inline ui_channel_view_t ui_channel_view(const ui_channel_t *c)
{
    ui_channel_view_t v = { "COUPEE", "En attente du groupe", UI_ACTION_NONE };
    const char *measure = !c->v_in_range ? "Tension hors plage"
                        : !c->i_in_range ? "Courant hors plage" : 0;

    if (c->error_latched || c->state == BMU_STATE_ERROR) {
        /* La protection ne mémorise pas la cause : seule la mesure actuelle */
        v.etat = "ERREUR";
        v.cause = measure ? measure : "Defaut verrouille, cause non memorisee";
        v.action = UI_ACTION_ACK;
    } else if (c->locked || c->state == BMU_STATE_LOCKED) {
        v.etat = "VERROUILLEE";
        v.cause = measure ? measure : "Trop de coupures";
        v.action = UI_ACTION_UNLOCK;
    } else if (c->close_blocked) {
        v.etat = "ECARTEE";
        v.cause = "Fermetures non confirmees";
        v.action = UI_ACTION_REINTEGRATE;
    } else if (c->held) {
        v.cause = "Capteur ou TCA muet";
    } else if (c->operator_off) {
        v.etat = "ARRET";
        v.cause = "Arret operateur";
    } else if (c->on_pending) {
        v.etat = "ATTENTE";
        v.cause = "ON en attente du groupe";
    } else if (c->state == BMU_STATE_CONNECTED) {
        v.etat = "CONNECTEE";
        v.cause = "";
    } else if (c->state == BMU_STATE_RECONNECTING) {
        v.etat = "RECONNEXION";
        v.cause = "";
    } else if (!c->store_ok) {
        v.cause = "Verrous perdus";
    } else if (c->fleet_overload) {
        v.cause = "Surcharge parc";
    } else if (measure) {
        v.cause = measure;
    }

    /* Peut-être passante : passe avant toute autre cause */
    if (c->off_unconfirmed) v.cause = "Ouverture non confirmee";
    return v;
}

static inline const char *ui_action_label(ui_action_t a)
{
    switch (a) {
    case UI_ACTION_ACK:         return "Acquitter";
    case UI_ACTION_UNLOCK:      return "Deverrouiller";
    case UI_ACTION_REINTEGRATE: return "Reintegrer";
    default:                    return "";
    }
}

static inline bool ui_action_command(ui_action_t a, bmu_cmd_type_t *cmd)
{
    switch (a) {
    case UI_ACTION_ACK:         *cmd = CMD_ACK_ERROR; return true;
    case UI_ACTION_UNLOCK:
    case UI_ACTION_REINTEGRATE: *cmd = CMD_RESET; return true;
    default:                    return false;
    }
}

/** Carte perdue en attente de confirmation : TCA muet et une voie peut-être passante. */
static inline bool ui_board_pending_removal(bool tca_present, uint8_t off_unconfirmed_mask)
{
    return !tca_present && off_unconfirmed_mask != 0;
}

typedef struct {
    bool    fleet_overload;
    bool    store_ok;
    uint8_t lost_boards;   /**< Un bit par carte à confirmer */
    bool    pairing;       /**< Un code d'appairage est affiché */
    bool    pairing_blocked;       /**< Fenêtre fermée après trop d'échecs */
    bool    pairing_refused_other; /**< Une autre demande a été refusée */
} ui_fleet_t;

/** Texte du bandeau, une alerte par ligne ; vide (et faux) s'il n'y en a pas. */
static inline bool ui_banner_text(const ui_fleet_t *f, char *buf, size_t len)
{
    if (len == 0) return false;
    buf[0] = '\0';
    size_t used = 0;
    auto add = [&](const char *line) {
        if (used >= len) return;
        const int n = snprintf(buf + used, len - used, "%s%s", used ? "\n" : "", line);
        if (n > 0) used += (size_t)n;
    };
    if (f->fleet_overload) add("SURCHARGE PARC");
    if (!f->store_ok) add("VERROUS PERDUS (memoire illisible)");
    for (int b = 0; b < 8; b++) {
        if (!(f->lost_boards & (1u << b))) continue;
        char line[48];
        snprintf(line, sizeof(line), "CARTE %d PERDUE : a confirmer", b + 1);
        add(line);
    }
    if (f->pairing) add("APPAIRAGE EN COURS");
    if (f->pairing_blocked) add("APPAIRAGE FERME : 3 echecs de code");
    if (f->pairing_refused_other) add("Autre demande d'appairage refusee");
    return used != 0;
}

/* ── Commande postée, résultat lu aux rafraîchissements suivants ─── */

/** Au-delà, sans réponse ni demande en attente : la protection ne répond pas. */
#define UI_REQUEST_ANSWER_MS  1000
/** Une demande différée (bus ouvert) n'est plus suivie ensuite. */
#define UI_REQUEST_FORGET_MS  60000

typedef enum {
    UI_REQ_WAIT = 0,     /**< Rien à afficher */
    UI_REQ_SHOW_RESULT,  /**< Résultat disponible : afficher et libérer */
    UI_REQ_SHOW_PENDING, /**< Différée : le dire une fois, continuer */
    UI_REQ_SHOW_TIMEOUT, /**< Pas de réponse : afficher et libérer */
    UI_REQ_DROP,         /**< Suivi abandonné */
} ui_request_step_t;

static inline ui_request_step_t ui_request_step(bool done, bool deferred, int64_t elapsed_ms,
                                                bool pending_shown)
{
    if (done) return UI_REQ_SHOW_RESULT;
    if (elapsed_ms < UI_REQUEST_ANSWER_MS) return UI_REQ_WAIT;
    if (elapsed_ms >= UI_REQUEST_FORGET_MS) return UI_REQ_DROP;
    if (!deferred) return UI_REQ_SHOW_TIMEOUT;
    return pending_shown ? UI_REQ_WAIT : UI_REQ_SHOW_PENDING;
}
