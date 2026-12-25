# Cadrage de l'application iPhone du BMU (réécriture complète)

Date : 2026-12-25. Firmware de référence : commit `ff6d057`, branche `refonte/firmware`. Tous les numéros de ligne du firmware valent pour ce commit (`git show ff6d057:<chemin>`). Pendant la rédaction, un autre agent a modifié `bmu_protection`, `bmu_display`, `bmu_types` et le service Contrôle : seuls les passages « non commité » décrivent ce travail.

Abréviations de chemins (racine : dépôt, branche `refonte/firmware`) :
`BAT` = `firmware-idf/components/bmu_ble/bmu_ble_battery_svc.cpp` ; `SYS` = `.../bmu_ble/bmu_ble_system_svc.cpp` ; `CTL` = `.../bmu_ble/bmu_ble_control_svc.cpp` ; `BLE` = `.../bmu_ble/bmu_ble.cpp` ; `LOGIC` = `.../bmu_ble/include/bmu_ble_logic.h` ; `PROT` = `.../bmu_protection/bmu_protection.cpp` (lignes de `ff6d057`) ; `TYPES` = `.../bmu_types/include/bmu_types.h` ; `VICG` = `.../bmu_ble_victron_gatt/bmu_ble_victron_gatt.cpp` ; `FWDOC` = `firmware-idf/CLAUDE.md` ; `APP` = `iosApp/KXKMBmu` ; `BM` = `iosApp/KXKMBmu/Stubs/BleManager.swift` ; `SPEC-APP` = `docs/superpowers/specs/2026-04-01-smartphone-app-design.md` ; `SPEC-COH` = `docs/superpowers/specs/2026-04-08-ios-firmware-coherence-design.md`.

Étiquettes : `[décidé 2026-12-25]` décision du propriétaire, transmise par l'orchestrateur ; `[défaut]` choix d'un agent, d'une ancienne spec ou du code, jamais confirmé par le propriétaire ; `[proposé]` proposition de ce cadrage ; `[périmé ?]` source dépassée. Dans la partie 5, `[défaut]` suivi d'un `fichier:ligne` veut dire « constaté dans le code ».

## À lire d'abord : cinq faits qui changent la conception

1. **Aucune notification des services du BMU n'arrive** : le firmware les envoie au lien `0xFFFF`, que la pile BLE ne trouve pas. L'application doit relire périodiquement, y compris le résultat d'une commande (5.2).
2. **« Déconnectée » ne prouve pas une coupure.** Si l'ordre d'ouverture échoue, l'état publié est quand même 1 (5.4). L'application doit croiser l'état avec le résultat de la commande, le courant et le bit « voie passante ».
3. **Plusieurs alertes de l'écran du BMU ne sont pas publiées en BLE** : surcharge parc, verrous perdus, carte perdue, ouverture non confirmée, cause de coupure, arrêt opérateur, chimie (5.7, question 1).
4. **L'application actuelle affiche « OK » avant toute commande et un journal d'audit inventé** (5.8). Rien n'est à reprendre de ces deux parties.
5. **Un téléphone non appairé est coupé après 30 s** (5 s dans un cas), même pour lire. L'appairage est donc l'entrée normale de l'application (question 2).

---

## 1. Rôle

L'application sert à la personne qui exploite un parc de batteries KXKM sur le terrain : aujourd'hui Clément, ingénieur firmware et matériel ; d'autres utilisateurs possibles ne sont pas établis (question 6). Elle tourne sur un iPhone sous iOS 17 ou plus, à portée Bluetooth du BMU, sans réseau. Elle permet de voir l'état de chaque batterie, du solaire et du système sans être devant le boîtier, d'envoyer les commandes que le firmware accepte par BLE authentifié, et de garder une trace de ce qui a été fait depuis le téléphone. L'écran tactile du BMU reste la référence : lui seul ouvre la fenêtre d'appairage, acquitte un ERROR ou une surcharge parc, et il est le moyen sûr de couper une batterie. L'application n'est jamais un organe de sécurité : la protection est dans le firmware et fonctionne sans elle.

---

## 2. Situations d'usage

Aucun document ne décrit la posture ni l'attention disponible devant l'application : ces colonnes sont « non établi » sauf mention.

| N° | Lieu | Posture | Attention | Portée radio | Ce que la personne veut faire | Temps disponible | Source |
|----|------|---------|-----------|--------------|-------------------------------|------------------|--------|
| S1 | Installation de scénographie en milieu urbain, hors réseau électrique | Non établi | Non établi | BLE, distance non établie ; pas de réseau supposé | Voir d'un coup d'œil si toutes les batteries portent la charge | Non établi | `specs/00_intake.md` § Contexte et § Besoin (2026-03-25) |
| S2 | Même lieu, une batterie vient d'être coupée | Non établi | Non établi | BLE | Savoir laquelle, si elle reviendra seule, et quoi faire | Non établi | `specs/00_intake.md` § Besoin (coupure et reconnexion automatiques) ; `FWDOC` § Protection |
| S3 | À proximité du BMU | Non établi | Non établi | BLE, en proximité | Mettre une batterie ON ou OFF, lever un verrou | Non établi | `docs/superpowers/specs/2026-03-31-phase9-ble.md` § 1 ; `SPEC-APP` § Objectif |
| S4 | Devant l'écran du BMU, premier appairage | Téléphone en main, écran du BMU sous les yeux (déduit : le code est affiché sur l'écran) | Partagée entre deux écrans | BLE, au contact | Appairer le téléphone | Fenêtre de 60 s ; 30 s pour saisir le code | Décision du 2026-12-25 ; `FWDOC` § BLE ; `LOGIC:19` |
| S5 | Parc déchargé, chargeur branché | Non établi | Non établi | BLE | Remettre le parc en charge | Non établi | Décision du 2026-12-25 (commande « mise en charge du parc ») ; `FWDOC` § Protection |
| S6 | Cavalier J3 posé (marche forcée) ou MOSFET resté passant | Non établi | Non établi | BLE | Savoir quelles voies échappent au firmware | Non établi | Propriétaire : « cavalier MANUAL_SW c'est une marche forcée » ; `docs/audit/hw-gate-drive-vgs-2026-12-25.md` § 5.1 |
| S7 | Installation avec chargeur solaire Victron | Non établi | Non établi | BLE | Voir si le solaire charge et combien il a produit | Non établi | `docs/superpowers/specs/2026-03-30-phase7-vedirect-victron.md` § 1 |
| S8 | Extérieur ou nuit | Non établi | Non établi | BLE | Lire l'état sans être ébloui ni gêné par le soleil | Non établi | `docs/superpowers/specs/2026-03-30-phase6-display-dashboard.md` § 7 (écrit pour l'écran du BMU, pas pour l'application) |
| S9 | Plusieurs BMU à portée (gocab, k-led1, k-led2, tender, kryole) | Non établi | Non établi | Plusieurs BMU visibles | Choisir le bon parc et ne pas se tromper de cible | Non établi | `docs/ml-battery-health-spec.md` § 2.1 ; aide de `BMU_DEVICE_NAME`, `firmware-idf/components/bmu_config/Kconfig`. Que plusieurs soient à portée en même temps : `[proposé]` |
| S10 | Banc ou entretien | Non établi | Non établi | BLE | Mesurer la résistance interne, lire le SOH | Plus de 10 s par batterie mesurée | `docs/superpowers/plans/2026-04-04-validation-terrain.md` Task 2 ; `firmware-idf/components/bmu_rint/include/bmu_rint.h:53` |
| S11 | `[proposé]` Après l'exploitation, loin du BMU | Assis | Pleine | Aucune | Relire ce qui a été fait et quand | Non établi | Aucune ; repris en question 6 |
| S12 | `[proposé]` Montage ou intervention debout | Debout, une main | Faible | BLE | Vérifier une batterie entre deux gestes | Non établi | Aucune ; repris en question 6 |

---

## 3. Besoins

Liste **sans ordre de priorité** (question 7).

