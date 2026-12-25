#pragma once

/**
 * @file bmu_ui_security.h
 * @brief Bandeau d'alerte, code d'appairage, section « Securite », boîtes de
 *        confirmation. Toutes les actions sur les voies passent par la file de
 *        commandes de la protection.
 */

#include "bmu_ui.h"
#include "bmu_ui_logic.h"
#include "esp_err.h"

/** Lit (sans rien modifier) l'état d'une voie dans le contexte protection. */
void bmu_ui_read_channel(bmu_protection_ctx_t *prot, int idx, ui_channel_t *out);

typedef void (*bmu_ui_action_fn)(int arg);

/** Boîte « Oui / Non » ; fn(arg) n'est appelée que sur « Oui ». */
void bmu_ui_confirm(const char *title, const char *text, bmu_ui_action_fn fn, int arg);
void bmu_ui_message(const char *title, const char *text);

/** Poste une commande sans attendre ; bmu_ui_banner_update() affiche ensuite
 *  son résultat, refus compris. */
void bmu_ui_request(bmu_protection_ctx_t *prot, bmu_cmd_type_t type, int idx, bool on,
                    const char *title);

void bmu_ui_security_create(lv_obj_t *parent, bmu_ui_ctx_t *ctx);
void bmu_ui_banner_create(void);
void bmu_ui_banner_update(bmu_ui_ctx_t *ctx);
