#pragma once

/**
 * @file bmu_ble_logic.h
 * @brief Règles BLE sans dépendance NimBLE ni matérielle (testées sur hôte) :
 *        fenêtre d'appairage, code affiché, liens non appairés, limite de
 *        débit des commutations, actions de la caractéristique 0x0031.
 *
 * Aucun verrou ici : l'appelant sérialise les accès.
 */

#include "bmu_types.h"

#include <stdbool.h>
#include <stdint.h>

#define BLE_LOGIC_MAX_LINKS     5
/** Délai de procédure SMP : au-delà, le code affiché n'est plus utilisable. */
#define BLE_PASSKEY_TIMEOUT_MS  30000
#define BLE_PASSKEY_MODULUS     1000000u
/** Échecs de code qui ferment la fenêtre. */
#define BLE_PAIRING_MAX_FAILURES 3
/** Durée d'affichage de ce blocage à l'écran. */
#define BLE_PAIRING_BLOCKED_MS  60000
#define BLE_KEY_SIZE            16

/* ── Fenêtre d'appairage (fermée par défaut) ─────────────────────── */

typedef struct {
    int64_t until_ms;         /**< 0 : fermée */
    int64_t blocked_until_ms; /**< Fermée après trop d'échecs : à afficher */
    uint8_t failures;         /**< Codes présentés sans succès */
    bool    refused_other;    /**< Une autre demande a été refusée */
} ble_pairing_window_t;

static inline void ble_window_open(ble_pairing_window_t *w, int64_t now_ms, int64_t duration_ms)
{
    *w = ble_pairing_window_t{};
    w->until_ms = now_ms + duration_ms;
}

static inline void ble_window_close(ble_pairing_window_t *w) { w->until_ms = 0; }

static inline bool ble_window_is_open(const ble_pairing_window_t *w, int64_t now_ms)
{
    return w->until_ms != 0 && now_ms < w->until_ms;
}

static inline bool ble_window_blocked(const ble_pairing_window_t *w, int64_t now_ms)
{
    return now_ms < w->blocked_until_ms;
}

/** Secondes restantes, arrondies au-dessus ; 0 si fermée. */
static inline uint32_t ble_window_remaining_s(const ble_pairing_window_t *w, int64_t now_ms)
{
    if (!ble_window_is_open(w, now_ms)) return 0;
    return (uint32_t)((w->until_ms - now_ms + 999) / 1000);
}

/* ── Code à 6 chiffres ───────────────────────────────────────────── */

typedef struct {
    bool     active;
    uint16_t conn;
    uint32_t code;
    int64_t  until_ms;
} ble_passkey_t;

/** Code uniforme sur 0..999999 à partir d'un mot aléatoire ; faux : retirer. */
static inline bool ble_passkey_from_random(uint32_t r, uint32_t *code)
{
    const uint32_t limit = UINT32_MAX - (UINT32_MAX % BLE_PASSKEY_MODULUS);
    if (r >= limit) return false;
    *code = r % BLE_PASSKEY_MODULUS;
    return true;
}

/** Un nouvel appairage n'est accepté que fenêtre ouverte, un seul à la fois. */
static inline bool ble_passkey_may_start(const ble_pairing_window_t *w, const ble_passkey_t *p,
                                         uint16_t conn, int64_t now_ms)
{
    if (!ble_window_is_open(w, now_ms)) return false;
    return !p->active || p->conn == conn || now_ms >= p->until_ms;
}

static inline void ble_passkey_start(ble_passkey_t *p, uint16_t conn, uint32_t code, int64_t now_ms)
{
    p->active = true;
    p->conn = conn;
    p->code = code;
    p->until_ms = now_ms + BLE_PASSKEY_TIMEOUT_MS;
}

/** Efface le code s'il appartient à ce lien ; vrai s'il a été effacé. */
static inline bool ble_passkey_clear(ble_passkey_t *p, uint16_t conn)
{
    if (!p->active || p->conn != conn) return false;
    p->active = false;
    p->code = 0;
    return true;
}

static inline bool ble_passkey_expired(const ble_passkey_t *p, int64_t now_ms)
{
    return p->active && now_ms >= p->until_ms;
}