| N° | Besoin | Situation | Étiquette |
|----|--------|-----------|-----------|
| B1 | Quand je regarde le parc, je veux voir pour chaque batterie son état, sa tension et son courant, afin de savoir si toutes portent la charge. | S1, S8, S12 | `[décidé 2026-12-25]` « Tableau de bord et commandes » ; contenu de la cellule : `[défaut]` `SPEC-APP` § Écrans 1 |
| B2 | Quand une batterie n'est pas en service, je veux savoir si elle reviendra seule, si je peux agir depuis le téléphone ou si je dois aller à l'écran du BMU, afin de ne pas perdre de temps. | S2 | `[proposé]` seule façon de respecter le partage écran/BLE décidé ; limité par 5.7 |
| B3 | Quand je suis à proximité, je veux mettre une batterie ON ou OFF, afin de ne pas aller à l'écran. | S3 | `[décidé 2026-12-25]` « ON/OFF d'une voie » permis par BLE authentifié |
| B4 | Quand j'envoie une commande, je veux voir si elle est exécutée, en attente, refusée ou sans réponse, afin de ne jamais croire coupée une batterie qui ne l'est pas. | S3, S5 | `[décidé 2026-12-25]` contrainte posée dans la mission ; les quatre issues viennent du firmware (5.4) |
| B5 | Quand des batteries sont verrouillées (LOCKED), je veux lever le verrou d'une voie ou de toutes, afin de les remettre en service. | S2, S3 | `[décidé 2026-12-25]` « levée de LOCKED, levée groupée » |
| B6 | Quand l'écran du BMU signale des verrous perdus ou une carte retirée, je veux réinitialiser la mémoire des verrous ou confirmer le retrait depuis le téléphone, afin de remettre le parc en service. | S2 | `[décidé 2026-12-25]` « réinitialisation de la mémoire des verrous, confirmation d'une carte retirée ». Le téléphone ne voit pas ces deux conditions (5.7) |
| B7 | Quand le parc est déchargé et le chargeur branché, je veux lancer la mise en charge du parc, afin que les batteries se referment ensemble. | S5 | `[décidé 2026-12-25]` commande « mise en charge du parc » ; code d'action **non établi** (5.1 G) |
| B8 | Quand une voie conduit hors commande, je veux être averti et savoir laquelle, afin de ne pas compter sur le firmware ni sur le téléphone pour la couper. | S6 | `[décidé 2026-12-25]` alerte « voie passante hors commande » |
| B9 | Quand je veux utiliser le téléphone avec un BMU, je veux être guidé dans l'appairage, afin de réussir dans la fenêtre de 60 s. | S4 | `[décidé 2026-12-25]` appairage par code à 6 chiffres, fenêtre de 60 s ; guidage : `[proposé]` car l'ordre des gestes compte (5.3) |
| B10 | Quand un chargeur solaire est raccordé, je veux voir sa puissance, son état de charge et la production du jour, afin de savoir s'il charge le parc. | S7 | `[décidé 2026-12-25]` « Solaire et système » |
| B11 | Quand je doute du BMU, je veux voir sa version, sa durée de marche, sa mémoire libre et sa topologie, afin de distinguer un défaut du boîtier d'un défaut de batterie. | S2, S10 | `[décidé 2026-12-25]` « Solaire et système » ; liste des champs : `[défaut]` `SPEC-APP` § Écrans 3 |
| B12 | Quand j'entretiens le parc, je veux déclencher une mesure de résistance interne et lire son résultat, afin de repérer une batterie faible. | S10 | `[décidé 2026-12-25]` déclenchement permis par BLE authentifié |
| B13 | Quand je consulte une batterie, je veux voir son SOH ou « non disponible », afin de disposer de l'estimation sans la prendre pour une mesure. | S10 | `[décidé 2026-12-25]` le SOH reste affiché bien que le modèle ne soit pas validé ; mention « estimation non validée » : `[proposé]` la cible d'apprentissage n'est pas un état de santé mesuré (`FWDOC` § SOH) |
| B14 | Quand je reviens sur une exploitation, je veux relire les commandes envoyées depuis ce téléphone et leur résultat, afin de comprendre ce qui s'est passé. | S11 | `[décidé 2026-12-25]` « Journal d'audit » ; contenu non décidé (question 3) |
| B15 | Quand plusieurs BMU sont à portée, je veux choisir le bon et voir en permanence auquel je suis relié, afin de ne pas commander le mauvais parc. | S9 | `[défaut]` sélecteur existant `APP/Views/Components/DeviceSelectorView.swift:48` ; un seul BMU à la fois : `SPEC-APP` § Hors scope V1 |
| B16 | Quand la liaison tombe ou que les données vieillissent, je veux le voir tout de suite, afin de ne pas lire un état passé comme un état présent. | toutes | `[proposé]` les données ne viennent que par relecture : une relecture arrêtée laisse à l'écran des valeurs plausibles |
| B17 | Quand je connais mes batteries par leur nom, je veux voir ce nom, afin de retrouver la bonne sur l'installation. | S1, S3 | `[défaut]` noms publiés par le firmware (0x0036) ; affichés sur l'écran du BMU. Leur modification depuis le téléphone est en question 5 |

---

## 4. Contraintes

### 4.1 Sécurité et vérité de l'affichage

| N° | Contrainte | Étiquette |
|----|-----------|-----------|
| C1 | Ne jamais laisser croire qu'une batterie est coupée alors que la commande est en attente, refusée ou sans réponse. | `[décidé 2026-12-25]` contrainte de la mission |
| C2 | N'écrire « coupée » que si toutes ces conditions sont réunies : résultat 0 pour cet OFF, puis, sur une lecture faite au moins 2 s après, état différent de 0 et 2, tension non nulle, courant sous 500 mA en valeur absolue, bit « voie passante » à 0. Sinon : « coupure non confirmée, vérifier à l'écran du BMU ». | `[proposé]` l'état passe à 1 même si l'ordre échoue (`PROT:1384-1386`), et un OFF accepté sur une voie en marche forcée rend 0 alors que le courant passe ; 500 mA et le délai d'environ 1,5 s viennent de `firmware-idf/components/bmu_config/Kconfig` et `bmu_protection.h` (`BMU_STRAY_*`) |
| C3 | Signaler toute voie d'état 1, 3 ou 4 dont la tension est non nulle et le courant d'au moins 500 mA, même si le bit « voie passante » est à 0. | `[proposé]` le bit ne se lève pas quand l'ouverture n'est pas confirmée (`PROT:796-803`) |
| C4 | Ne jamais proposer l'acquittement d'un ERROR ni d'une surcharge parc ; dire « à acquitter sur l'écran du BMU ». | `[décidé 2026-12-25]` acquittement « à l'écran du BMU seulement, jamais par BLE » |
| C5 | Rappeler, là où l'on coupe une batterie, que l'écran du BMU est le moyen sûr de couper. | `[décidé 2026-12-25]` « l'écran du BMU reste le moyen sûr de couper une batterie » ; le lieu du rappel : `[proposé]` |
| C6 | Ne jamais afficher comme acquis l'état demandé (pas de bascule optimiste de l'interrupteur) : l'état affiché vient toujours d'une lecture. | `[proposé]` découle de C1 |
| C7 | Distinguer « non disponible » d'une valeur nulle, selon la table 5.5. | `[décidé 2026-12-25]` contrainte de la mission |
| C8 | Afficher l'âge des données ; au-delà de trois relectures manquées, griser les valeurs et interdire de les présenter comme actuelles ; vider l'état « connecté » à la perte du lien. | `[proposé]` seuil à confirmer à l'essai |
| C9 | Marquer l'absence de surveillance : l'application ne voit rien quand elle est en arrière-plan ou hors de portée, et ne doit pas laisser croire l'inverse. | `[proposé]` relecture seulement (5.2) ; notifications hors périmètre V1 dans `SPEC-APP` § Hors scope ; question 8 |
| C10 | Ne pas colorer les tensions selon des seuils écrits dans l'application. | `[proposé]` la chimie est choisie à la compilation et n'est pas publiée (5.7) ; les seuils 24 000/30 000 mV de `APP/Views/Dashboard/BatteryCellView.swift:80-85` sont `[périmé ?]` face à 29 400 ou 29 200 mV (`FWDOC` § Protection) |
| C11 | Ne jamais afficher de donnée fictive hors d'un mode de démonstration annoncé en permanence à l'écran ; aucun mode de démonstration dans la version livrée. | `[proposé]` le journal actuel est fictif (5.8) |
| C12 | Présenter le SOH comme une estimation non validée, sans verdict (« à remplacer ») ni couleur d'alarme. | `[proposé]` même raison que B13 |

