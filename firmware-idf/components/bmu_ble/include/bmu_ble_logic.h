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
#include <string.h>

#define BLE_LOGIC_MAX_LINKS     5
/** Délai de procédure SMP : au-delà, le code affiché n'est plus utilisable. */
#define BLE_PASSKEY_TIMEOUT_MS  30000
#define BLE_PASSKEY_MODULUS     1000000u
/** Échecs de code qui ferment la fenêtre. */
#define BLE_PAIRING_MAX_FAILURES 3
/** Durée d'affichage de ce blocage à l'écran. */
#define BLE_PAIRING_BLOCKED_MS  60000
#define BLE_KEY_SIZE            16

/* ── Nom annoncé ─────────────────────────────────────────────────── */

/** 31 octets d'annonce moins les drapeaux (3) et l'en-tête du nom (2). */
#define BLE_NAME_MAX      26
#define BLE_NAME_SIZE     (BLE_NAME_MAX + 1)
/** « -XXXX » : deux derniers octets de l'adresse de la puce. */
#define BLE_NAME_SUFFIX   5

/**
 * « KXKM-BMU-<nom>-XXXX », unique par boîtier. Au-delà de max_len (au moins
 * BLE_NAME_SUFFIX + 1), le début est tronqué et le suffixe reste entier.
 */
static inline void ble_adv_name(char *out, size_t size, const char *device,
                                const uint8_t mac[6], size_t max_len)
{
    if (size == 0) return;
    /* Copies bornées plutôt que snprintf : la troncature est voulue */
    char head[64] = "KXKM-BMU-";
    strncat(head, device != 0 ? device : "", sizeof(head) - strlen(head) - 1);
    size_t keep = max_len > BLE_NAME_SUFFIX ? max_len - BLE_NAME_SUFFIX : 0;
    if (strlen(head) > keep) head[keep] = '\0';
    for (size_t n = strlen(head); n > 0 && head[n - 1] == '-'; n--) head[n - 1] = '\0';

    static const char HEX[] = "0123456789ABCDEF";
    const char suffix[BLE_NAME_SUFFIX + 1] = {
        '-', HEX[mac[4] >> 4], HEX[mac[4] & 15], HEX[mac[5] >> 4], HEX[mac[5] & 15], '\0'};
    size_t used = strlen(head);
    if (used > size - 1) used = size - 1;
    memcpy(out, head, used);
    size_t tail = BLE_NAME_SUFFIX;
    if (tail > size - 1 - used) tail = size - 1 - used;
    memcpy(out + used, suffix, tail);
    out[used + tail] = '\0';
}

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

/* ── Liaison mise de côté pendant un réappairage ─────────────────── */

typedef struct {
    bool     active;
    uint16_t conn; /**< Lien qui détient la liaison retirée */
} ble_aside_t;

/**
 * Une liaison ne se retire que si aucune autre n'est de côté, aucun code n'est
 * en cours sur un autre lien et aucun oubli n'est demandé.
 */
static inline bool ble_aside_may_take(const ble_aside_t *a, const ble_passkey_t *p,
                                      bool forgetting, uint16_t conn, int64_t now_ms)
{
    if (forgetting || a->active) return false;
    return !p->active || p->conn == conn || now_ms >= p->until_ms;
}

static inline void ble_aside_take(ble_aside_t *a, uint16_t conn)
{
    a->active = true;
    a->conn = conn;
}

typedef enum {
    BLE_ASIDE_NOT_MINE = 0,
    BLE_ASIDE_RESTORE,
    BLE_ASIDE_DISCARD,
} ble_aside_end_t;

/**
 * Fin du réappairage d'un lien. L'ancienne liaison n'est rendue que si
 * l'appairage a échoué, que son adresse n'en a pas retrouvé une (elle serait
 * écrasée) et qu'aucun oubli n'est en cours.
 */
static inline ble_aside_end_t ble_aside_settle(ble_aside_t *a, uint16_t conn, bool failed,
                                               bool addr_has_bond, bool forgetting)
{
    if (!a->active || a->conn != conn) return BLE_ASIDE_NOT_MINE;
    a->active = false;
    return failed && !addr_has_bond && !forgetting ? BLE_ASIDE_RESTORE : BLE_ASIDE_DISCARD;
}

typedef enum {
    BLE_CODE_ACCEPT = 0,
    BLE_CODE_REFUSE,            /**< Couper le demandeur */
    BLE_CODE_REFUSE_DROP_HOLDER,/**< Couper aussi le détenteur de la liaison */
} ble_code_verdict_t;

/**
 * Demande de code d'un lien. Fenêtre ouverte, un autre lien détenteur d'une
 * liaison de côté est coupé : sa procédure a pu disparaître sans événement, et
 * sa coupure rend la liaison. Un code actif remplacé sur le même lien compte un
 * échec.
 */