/**
 * Le code de ce lien n'a pas abouti : il est effacé et compté (une seule fois,
 * quel que soit le nombre d'événements). Au troisième, la fenêtre se ferme.
 */
static inline bool ble_pairing_failed(ble_pairing_window_t *w, ble_passkey_t *p,
                                      uint16_t conn, int64_t now_ms)
{
    if (!ble_passkey_clear(p, conn)) return false;
    if (w->failures < BLE_PAIRING_MAX_FAILURES) w->failures++;
    if (w->failures >= BLE_PAIRING_MAX_FAILURES && ble_window_is_open(w, now_ms)) {
        ble_window_close(w);
        w->blocked_until_ms = now_ms + BLE_PAIRING_BLOCKED_MS;
    }
    return true;
}

/* ── Liens ───────────────────────────────────────────────────────── */

typedef struct {
    bool     used;
    bool     secured;   /**< Chiffré et authentifié */
    bool     bonded;    /**< Appareil reconnu à la connexion */
    bool     rejected;  /**< A chiffré sans code : en cours de déconnexion */
    bool     on_seen;
    uint16_t conn;
    int64_t  since_ms;
    int64_t  last_on_ms;
} ble_link_t;

typedef struct {
    ble_link_t link[BLE_LOGIC_MAX_LINKS];
} ble_links_t;

static inline ble_link_t *ble_link_find(ble_links_t *l, uint16_t conn)
{
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (l->link[i].used && l->link[i].conn == conn) return &l->link[i];
    }
    return 0;
}

static inline bool ble_link_add(ble_links_t *l, uint16_t conn, int64_t now_ms)
{
    ble_link_t *slot = ble_link_find(l, conn);
    for (int i = 0; slot == 0 && i < BLE_LOGIC_MAX_LINKS; i++) {
        if (!l->link[i].used) slot = &l->link[i];
    }
    if (slot == 0) return false;
    *slot = ble_link_t{};
    slot->used = true;
    slot->conn = conn;
    slot->since_ms = now_ms;
    return true;
}

static inline void ble_link_remove(ble_links_t *l, uint16_t conn)
{
    ble_link_t *s = ble_link_find(l, conn);
    if (s) *s = ble_link_t{};
}

/** Lien resté non appairé trop longtemps (hors saisie de code en cours). */
static inline bool ble_link_unpaired_expired(const ble_link_t *s, const ble_passkey_t *p,
                                             int64_t now_ms, int64_t timeout_ms)
{
    if (!s->used || s->secured) return false;
    if (p->active && p->conn == s->conn && now_ms < p->until_ms) return false;
    return now_ms - s->since_ms >= timeout_ms;
}

/**
 * Délai laissé à un lien non appairé. La pile ne mène qu'une procédure de
 * sécurité à la fois (BLE_SM_MAX_PROCS = 1) : fenêtre fermée, un inconnu est
 * coupé vite dès qu'un appareil lié est là.
 */
static inline int64_t ble_unpaired_timeout_ms(const ble_links_t *l, const ble_link_t *s,
                                              bool window_open, int64_t long_ms,
                                              int64_t short_ms)
{
    if (window_open || s->bonded) return long_ms;
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        const ble_link_t *o = &l->link[i];
        if (o != s && o->used && (o->secured || o->bonded)) return short_ms;
    }
    return long_ms;
}

/* ── Chiffrement et réappairage ──────────────────────────────────── */

typedef enum {
    BLE_ENC_ACCEPT = 0, /**< Chiffré et authentifié */
    BLE_ENC_FAILED,     /**< Échec : rien à faire de plus */
    BLE_ENC_DROP,       /**< Chiffré sans code : couper, ne rien effacer */
} ble_enc_action_t;

/**
 * Aucune issue n'efface une liaison : après un appairage sans code, l'adresse
 * du lien est celle que le pair a annoncée.
 */
static inline ble_enc_action_t ble_enc_action(int status, bool encrypted, bool authenticated)
{
    if (status != 0) return BLE_ENC_FAILED;
    return encrypted && authenticated ? BLE_ENC_ACCEPT : BLE_ENC_DROP;
}