### 4.2 Commandes

| N° | Contrainte | Étiquette |
|----|-----------|-----------|
| C13 | N'envoyer que : 0x0030 (ON/OFF), 0x0031 actions 0 à 3 et la future mise en charge, 0x0038 du service Batterie (R_int), et, si la question 5 l'accepte, 0x0036 et 0x0038 du service Contrôle. Ne jamais écrire 0x0032, 0x0034, 0x0037. | `[décidé 2026-12-25]` liste des commandes permises ; WiFi, MQTT et seuils n'existent plus |
| C14 | Une seule commande à la fois ; la suivante n'est possible qu'après une issue ou un délai dépassé. | `[proposé]` 0x0033 ne porte que la dernière commande, sans numéro (5.4) |
| C15 | Ne retenir un résultat 0x0033 que si `last_cmd` et `battery_idx` correspondent à la commande envoyée (la mise en charge du parc fera exception : l'octet 1 y devient un nombre de voies, 5.1 G) ; ignorer celui lu à la connexion. | `[proposé]` la valeur de démarrage `00 FF 00` ressemble à un succès (`CTL:35`), et un autre téléphone peut écrire entre-temps |
| C16 | Une seconde au moins entre deux ON ; un OFF n'est jamais retardé par l'application. | `[défaut]` limite du firmware `LOGIC:325-333`, valeur 1000 ms `firmware-idf/components/bmu_ble/Kconfig` |
| C17 | Demander confirmation avant ON, OFF et chaque action groupée, en nommant la batterie et le BMU. | `[défaut]` `SPEC-APP` § Écrans 2 et `iosApp/CLAUDE.md` § Safety-critical rules ; à confirmer pour OFF (question 4) |
| C18 | Identifier service **et** caractéristique : les suffixes 0x0020 à 0x0026 et 0x0038 existent dans deux services. | `[défaut]` constaté, 5.1 ; écrire le nom du BMU dans le mauvais 0x0038 viserait la mesure R_int |
| C19 | Interdire la mise en charge du parc tant que son code d'action n'est pas fixé dans le firmware et couvert par une trame de référence. | `[proposé]` une action inconnue rend « invalide » aujourd'hui (`LOGIC:341-350`), mais un code deviné pourrait être attribué à autre chose |

### 4.3 Périmètre et plateforme

| N° | Contrainte | Étiquette |
|----|-----------|-----------|
| C20 | iOS 17 au minimum ; l'application Kotlin n'est pas touchée. | `[décidé 2026-12-25]` « iOS 17, Kotlin laissée » |
| C21 | Réécriture complète ; pas de PIN, de biométrie ni de gestion d'utilisateurs. | `[décidé 2026-12-25]` « Réécriture complète » ; fonctions non retenues |
| C22 | Pas de cloud, de WiFi, de MQTT ni de réglage de seuils ; aucune requête réseau. Retirer les permissions réseau local, localisation, Face ID et le droit `wifi-info`. | `[décidé 2026-12-25]` fonctions non retenues ; retrait des permissions : `[proposé]` plus aucun usage (`iosApp/project.yml`, `APP/KXKMBmu.entitlements`) |
| C23 | Un même décodeur de trames sert à l'application et aux tests ; les tests lisent des trames produites par le code du firmware. | `[décidé 2026-12-25]` « Build, tests et protocole testé » |
| C24 | Textes en français avec accents ; code et commentaires en anglais. | `[défaut]` règle de travail du propriétaire (`~/.claude/context/rules.md` § Règles) ; `iosApp/CLAUDE.md` dit « UI labels and comments in French » : `[périmé ?]` pour les commentaires |
| C25 | Utiliser les mêmes mots que l'écran du BMU (Connectée, Coupée, Erreur, Verrouillée, Reconnexion, Écartée, « Surcharge parc », « Voie passante hors commande »). | `[proposé]` la personne passe d'un écran à l'autre ; libellés dans `firmware-idf/components/bmu_display/include/bmu_ui_logic.h` |
| C26 | Lisible de nuit et en plein jour ; texte agrandi et VoiceOver pris en charge ; l'état jamais donné par la seule couleur. | `[proposé]` S8 ; le thème sombre forcé de `APP/App/ContentView.swift:55` est `[défaut]` |

---

## 5. Ce qui existe

### 5.1 Table GATT

UUID : `4B584B4D-XXXX-4B4D-424D-55424C450000`, `XXXX` = suffixe `[défaut]` (`firmware-idf/components/bmu_ble/include/bmu_ble_internal.h:26-37`). Entiers **petit-boutistes**, structures sans bourrage. Lecture `R`, écriture avec réponse `W`, notification déclarée `N` (inopérante, 5.2). `Auth` : l'écriture exige un lien chiffré, authentifié par code, clé de 16 octets. **Toutes les lectures sont ouvertes** (`FWDOC` § BLE).

`nb_ina` = 4 × nombre d'emplacements de carte, 32 au plus. L'indice est l'emplacement : carte `i / 4`, voie `i % 4` ; un emplacement vide existe quand même et rend des zéros (`firmware-idf/components/bmu_protection/include/bmu_protection.h`, commentaire « Association capteur ↔ voie »). À l'écran, batterie `i + 1`. `[défaut]`

#### Service Batterie, suffixe 0x0001

| Suffixe | Accès | Contenu | Source et étiquette |
|---------|-------|---------|---------------------|
| 0x0010 + i (i = 0 à 31) | R N | 18 octets, voir A | `[défaut]` `BAT:33-40`, `BAT:278-311`, `BAT:419-425` |
| 0x0038 | W Auth | 1 octet : `0x00`-`0x1F` = une batterie, `0xFF` = toutes. Déclenche R_int | `[défaut]` `BAT:331-365`, `BAT:429-438` |
| 0x0039 | R seul | `nb_ina` × 11 octets, **sans octet de comptage**, voir B | `[défaut]` `BAT:316-323`, `BAT:368-395`, `BAT:440-444` |
| 0x003A | R N | `nb_ina` × 7 octets, **sans octet de comptage**, voir C | `[défaut]` `BAT:106-112`, `BAT:152-172`, `BAT:448-452` |
| 0x003B | R N | 1 octet de comptage `n`, puis `n` × 2 octets, voir D | `[défaut]` `BAT:120-131`, `BAT:174-188`, `BAT:455-460` |

**A. Batterie (18 octets)** `[défaut]` `BAT:33-40`, `BAT:47-74`

| Décalage | Type | Champ | Unité et sens | Étiquette |
|---|---|---|---|---|
| 0 | int32 | `voltage_mv` | mV. **0 = pas de mesure** | `[défaut]` |
| 4 | int32 | `current_ma` | mA, positif = décharge (sens à vérifier au banc, `firmware-idf/components/bmu_protection/bmu_battery_manager.cpp:46-47`). Dernière valeur connue : peut être périmée si la tension vaut 0 | `[défaut]` |
| 8 | uint8 | `state` | 0 CONNECTED, 1 DISCONNECTED, 2 RECONNECTING, 3 ERROR, 4 LOCKED (`TYPES:44-50`). Autre valeur : « inconnu » | `[défaut]` |
| 9 | int32 | `ah_discharge_mah` | mAh depuis le démarrage du BMU | `[défaut]` |
| 13 | int32 | `ah_charge_mah` | mAh depuis le démarrage du BMU | `[défaut]` |
| 17 | uint8 | `nb_switch` | reconnexions comptées ; **0xFF = lecture impossible** | `[défaut]` |

Lire un indice ≥ `nb_ina` rend l'erreur ATT 0x01 (`BAT:90-92`). RECONNECTING est l'état posé à la fermeture : la sortie est commandée fermée (`PROT:571`). Verrouillage après 5 coupures ; compteur remis à zéro après 3600 s stables (`firmware-idf/components/bmu_config/Kconfig`). `[défaut]`

**B. Résistance interne (11 octets par batterie)** `[défaut]` `BAT:316-323`, `BAT:380-387`

| Décalage | Type | Champ | Étiquette |
|---|---|---|---|
| 0 | uint16 | R ohmique × 10 (0,1 mΩ) | `[défaut]` |
| 2 | uint16 | R totale × 10 (0,1 mΩ) | `[défaut]` |
| 4 | uint16 | tension en charge, mV | `[défaut]` |
| 6 | uint16 | tension à vide stabilisée, mV | `[défaut]` |
| 8 | int16 | courant en charge, mA | `[défaut]` |
| 10 | uint8 | valide : 1, sinon 0 | `[défaut]` |

Tout à zéro = jamais mesurée. `valide = 0` avec une tension en charge non nulle = mesure faite mais rejetée (courant sous 500 mA, par exemple). Aucune date ni indicateur « en cours ». Un refus avant mesure laisse l'ancien résultat en place (`firmware-idf/components/bmu_rint/bmu_rint.cpp:102-143`, `:265-270`, `:346-356`). `[défaut]`

**C. SOH (7 octets par batterie)** `[défaut]` `BAT:106-112`, `BAT:136-149`

| Décalage | Type | Champ | Étiquette |
|---|---|---|---|
| 0 | uint8 | SOH en %, 0 à 100, tronqué | `[défaut]` |
| 1 | uint16 | R ohmique × 10 | `[défaut]` |
| 3 | uint16 | R totale × 10 | `[défaut]` |
| 5 | uint8 | R_int valide (1/0) | `[défaut]` |
| 6 | uint8 | confiance : **100 = SOH disponible, 0 = non disponible** (pas une vraie confiance) | `[défaut]` |

Trame vérifiée par la suite du firmware (`firmware-idf/test/test_ble_soh/main/`, `test_healthy_battery_layout`) : SOH 0,925, R 15,25 et 18,5 mΩ, valide → `5C 98 00 B9 00 01 64`. `[défaut]`

**D. Ancien équilibreur, réutilisé pour l'alerte (2 octets par batterie)** `[défaut]` `BAT:117-131`

| Décalage | Type | Champ | Étiquette |
|---|---|---|---|
| 0 | uint8 | drapeaux : bits 0 et 1 toujours 0 (équilibreur retiré) ; **bit 2 (0x04) = voie passante hors commande** `[décidé 2026-12-25]` | voir la ligne |
| 1 | uint8 | toujours 100, à ignorer | `[défaut]` |

Alerte levée au-delà de 500 mA pendant 5 cycles de 200 ms, retombée sous 250 mA ; en dessous, une voie passante reste invisible : **l'absence d'alerte ne prouve pas l'absence du cavalier** (`FWDOC` § Protection ; `PROT:794-816`). Évolution en cours, non commitée : tant qu'une voie est dans cet état, aucune fermeture automatique et mesures R_int refusées ; l'application devra le dire à côté de l'alerte. `[défaut]`

#### Service Système, suffixe 0x0002 (lecture ouverte, aucune écriture)

| Suffixe | Accès | Contenu | Source et étiquette |
|---------|-------|---------|---------------------|
| 0x0020 | R | Version, texte ASCII sans zéro final (« 2.0.0 ») | `[défaut]` `SYS:97-101` ; `firmware-idf/sdkconfig.defaults` |
| 0x0021 | R N | uint32, mémoire libre, octets | `[défaut]` `SYS:102-106` |
| 0x0022 | R | uint32, secondes depuis le démarrage | `[défaut]` `SYS:107-111` |
| 0x0023 | R | **Neutre** : texte « disconnected ». À ignorer | `[défaut]` `SYS:112-117` |
| 0x0024 | R | 3 octets : `nb_ina`, `nb_tca`, `valide` (1 = chaque carte présente a son TCA9535 et ses 4 INA237) | `[défaut]` `SYS:30-34`, `SYS:118-126`, `PROT:138-152` |
| 0x0025 | R N | 15 octets, voir E | `[défaut]` `SYS:36-45`, `SYS:127-145` |
| 0x0026 | R | 1 octet de comptage `n` (4 au plus), puis `n` × 19 octets, voir F | `[défaut]` `SYS:62-68`, `SYS:146-162` |

**E. Solaire (15 octets)** `[défaut]` `SYS:36-45`

| Décalage | Type | Champ | Étiquette |
|---|---|---|---|
| 0 | int16 | tension batterie, mV | `[défaut]` |
| 2 | int16 | courant de charge, mA | `[défaut]` |
| 4 | uint16 | tension panneau, mV | `[défaut]` |
| 6 | uint16 | puissance panneau, W | `[défaut]` |
| 8 | uint8 | état : 0 arrêt, 2 défaut, 3 bulk, 4 absorption, 5 float, 7 égalisation, 245 démarrage, 252 externe ; autre : inconnu (`firmware-idf/components/bmu_vedirect/bmu_vedirect.cpp:106`) | `[défaut]` |
| 9 | uint8 | code d'erreur du chargeur, 0 = aucune | `[défaut]` |
| 10 | uint32 | production du jour, Wh (pas de 10 Wh) | `[défaut]` |
| 14 | uint8 | **valide** : 0 = aucune trame VE.Direct depuis 5 s, et tous les champs à 0 | `[défaut]` |

Limite : au-delà de 65,535 V de panneau ou de 32,767 A, la valeur ne tient pas dans le champ (`SYS:131-133`). `[défaut]`

**F. Appareils Victron vus en BLE (19 octets)** `[défaut]` `SYS:62-68`, `SYS:151-159`

| Décalage | Type | Champ | Étiquette |
|---|---|---|---|
| 0 | uint8 | type : 1 solaire, 2 batterie, 3 onduleur, 4 DC-DC | `[défaut]` |
| 1 | 6 octets | adresse, dans l'ordre reçu (octet de poids faible en premier) | `[défaut]` |
| 7 | uint8 | déchiffré (1/0) | `[défaut]` |
| 8 | 10 octets | données ; à zéro si non déchiffré | `[défaut]` |
| 18 | int8 | signal : **toujours 0, à ignorer** | `[défaut]` |

Données, uint16 sauf mention (`firmware-idf/components/bmu_ble_victron_scan/bmu_ble_victron_scan.cpp:58-88`) : solaire = état u8, erreur u8, production, W, courant int16 en 0,1 A, tension en 0,01 V ; batterie = Ah restants en 0,1, tension en 0,01 V, courant int16 en 0,1 A, charge en ‰, Ah consommés en 0,1 ; onduleur = tension en 0,01 V, courant en 0,1 A, état u8 ; DC-DC = entrée et sortie en 0,01 V, état u8. Conformité aux appareils Victron réels : non établie (`firmware-idf/test/CLAUDE.md` § Limits). Aucun appel n'enregistre de clé (`bmu_config_set_victron_device_key` n'a pas d'appelant) : en pratique `déchiffré` reste à 0 sauf clé déjà en mémoire. `[défaut]`

#### Service Contrôle, suffixe 0x0003

| Suffixe | Accès | Contenu | Source et étiquette |
|---------|-------|---------|---------------------|
| 0x0030 | W Auth | 2 octets exactement : indice, 0 = OFF / autre = ON | `[défaut]` `CTL:191-236`, `CTL:346-355` |
| 0x0031 | W Auth | 1 ou 2 octets : indice, action (absente = 0), voir G | `[défaut]` `CTL:238-268` |
| 0x0032 | W Auth | Seuils : **toujours refusé** (ATT 0x03) ; met 0x0033 à `02 FF 03` | `[défaut]` `CTL:270-275` ; abandon : `[décidé 2026-12-25]` |
| 0x0033 | R N | 3 octets, résultat de la dernière commande, voir 5.4 | `[défaut]` `CTL:29-35`, `CTL:134-140` |
| 0x0034 | W Auth | WiFi : **toujours refusé** (ATT 0x03) ; 0x0033 = `03 FF 03` | `[défaut]` `CTL:277-282` |
| 0x0035 | R N | **Neutre** : 50 octets à zéro | `[défaut]` `CTL:162-167` |
| 0x0036 | R, W Auth | Noms. Lecture : comptage `n`, puis `n` × 9 octets (8 caractères au plus, complétés par des zéros). Écriture : indice, puis 1 à 8 octets de texte (2 à 10 octets en tout) | `[défaut]` `CTL:143-153`, `CTL:284-310` |
| 0x0037 | R, W Auth | MQTT, **neutre** : 48 octets à zéro ; écriture refusée (ATT 0x03) ; 0x0033 = `05 FF 03` | `[défaut]` `CTL:157-161`, `CTL:277-282` |
| 0x0038 | R, W Auth | Nom du BMU. Lecture : 32 octets complétés par des zéros. Écriture : 1 à 32 octets, seulement `A-Z a-z 0-9 _ -` | `[défaut]` `CTL:170-180`, `CTL:312-332` ; `firmware-idf/components/bmu_config/bmu_config.cpp:194-213` |

Écrire 0x0036 ou 0x0038 rend toujours le résultat 0, même si le nom est rejeté ou non enregistré : relire pour vérifier `[défaut]` (`CTL:304-309`, `CTL:324-331`).

**G. Actions de 0x0031** `[défaut]` `LOGIC:341-350` ; permissions `[décidé 2026-12-25]`

| Trame | Effet | Résultat 0 | Résultat 2 | Résultat 3 | Étiquette |
|---|---|---|---|---|---|
| `[i]` ou `[i, 0]` | Compteur à zéro, lève LOCKED, réintègre une voie écartée | fait | voie en ERROR | cause encore présente ou délai dépassé | `[défaut]` |
| `[x, 1]` | Lève tous les LOCKED (ERROR non concernés) | plus aucun LOCKED | — | il en reste | `[défaut]` |
| `[i, 2]` | Déclare retirée la carte de la voie i | fait | — | la carte ou un de ses capteurs répond encore | `[défaut]` |
| `[x, 3]` | Réinitialise la mémoire des verrous | fait | — | mémoire déjà saine, ou écriture impossible | `[défaut]` |
| `[0xFF, ?]` mise en charge du parc | En cours d'ajout : code d'action **non établi** tant que l'ajout n'est pas commité (voir ci-dessous) | | | | `[défaut]` |

Mise en charge du parc, état de l'arbre de travail non commité lu pendant la rédaction, à reconfirmer au commit `[défaut]` (`CTL` et `LOGIC` modifiés, `FWDOC` § BLE modifié) : action **4** ; octet de voie ignoré ; même limite d'un ON par seconde ; dans 0x0033, `last_cmd` = 1 et l'octet 1 porte le **nombre de voies concernées**, pas un indice ; résultat 0 = acceptée (ne prouve pas que chaque voie est fermée : relire les états), 2 = surcharge parc, 3 = autre refus, dont aucune voie concernée, avec 0 voie.

Sources `[défaut]` : `PROT:1146-1163`, `:1216-1248`, `:1267-1290`. Indice hors plage (actions 0 et 2) ou action inconnue : résultat 1. `x` est ignoré mais recopié dans 0x0033 : envoyer `0xFF`, `[proposé]` pour le reconnaître.

#### Service SmartShunt émulé

`68C10001-B17F-4D3A-A290-34AD6499937C`, caractéristiques `68C100SS-…`, lecture ouverte, destiné à VictronConnect. L'application n'en a pas besoin, `[proposé]` : mêmes données ailleurs. Table donnée pour ne pas la confondre `[défaut]` (`VICG:59-222`) :

| SS | Type | Contenu | Étiquette |
|---|---|---|---|
| 11 | uint16 | tension moyenne des connectées, 0,01 V ; 0 si aucune | `[défaut]` |
| 12 | int16 | courant : **toujours 0** | `[défaut]` |
| 13 | uint16 | charge estimée sur la tension, 0 à 10000 | `[défaut]` |
| 14 | int32 | Ah déchargés du parc, 0,1 Ah | `[défaut]` |
| 15 | uint16 | toujours 0xFFFF | `[défaut]` |
| 16 | int16 | température ambiante, 0,01 K ; 0 = capteur absent | `[défaut]` |
| 17 | uint16 | bit 0 tension basse, 1 haute, 3 plus de 60 °C, 4 une voie en ERROR, 5 une voie LOCKED | `[défaut]` |
| 20, 21 | texte | « KXKM BMU », nom du BMU | `[défaut]` |

La température ambiante n'est publiée que là `[défaut]` (`VICG:133-143`).

### 5.2 Les notifications n'arrivent pas

- Les services Batterie, Système et Contrôle notifient avec `ble_gatts_notify_custom(0xFFFF, …)` : `[défaut]` `BAT:210`, `BAT:231`, `BAT:251`, `SYS:178`, `SYS:201`, `CTL:47`.
- Le commentaire `BAT:208-209` dit que la pile parcourt les abonnés : `[périmé ?]`. Dans NimBLE (source ESP-IDF 5.5, `ble_gattc.c` `ble_gatts_notify_custom` → `ble_att_tx` → `ble_hs_misc_conn_chan_find_reqd`), un lien introuvable rend « non connecté » et rien ne part. Même constat rapporté, non revérifié ici, par `iosApp/CLAUDE.md` § Known firmware issues. Source ESP-IDF 5.4, version du projet : non lue, absente de ce Mac.
- Conséquence : tout se lit par relecture. S'abonner reste sans danger et servira si le firmware est corrigé, `[proposé]`.
- Cadence `[proposé]` : batteries, 0x003B et topologie toutes les 2 s ; solaire et système toutes les 10 s ; 0x0033 toutes les 500 ms seulement pendant une commande. 2 s est la valeur actuelle (`BM:51`) ; durée réelle d'un tour à 16 batteries : non établie.
- Une lecture plus longue que la trame radio est découpée par iOS ; le firmware recalcule la valeur à chaque morceau, donc un tableau long peut mêler deux instants, `[défaut]` (rappels de lecture `BAT:152`, `BAT:368`).

### 5.3 Découverte, lien et appairage

| Fait | Source et étiquette |
|------|---------------------|
| Nom annoncé : `KXKM-BMU-` + nom choisi à la **compilation**. Le nom modifié (0x0038) n'y apparaît pas. Deux BMU compilés avec le nom par défaut sont indiscernables. | `[défaut]` `BLE:563-570` |
| Si une clé Victron est compilée, le nom annoncé devient `KXKM-B` (6 caractères). Clé vide par défaut : cas absent. | `[défaut]` `firmware-idf/components/bmu_ble_victron/bmu_ble_victron.cpp:218-235`, `:253-259` |
| Le service Batterie est dans la réponse au balayage : chercher par ce service, pas par le nom. | constat `[défaut]` `BLE:578-585` ; usage `[proposé]` |
| Trois liens au plus ; au troisième, le BMU cesse de s'annoncer : « introuvable » peut vouloir dire « occupé ». | `[défaut]` `BLE:551-555` ; `bmu_ble/Kconfig` |
| Trois appareils mémorisés (valeur par défaut de NimBLE) ; un quatrième est refusé tant que l'écran n'a pas « oublié tous les appareils ». | `[défaut]` `BLE:291-318` |
| Lien non appairé coupé après 30 s ; après 5 s si la fenêtre est fermée et qu'un appareil lié est connecté. | 30 s `[décidé 2026-12-25]` ; 5 s `[défaut]` `LOGIC:274-284` |
| Code à 6 chiffres, affiché sur le BMU, saisi dans la fenêtre système d'iOS ; valable 30 s. Trois échecs ferment la fenêtre. | code et fenêtre `[décidé 2026-12-25]` ; 30 s et trois échecs `[défaut]` `LOGIC:19-22` |
| Le BMU demande l'appairage à la **connexion** si la fenêtre est ouverte ou l'appareil connu. Si la fenêtre s'ouvre alors que le téléphone est déjà relié, rien ne se passe : il faut se reconnecter ou tenter une écriture protégée. | `[défaut]` `BLE:636-641` |
| Fenêtre fermée, une écriture protégée d'un inconnu fait couper le lien. | `[défaut]` `BLE:487-492` |
| Si le BMU a oublié le téléphone, il faut aussi oublier le BMU dans Réglages > Bluetooth. | `[proposé]` à dire à l'utilisateur ; comportement iOS non vérifié ici |

Savoir si le lien est authentifié : aucune lecture ne le dit. Sonde sans effet `[proposé]` : écrire `FF 00` dans 0x0030. Non authentifié : erreur ATT 0x05 ou 0x0F, qui lance l'appairage iOS ; authentifié : réponse normale et 0x0033 = `00 FF 01`, sans commande transmise à la protection (`CTL:202-207` ; ordre des contrôles vérifié dans NimBLE 5.5, `ble_att_svr_write`). 0xFF ne peut jamais désigner une voie : 32 au plus. La sonde écrase 0x0033, partagé entre téléphones, et fenêtre fermée elle fait couper un téléphone inconnu : ne l'envoyer qu'une fois, après une connexion dont on attend qu'elle soit authentifiée.

Parcours d'appairage `[proposé]` : 1. « Ouvrez la fenêtre d'appairage sur l'écran du BMU » (onglet Config, section SECURITE) ; 2. l'application se connecte, ou se reconnecte, à ce moment ; 3. iOS demande le code ; 4. l'application vérifie par la sonde et annonce le résultat.

### 5.4 Issue d'une commande

**0x0033** `[défaut]` `CTL:29-35` : octet 0 `last_cmd`, octet 1 `battery_idx` (0xFF si sans objet), octet 2 `result`. Valeur unique pour tous les téléphones.

`last_cmd` : 0 ON/OFF, 1 reset (0x0031), 2 seuils, 3 WiFi, 4 nom de batterie, 5 MQTT, 6 nom du BMU `[défaut]` (`CTL:199`, `:249`, `:273`, `:280`, `:307`, `:327`). La mesure R_int n'y écrit rien.

| `result` | ON | OFF | Texte `[proposé]` | Étiquette |
|---|---|---|---|---|
| 0 | fermée et confirmée | ouverture commandée et relue (ne prouve pas l'absence de courant : C2) | « Batterie 3 connectée » / contrôle C2 | `[défaut]` |
| 1 | indice inconnu | indice inconnu | « Batterie inconnue du BMU » | `[défaut]` |
| 2 | verrou : ERROR, LOCKED, surcharge parc, compteur dépassé ou voie écartée | — | selon l'état : ERROR → « à acquitter sur l'écran du BMU » ; LOCKED → proposer « Déverrouiller » ; sinon → « refusé par un verrou, voir l'écran du BMU » | `[défaut]` |
| 3 | conditions non remplies (tension, écart avec le bus, délai de 10 s, mesure absente, topologie, verrous perdus), ON trop rapproché, ou pas de réponse | échec ou pas de réponse ; **l'ordre OFF peut encore s'exécuter** | ON : « refusé, cause non transmise, voir l'écran du BMU » ; OFF : « coupure NON confirmée » | `[défaut]` |
| 4 | en attente : bus ouvert, la voie se fermera avec le groupe | sans objet | « en attente du groupe », jamais « connectée » | `[défaut]` |

Sources `[défaut]` : `CTL:209-235`, `PROT:463-491`, `PROT:1372-1430`, `PROT:1563-1568`.

Déroulé `[défaut]` : l'écriture ne répond qu'une fois le résultat connu, au plus environ 1 s (`CTL:39`, `CTL:218-220`) ; lire ensuite 0x0033. Sur 4, le résultat définitif remplace la valeur en une dizaine de secondes au plus (délai de reconnexion, `PROT:1697-1732`, relevé toutes les 500 ms, `CTL:56-87`). Délai d'abandon de l'application `[proposé]` : 3 s pour l'écriture, 15 s pour une attente, puis « sans réponse ».

Erreurs ATT rendues à l'écriture `[défaut]` : 0x03 refusée ; 0x05, 0x0C, 0x0F lien non authentifié ; 0x0D longueur invalide, ou indice R_int invalide ; 0x0E pour R_int : demandes à moins de 10 s d'écart ou mesure en cours (`BAT:349-361`).

**R_int** `[défaut]` : acceptée = mise en file, pas faite. Refus silencieux ensuite si moins de deux voies connectées, une voie en ERROR ou LOCKED, ou cible non connectée (`firmware-idf/components/bmu_rint/bmu_rint.cpp:102-143`). La voie s'ouvre pendant la mesure et se referme après au moins 10 s ; « toutes » enchaîne les voies. Relire 0x0039 ; sans changement après 30 s par voie, dire « pas de nouveau résultat », `[proposé]`.

### 5.5 Valeurs « non disponible »

| Donnée | Signe | Étiquette |
|---|---|---|
| Tension | `voltage_mv == 0` ; le courant est alors non disponible aussi | constat `[défaut]` `PROT:671-693`, `bmu_battery_manager.cpp:23-36` ; règle `[proposé]` |
| État | Tension 0 **et** état 1 sur une seule lecture peut être un raté de lecture interne (20 ms) : attendre une seconde lecture avant d'annoncer une coupure | constat `[défaut]` `PROT:1292-1319` ; règle `[proposé]` |
| Compteur de coupures | 0xFF | `[défaut]` `BAT:72` |
| SOH | confiance 0 | `[défaut]` `BAT:148` |
| R_int | `valide` 0 | `[défaut]` `BAT:386` |
| Solaire | `valide` 0 | `[défaut]` `SYS:140-141` |
| Emplacement sans batterie | Tension 0 ; ne se distingue pas d'un capteur muet | constat `[défaut]` `PROT:671-680` ; texte « pas de mesure » `[proposé]` |

### 5.6 Trames de référence

- `test_ble_soh` compile déjà le vrai `bmu_ble_battery_svc.cpp` et lit une caractéristique par son rappel : même méthode utilisable pour tout le service Batterie `[défaut]` (`firmware-idf/test/test_ble_soh/main/`, `firmware-idf/test/stubs_io/`).
- Les services Système et Contrôle n'ont aucun test hôte `[défaut]` (`firmware-idf/test/CLAUDE.md` § Limits, « Not covered »). Il faut un petit programme hôte qui les compile avec les mêmes bouchons et écrit les trames en fichier, `[proposé]`. `firmware-idf/test/` est en cours de modification par un autre agent : à coordonner.
- Recopier les structures à la main dans les tests iOS ne remplit pas le critère décidé, `[décidé 2026-12-25]` « trames de référence produites par le code du firmware ».

### 5.7 Ce que l'écran du BMU sait et que le BLE ne publie pas

Présent dans le snapshot ou le contexte de protection, absent des trois services `[défaut]` (`TYPES:101-126`, `bmu_ui_logic.h`) :

| Information | Conséquence pour l'application | Étiquette |
|---|---|---|
| Surcharge parc (`fleet_overload`) | Toutes les voies à 1 sans explication ; seul indice : un ON rend 2 | `[défaut]` `TYPES:106` |
| Verrous perdus (`store_ok` faux) | L'action 3 est permise mais l'application ne sait pas quand la proposer | `[défaut]` `TYPES:108` |
| Carte perdue à confirmer | Même chose pour l'action 2 | `[défaut]` `firmware-idf/components/bmu_display/bmu_ui_security.cpp`, `read_fleet` |
| Ouverture non confirmée (`off_unconfirmed`) | État 1 trompeur (C2, C3) | `[défaut]` `TYPES:118` |
| Voie écartée (`close_blocked`) | État 1 ; indice : ON rend 2 | `[défaut]` `TYPES:119` |
| Cause de la dernière coupure (`cut_cause`) | « Coupée » sans cause | `[défaut]` `TYPES:120` |
| Arrêt opérateur, attente du seuil de retour | Impossible de dire « reviendra seule » (B2) | `[défaut]` `bmu_protection.h`, `operator_off`, `return_required` |
| Chimie et seuils (`chemistry`) | Pas de couleur de tension (C10) | `[défaut]` `TYPES:109` |
| État de la fenêtre d'appairage | L'application ne sait pas si elle est ouverte | `[défaut]` `firmware-idf/components/bmu_ble/include/bmu_ble.h:50-60` |

### 5.8 Ce que l'application actuelle fait réellement

| Fonction | Constat | Étiquette |
|---|---|---|
| Balayage et choix du BMU | Balaie sans filtre, garde les noms commençant par `KXKM-BMU` (`BM:121-130`, `BM:280-302`) | `[défaut]` |
| Relecture | Toutes les 2 s, 16 premières batteries et service Système seulement (`BM:260-268`, `BM:392`) | `[défaut]` |
| Résultat d'une commande | 0x0033 lu une seule fois, à la connexion : `00 FF 00` devient « OK », affiché dans le détail **avant toute commande** (`BM:412-414`, `BM:642-644`, `APP/ViewModels/BatteryDetailViewModel.swift:23-29`) ; ensuite jamais mis à jour ; les erreurs d'écriture ne sont pas reçues (pas de `didWriteValueFor`) | `[défaut]` contraire à C1 |
| Commande en attente (résultat 4) | Serait affichée comme erreur « code=4 » (`BM:644`) | `[défaut]` |
| R_int, SOH, 0x003B | Jamais lus ni demandés : la boucle saute les caractéristiques Batterie hors 0 à 15 (`BM:391-401`). Le décodeur attend un octet de comptage absent du firmware (`BM:465-491` contre `BAT:162-169`, `BAT:378-392`) | `[défaut]` |
| Voie passante hors commande | Bit 2 ignoré (`BM:500`) | `[défaut]` |
| Déclenchement R_int, déverrouillage groupé, carte retirée, réinitialisation | Absents ; seul le reset d'une voie existe (`BM:163-170`) | `[défaut]` |
| Solaire | Décodage conforme (`BM:599-617`), mais `isValid` n'est pas consulté : zéros affichés sans chargeur (`APP/Views/Solar/SolarView.swift:11`) | `[défaut]` |
| Historique de tension 24 h | Jamais alimenté : « Pas d'historique disponible » (`APP/ViewModels/BatteryDetailViewModel.swift:6`, `APP/Views/Detail/VoltageChartView.swift:7-10`) | `[défaut]` |
| Journal d'audit | **Deux événements inventés à chaque ouverture** et « 2 en attente de sync » ; aucune commande enregistrée (`APP/Stubs/SharedStubs.swift:171-188`), alors que la confirmation affirme « cette action est enregistrée dans l'audit » (`APP/Views/Detail/BatteryDetailView.swift:104`) | `[défaut]` |
| Seuils, WiFi, MQTT | Écrans présents, écritures refusées par le firmware, et « Envoyé via BLE » affiché quand même (`APP/ViewModels/ConfigViewModel.swift:97-117`) | `[défaut]` |
| Tests | Aucune cible de test (`iosApp/project.yml`) | `[défaut]` |

### 5.9 Anciens documents contredits par le code

| Affirmation | Code | Étiquette |
|---|---|---|
| `iosApp/CLAUDE.md` : données réelles seulement, « no mock fallback » | Journal inventé, `APP/Stubs/SharedStubs.swift:171-188` | `[périmé ?]` |
| `README.md` § iOS Companion App : journal SQLDelight, mode hors ligne, SOH et R_int, réglage des protections | Aucun des quatre dans `iosApp/` ou refusé par le firmware (5.8) | `[périmé ?]` |
| `SPEC-COH` § 3 : SOH en uint16 de 0 à 10000 | uint8 de 0 à 100, `BAT:107` | `[périmé ?]` |
| `SPEC-COH` § 2 : tension à vide rapide au décalage 6, mesure d'environ 1 s, relecture après 2 s | Tension stabilisée `BAT:384` ; plus de 10 s `bmu_rint.h:53` | `[périmé ?]` |
| `SPEC-COH` § GATT Map : 0x0039 et 0x0024 en notification ; 0x0031 sur 1 octet ; 0x0032, 0x0034, 0x0037 actifs | `BAT:443` ; `SYS:269` ; `CTL:242` ; `CTL:270-282` | `[périmé ?]` |
| `SPEC-APP` § Interface BLE et commentaires `BAT:5`, `BAT:32` : 15 octets par batterie ; solaire 12 octets | 18 octets `BAT:33-40` ; 15 octets `SYS:36-45` | `[périmé ?]` |
| `SPEC-APP` : canaux WiFi et cloud, rôles, PIN, seuils | Écartés par la décision du 2026-12-25 | `[périmé ?]` |
| Commentaire `SYS:33` : valide si `nb_tca × 4 == nb_ina` | Règle par carte, `PROT:138-152` | `[périmé ?]` |

---

## 6. Contrôles d'acceptation

### 6.1 Sans carte

| N° | Couvre | Contrôle | Échec si |
|----|--------|----------|----------|
| T1 | C20, C23 | `xcodebuild` compile pour un simulateur, cible iOS 17, et les tests passent (code de sortie 0) | Erreur, ou zéro test exécuté |
| T2 | B1, B8, B10 à B13, B17 | Chaque caractéristique lue par l'application est décodée depuis une trame produite par le code du firmware, et chaque champ est comparé à la valeur d'origine | Une caractéristique sans trame, ou trame écrite à la main |
| T3 | C23 | Une trame volontairement altérée (un octet de comptage ajouté devant 0x003A) fait échouer le test | Le test passe quand même |
| T4 | C7 | Tension 0, compteur 0xFF, confiance 0, `valide` 0 donnent « non disponible » | Un « 0 V », « 0 % » ou « 0 W » |
| T5 | C7 | Trame vide, trop courte, longueur non multiple, état 5 : aucune valeur inventée, aucun arrêt brutal | Plantage ou valeur par défaut |
| T6 | B4, C1, C6, C15 | Avec un BMU simulé : issues 0, 1, 2, 3, 4, puis silence ; et un 0x0033 étranger (autre voie) | « Coupée » ou « connectée » sans preuve |
| T7 | C2, C3, B8 | État 1 avec 800 mA, bit 2 à 0 puis à 1 ; OFF rendant 0 puis courant persistant | « Coupée » affiché |
| T8 | C4, C13 | Aucun chemin n'écrit 0x0032, 0x0034, 0x0037 ni une action hors liste ; en état ERROR, pas de bouton d'acquittement | Une écriture interdite possible |
| T9 | C18 | 0x0020 à 0x0026 et 0x0038 lus dans les deux services : chacun va au bon endroit | Mélange |
| T10 | B14, C11 | Journal vide au premier lancement ; une commande simulée y ajoute une ligne avec l'heure du téléphone, le BMU, la batterie et l'issue ; elle survit à un redémarrage | Ligne fictive, ou « OK » pour une commande sans réponse |

### 6.2 Avec un BMU, par une seule personne

| N° | Besoin | Faire | Voir | Échec si |
|----|--------|-------|------|----------|
| A1 | B1 | Ouvrir le tableau de bord à côté de l'écran du BMU | Mêmes états ; tensions à l'arrondi près, en 5 s | Une batterie manque ou diffère encore après 10 s |
| A2 | B2 | Regarder une batterie ERROR, une LOCKED, une coupée | ERROR renvoie à l'écran ; LOCKED propose « Déverrouiller » ; coupée dit ce qui est inconnu | L'application affirme un retour automatique qu'elle ne peut pas connaître |
| A3 | B3 | Mettre OFF puis ON une batterie, le parc en service | LED et écran du BMU suivent ; l'application n'annonce l'état qu'après lecture. 1 min | L'application change avant le BMU |
| A4 | B4 | Demander ON sur une batterie trop éloignée du bus en tension (plus de 0,5 V) | « Refusé », état inchangé | « Connectée » ou « OK » |
| A5 | B4 | Couper le Bluetooth du téléphone juste après avoir confirmé un OFF | « Sans réponse, vérifier à l'écran du BMU » en 15 s au plus | « Coupée » |
| A6 | B5 | Sur un parc avec une voie LOCKED, « Déverrouiller », puis « Tout déverrouiller » | LOCKED disparaît sur les deux écrans ; un ERROR reste | Un ERROR est levé, ou succès annoncé alors qu'il en reste |
| A7 | B6 | Au banc, sans batterie : retirer une carte, puis « Confirmer la carte retirée » ; et tenter la réinitialisation des verrous quand rien n'est perdu | Le bandeau du BMU disparaît ; la réinitialisation inutile est dite « sans objet ou refusée ». 3 min | Succès annoncé à tort |
| A8 | B7 | Chargeur branché, au moins deux batteries coupées pour sous-tension et revenues entre la coupure basse et le seuil de retour : « Mise en charge du parc » | Le nombre de voies concernées, puis leurs états lus : les voies compatibles passent « Connectée », les autres restent dites coupées. À revoir quand la commande sera commitée ; durée non établie | « Parc en charge » annoncé sans relire les états, ou bouton présent alors que le firmware ne connaît pas l'action |
| A9 | B8 | Poser le cavalier J3 sur une carte, batteries égalisées, voies OFF, plus de 0,5 A par voie | Alerte nommant les voies en 5 s, tout en haut de l'écran. Ne pas retirer J3 en charge | « Coupée » sans alerte |
| A10 | B9 | Téléphone jamais appairé : suivre le guide | Appairé et vérifié en moins de 60 s après l'ouverture de la fenêtre | L'utilisateur doit deviner un geste |
| A11 | B9 | Même essai, fenêtre fermée | L'application dit d'ouvrir la fenêtre | Message technique ou reconnexions en boucle |
| A12 | B10 | Débrancher le chargeur VE.Direct | « Chargeur non détecté » en 20 s ; rebranché, les valeurs reviennent | « 0 W » présenté comme une mesure |
| A13 | B11 | Redémarrer le BMU | Durée de marche repartie de zéro après reconnexion. 1 min | Ancienne valeur conservée |
| A14 | B12 | Au moins deux batteries connectées, plus de 0,5 A : « Mesurer » | « Mesure en cours », puis résultat identique à l'écran. 1 min | Ancien résultat présenté comme nouveau |
| A15 | B13 | Batterie au repos | SOH « non disponible », comme `---%` sur l'écran | « 0 % » |
| A16 | B14 | Après A3 à A5, ouvrir le journal hors de portée du BMU | Une ligne par commande, avec sa vraie issue | Ligne absente ou issue fausse |
| A17 | B15 | Deux BMU allumés | Les deux listés et distinguables ; le nom du BMU relié visible sur chaque écran de commande | Deux lignes identiques sans moyen de choisir |
| A18 | B16 | S'éloigner jusqu'à perdre le lien | Valeurs grisées en 10 s, état « non relié » | Valeurs inchangées sans signe |
| A19 | B17 | Comparer les noms avec l'écran du BMU | Noms identiques | Seulement « Batterie 3 » alors qu'un nom existe |

---

## 7. Points ouverts

### 7.1 Questions pour le propriétaire, les plus bloquantes d'abord

1. **Faut-il ajouter au firmware une caractéristique « état du parc » en lecture, avec ce que l'écran affiche et que le BLE ne publie pas** (surcharge parc, verrous perdus, carte perdue, ouverture non confirmée, cause de coupure, arrêt opérateur, chimie), et y corriger l'envoi des notifications ? Bloque : B2, B6, une preuve directe de coupure (C2), les couleurs de tension. Recommandé : oui. Sinon l'application renvoie à l'écran du BMU pour ces cas.
2. **L'application doit-elle exiger l'appairage dès l'entrée ?** Un téléphone non appairé peut lire, mais il est coupé après 30 s. Bloque : le premier écran et la navigation. Recommandé : appairage exigé, pas de mode consultation.
3. **Que contient le journal d'audit ?** (a) les seules commandes de ce téléphone et leur issue ; (b) en plus, les changements d'état et alertes vus pendant la connexion. Le BMU n'a ni journal lisible en BLE ni horloge : ce qui se passe hors connexion est perdu. Durée de conservation, effacement et export à fixer. Bloque : B14, le stockage. Recommandé : (b), avec export.
4. **Un OFF demande-t-il une confirmation ?** L'ancienne règle confirme tout ; une confirmation retarde une coupure voulue, son absence permet une coupure par erreur. Bloque : l'écran de commande. Recommandé : confirmation pour ON et les actions groupées, geste volontaire (appui long) pour OFF.
5. **Garde-t-on la modification des noms de batteries et du nom du BMU depuis le téléphone ?** Le firmware l'accepte, mais elle ne figure pas dans les trois fonctions gardées ; le nouveau nom du BMU ne change pas le nom annoncé en Bluetooth. Bloque : la présence d'un écran de réglage. Recommandé : noms de batteries oui, nom du BMU non.
6. **Qui utilise l'application, et dans quelles conditions ?** Seulement vous, ou aussi des techniciens KXKM (trois téléphones appairés au plus) ? Une main, gants, distance, temps disponible ? Les situations S11 et S12 sont-elles réelles ? Bloque : taille des commandes, vocabulaire, densité de l'écran.
7. **Quel est l'ordre de priorité des besoins B1 à B17 ?** Bloque : l'ordre de livraison et ce qui est visible sans défiler.
8. **Faut-il être averti quand l'application n'est pas à l'écran ?** Rien n'est prévu ; l'ancienne spec l'excluait de la V1. Bloque : l'architecture Bluetooth (arrière-plan). Recommandé : non pour cette version, et le dire à l'écran.
9. **Garde-t-on la liste des appareils Victron vus en Bluetooth ?** Sans moyen d'enregistrer leurs clés, elle ne montre que des adresses illisibles. Bloque : le contenu de l'écran Système. Recommandé : la retirer, garder le solaire VE.Direct.
10. **Veut-on une courbe de tension ?** Celle de l'application actuelle est toujours vide ; le BMU ne transmet pas d'historique. Seule une courbe depuis la connexion est possible. Bloque : l'écran de détail. Recommandé : non pour cette version.

### 7.2 Conflits entre sources

- « Confirmation toujours » (`iosApp/CLAUDE.md`, `[défaut]`) contre rapidité d'une coupure : question 4.
- Actions 2 et 3 permises par BLE, mais conditions invisibles en BLE : question 1. En attendant, `[proposé]` les ranger dans l'écran Système avec la consigne « seulement si l'écran du BMU l'affiche ».
- `SPEC-APP` prévoit canaux, rôles et cloud ; la décision du 2026-12-25 l'emporte.

### 7.3 Hypothèses de ce cadrage

- Le protocole de `ff6d057` ne change pas, hors ajout de la mise en charge du parc, à relire dans le firmware commité avant d'écrire la commande.
- `CONFIG_BMU_RINT_ENABLED` et `CONFIG_BMU_BLE_SOH_ENABLED` restent actifs (valeurs par défaut) ; sinon 0x0038 à 0x003B du service Batterie sont absents : l'application doit tolérer leur absence.
- L'application lit jusqu'à 32 voies, comme le firmware, bien que le besoin soit de 16.
- L'heure du journal est celle du téléphone.
- Seuls des simulateurs iOS 27.2 sont installés sur ce Mac : T1 prouve la compilation pour iOS 17, pas l'exécution sous iOS 17.
- Les textes, délais et cadences marqués `[proposé]` sont à ajuster à l'essai sur carte.
- L'essai sur iPhone et sur carte (6.2) est fait par le propriétaire et ne conditionne pas la fin du développement.
- Compatibilité avec un firmware d'avant la refonte : non demandée ; `[proposé]` avertir si la version lue est inférieure à 2.0.0.