static inline ble_code_verdict_t ble_code_request(ble_pairing_window_t *w, ble_passkey_t *p,
                                                  const ble_aside_t *a, bool forgetting,
                                                  uint16_t conn, uint32_t code,
                                                  int64_t now_ms)
{
    if (forgetting) return BLE_CODE_REFUSE;
    if (a->active && a->conn != conn) {
        if (!ble_window_is_open(w, now_ms)) return BLE_CODE_REFUSE;
        w->refused_other = true;
        return BLE_CODE_REFUSE_DROP_HOLDER;
    }
    if (p->active && p->conn == conn) ble_pairing_failed(w, p, conn, now_ms);
    if (!ble_passkey_may_start(w, p, conn, now_ms)) {
        if (ble_window_is_open(w, now_ms)) w->refused_other = true;
        return BLE_CODE_REFUSE;
    }
    ble_passkey_start(p, conn, code, now_ms);
    return BLE_CODE_ACCEPT;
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

static inline bool ble_links_empty(const ble_links_t *l)
{
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (l->link[i].used) return false;
    }
    return true;
}

static inline bool ble_any_rejected(const ble_links_t *l)
{
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (l->link[i].used && l->link[i].rejected) return true;
    }
    return false;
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
 * Délai laissé à un lien non appairé : fenêtre fermée, un inconnu est coupé
 * vite dès qu'un appareil lié est là, et libère sa place.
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
    case 4: *cmd = CMD_CHARGE_FLEET; return true; /* groupe : soumis au débit ON */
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

/* ── Abonnés au statut de commande ───────────────────────────────── */

typedef struct {
    bool     used[BLE_LOGIC_MAX_LINKS];
    uint16_t conn[BLE_LOGIC_MAX_LINKS];
} ble_subs_t;

static inline bool ble_subs_has(const ble_subs_t *s, uint16_t conn)
{
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (s->used[i] && s->conn[i] == conn) return true;
    }
    return false;
}

static inline void ble_subs_set(ble_subs_t *s, uint16_t conn, bool subscribed)
{
    for (int i = 0; i < BLE_LOGIC_MAX_LINKS; i++) {
        if (s->used[i] && s->conn[i] == conn) s->used[i] = false;
    }
    for (int i = 0; subscribed && i < BLE_LOGIC_MAX_LINKS; i++) {
        if (!s->used[i]) {
            s->used[i] = true;
            s->conn[i] = conn;
            return;
        }
    }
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
    bool    link_rejected; /**< CCCD et adresse : un lien sans code est là */
    bool    forgetting;    /**< Oubli de tous les appareils en cours */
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
        return !r->forgetting && !r->addr_zero && r->authenticated && r->sc &&
                       r->key_size == BLE_KEY_SIZE
                   ? BLE_STORE_PASS : BLE_STORE_REFUSE;
    case BLE_REC_CCCD:
    case BLE_REC_PEER_ADDR:
        return !r->forgetting && !r->link_rejected && !r->addr_zero && r->peer_bonded
                   ? BLE_STORE_PASS : BLE_STORE_SKIP;
    case BLE_REC_LOCAL_IRK:
        return BLE_STORE_PASS;
    default:
        return BLE_STORE_REFUSE;
    }
}

/**
 * Écriture d'un abonnement qui ne fait que poser la marque « valeur changée » :
 * à ne pas transmettre au stockage. La pile la repose à chaque notification
 * pour les pairs absents, et chaque écriture relit toutes les entrées NVS sous
 * le verrou de l'hôte. La marque ne sert qu'à renvoyer la valeur à la
 * reconnexion ; seul Service Changed en a besoin.
 */
static inline bool ble_cccd_write_is_change_mark(bool exists, uint16_t old_flags, bool old_changed,
                                                 uint16_t new_flags, bool new_changed,
                                                 bool is_service_changed)
{
    return exists && !is_service_changed && old_flags == new_flags && !old_changed && new_changed;
}

/* ── Suppressions ────────────────────────────────────────────────── */

/*
 * La pile supprime en boucle tant que le rappel rend 0 : seule la suppression
 * d'UN abonnement désigné (adresse et caractéristique) peut répondre « fait »
 * sans rien avoir supprimé. Toute autre doit finir par « absent ».
 */
typedef enum {
    BLE_DELETE_PASS = 0, /**< Supprimer */
    BLE_DELETE_IGNORE,   /**< Ne rien faire, répondre « fait » */
    BLE_DELETE_ABSENT,   /**< Ne rien faire, répondre « absent » */
} ble_delete_verdict_t;

static inline ble_delete_verdict_t ble_delete_verdict(ble_record_kind_t kind, bool single_cccd,
                                                      bool link_rejected, bool forgetting)
{
    if (forgetting || !link_rejected) return BLE_DELETE_PASS;
    if (kind == BLE_REC_CCCD) return single_cccd ? BLE_DELETE_IGNORE : BLE_DELETE_ABSENT;
    if (kind == BLE_REC_PEER_ADDR) return BLE_DELETE_ABSENT;
    return BLE_DELETE_PASS;
}

/** Se désabonner d'un abonnement non mémorisé n'est pas une erreur. */
static inline bool ble_delete_absent_is_ok(bool absent, bool single_cccd)
{
    return absent && single_cccd;
}