typedef struct {
    bool    window_open;
    bool    link_rejected;
    bool    addr_zero;     /**< L'adresse nulle vaut joker dans le stockage */
    bool    authenticated; /**< Propriétés annoncées du nouvel appairage */
    bool    sc;
    bool    bonding;
    uint8_t key_size;
} ble_repeat_request_t;

/** Faut-il laisser remplacer une liaison existante ? */
static inline bool ble_repeat_pairing_allowed(const ble_repeat_request_t *r)
{
    return r->window_open && !r->link_rejected && !r->addr_zero && r->authenticated &&
           r->sc && r->bonding && r->key_size == BLE_KEY_SIZE;
}

/**
 * Limite de débit des commutations : un ON par intervalle et par lien.
 * Un OFF passe toujours. Un lien inconnu ne peut pas fermer.
 */
static inline bool ble_switch_allowed(ble_link_t *s, bool on, int64_t now_ms, int64_t interval_ms)
{
    if (!on) return true;
    if (s == 0 || !s->used) return false;
    if (s->on_seen && now_ms - s->last_on_ms < interval_ms) return false;
    s->on_seen = true;
    s->last_on_ms = now_ms;
    return true;
}

/* ── Caractéristique 0x0031 ──────────────────────────────────────── */

/**
 * Octet d'action vers commande de protection. Aucune valeur n'acquitte un
 * ERROR ni une surcharge parc : ces deux actions n'existent qu'à l'écran.
 */
static inline bool ble_reset_action(uint8_t action, bmu_cmd_type_t *cmd)
{
    switch (action) {
    case 0: *cmd = CMD_RESET; return true;                   /* une voie */
    case 1: *cmd = CMD_UNLOCK_ALL; return true;
    case 2: *cmd = CMD_CONFIRM_BOARD_REMOVED; return true;   /* une voie */
    case 3: *cmd = CMD_RESET_STORE; return true;
    default: return false;
    }
}

/* ── Intervalle minimal global (mesures R_int) ───────────────────── */

typedef struct {
    bool    seen;
    int64_t last_ms;
} ble_interval_t;

static inline bool ble_interval_elapsed(const ble_interval_t *i, int64_t now_ms,
                                        int64_t interval_ms)
{
    return !i->seen || now_ms - i->last_ms >= interval_ms;
}

static inline void ble_interval_mark(ble_interval_t *i, int64_t now_ms)
{
    i->seen = true;
    i->last_ms = now_ms;
}

/* ── Stockage des liaisons ───────────────────────────────────────── */

typedef enum {
    BLE_REC_KEY = 0,   /**< Nos clés ou celles du pair */
    BLE_REC_CCCD,
    BLE_REC_PEER_ADDR,
    BLE_REC_LOCAL_IRK,
    BLE_REC_OTHER,
} ble_record_kind_t;

typedef struct {
    ble_record_kind_t kind;
    bool    addr_zero;
    bool    authenticated; /**< Clés seulement */
    bool    sc;            /**< Clés seulement */
    uint8_t key_size;      /**< Clés seulement */
    bool    peer_bonded;   /**< CCCD et adresse : une liaison existe */
} ble_record_t;

typedef enum {
    BLE_STORE_PASS = 0, /**< Écrire */
    BLE_STORE_REFUSE,   /**< Rendre une erreur */
    BLE_STORE_SKIP,     /**< Ne pas mémoriser, sans erreur */
} ble_store_verdict_t;

/**
 * Clés : Secure Connections avec code et 16 octets, sinon erreur (la pile
 * n'installe alors pas l'IRK dans le contrôleur). Abonnement et adresse :
 * seulement pour un pair lié, sans faire échouer l'opération.
 */
static inline ble_store_verdict_t ble_store_verdict(const ble_record_t *r)
{
    switch (r->kind) {
    case BLE_REC_KEY:
        return !r->addr_zero && r->authenticated && r->sc && r->key_size == BLE_KEY_SIZE
                   ? BLE_STORE_PASS : BLE_STORE_REFUSE;
    case BLE_REC_CCCD:
    case BLE_REC_PEER_ADDR:
        return !r->addr_zero && r->peer_bonded ? BLE_STORE_PASS : BLE_STORE_SKIP;
    case BLE_REC_LOCAL_IRK:
        return BLE_STORE_PASS;
    default:
        return BLE_STORE_REFUSE;
    }
}
