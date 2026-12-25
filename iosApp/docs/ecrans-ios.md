# Écrans de l'application iPhone du BMU

Date : 2026-12-25. Entrées : `cadrage-ios.md` (B1 à B17, C1 à C26, S1 à S12), décisions du propriétaire du 2026-12-25, firmware lu au commit `7d3e769` (`bmu_ui_logic.h`, `bmu_types.h`, `bmu_protection.cpp`, `bmu_ble_control_svc.cpp`, `bmu_ui_security.cpp`). Aucun code dans ce document.

Conventions :
- **[H page]** : règle des Human Interface Guidelines, relevée dans `~/.claude/skills/ios-ux/references/rules.md` (2026-12-13). **[W n]** : critère WCAG 2.2, même source. **[reco]** : recommandation de conception, pas une règle Apple.
- **[à venir]** : dépend de la caractéristique « état du parc », en cours d'ajout au firmware. Son format n'est pas établi ici.
- « Batterie 3 » = emplacement d'indice 2. Une carte porte 4 voies ; le BMU publie toujours 4 emplacements par carte, même vides.
- Les noms de symboles SF Symbols cités sont à vérifier dans l'application SF Symbols. Les dimensions sont des calculs, à vérifier sur appareil.

Le cadrage date de `ff6d057`. Trois de ses points ont changé : la mise en charge du parc est commitée (0x0031, **action 4**) ; les états de la partie 5.7 seront publiés ; les notifications seront corrigées. La relecture périodique reste la source de l'affichage.

---

## 1. Principes

1. **L'état d'abord, la valeur ensuite.** Un mot et une forme par batterie ; les volts et les ampères viennent après.
2. **Le normal est discret, l'anormal ressort.** Une batterie connectée n'a pas de fond coloré ; seules celles à voir en ont un.
3. **La grille reproduit le matériel** : une rangée = une carte de 4 voies. Aucun tri : une batterie garde sa place.
4. **Le BMU seul fait foi.** L'application n'affiche jamais l'état demandé, seulement l'état relu.
5. **Une commande a une issue dite en toutes lettres** : exécutée, en attente, refusée, sans réponse, lien perdu.
6. **Tout est confirmé**, OFF compris, avec le nom de la batterie et celui du BMU.
7. **Chaque anomalie dit qui agit** : « revient seule », « depuis ce téléphone » ou « sur l'écran du BMU ».
8. **L'écran du BMU est le moyen sûr de couper.** L'application le rappelle à chaque coupure et à chaque perte de lien.
9. **Une main, debout** : la commande d'une batterie est au milieu de l'écran, en pleine largeur.
10. **Ne pas savoir se dit** : « pas de mesure », « non disponible », « cause non transmise », jamais 0 ni « OK ».

Style : police système et styles de texte standard, chiffres à chasse fixe, couleurs système sémantiques. C'est voulu : Dynamic Type, plein soleil et VoiceOver passent avant une identité graphique. Ce qui distingue l'application est la grille « une rangée = une carte ».

---

## 2. Navigation

### 2.1 Carte

```
LANCEMENT
 ├─ aucun BMU appairé ─► E1 Bluetooth ─► E2 Choisir un BMU ─► E3 Appairage ─┐
 └─ BMU déjà appairé ───────────────────────────────────────────────────────┤
                                                                            ▼
 BARRE D'ONGLETS (4)
 ├─ Parc      E4 ──► E6 Batterie ──► [feuille] E7 Renommer
 │             └──► [feuille] E5 Alertes et actions du parc
 ├─ Solaire   E8
 ├─ Système   E9 ──► E10 Appareils Victron
 │             └──► E12 Application (oublier le BMU, à propos)
 └─ Journal   E11 ──► [feuille système] partage du fichier

 Depuis tous les onglets : ligne de liaison ─► [feuille] E2 (changer de BMU)
                           alerte du parc   ─► [feuille] E5
```

| À un geste | À deux gestes | Plus loin |
|---|---|---|
| Parc, Solaire, Système, Journal ; alertes et actions ; choix du BMU ; détail d'une batterie depuis Parc | Couper ou connecter (demande) ; Victron ; Application ; export | Confirmation d'une commande ; renommer |

**Quatre onglets**, un mot chacun, chacun répondant à une question : « Tout va bien ? », « Le solaire charge ? », « Le boîtier va bien ? », « Que s'est-il passé ? ». Un onglet est une section, jamais une action [H tab-bars]. Solaire reste visible sans chargeur et explique son vide : un onglet n'est ni masqué ni désactivé [H tab-bars]. Les réglages tiennent en peu de lignes : ils sont dans Système, sans cinquième onglet.

**Une seule feuille à la fois** [H sheets] : E5 ouvre une batterie en se fermant d'abord, puis l'onglet Parc affiche E6.

**Entrées hors de l'application** : aucune (ni notification, ni widget, ni raccourci). Aucune alerte en arrière-plan n'est prévue, et une commande de batterie ne doit pas partir d'un écran sans état relu [reco].

### 2.2 Ligne de liaison, commune aux quatre onglets

Sous le titre, toujours visible, hauteur d'au moins 44 pt, touchable (ouvre E2) :

| Situation | Texte |
|---|---|
| À jour | `gocab · relié · lu il y a 1 s` |
| 3 relectures manquées | `gocab · données anciennes · 14:32:07` |
| Lien perdu | `gocab · non relié · dernière lecture 14:32:07` |
| Reconnexion | `gocab · reconnexion…` |
| Bluetooth coupé | `Bluetooth coupé sur ce téléphone` |

Sur Solaire, Système et Journal, une seconde ligne apparaît s'il y a une alerte de parc : `2 alertes du parc ›` (ouvre E5). Dans E4 le bandeau complet la remplace.

Lien perdu, le texte sous la ligne : « **Pour couper une batterie, utilisez l'écran du BMU.** Les valeurs affichées sont passées. »

### 2.3 Premier lancement

1. **E1** : pourquoi le Bluetooth ; un bouton « Continuer » ; iOS demande l'autorisation.
2. **E2** : liste des BMU à portée. Choisir un BMU **ne connecte pas** encore : le BMU ne demande l'appairage qu'à la connexion, et seulement fenêtre ouverte (`bmu_ble.cpp`, cadrage 5.3).
3. **E3, étape 1** : ouvrir la fenêtre sur le BMU (Config > SECURITE > « Appairer un appareil »).
4. **E3, étape 2** : « La fenêtre est ouverte » lance la connexion ; iOS ouvre sa propre fenêtre de saisie ; le code est sur l'écran du BMU.
5. **E3, étape 3** : l'application vérifie l'appairage (sonde sans effet, cadrage 5.3), puis ouvre Parc.

Le journal reste lisible sans BMU : E2 a un bouton « Journal » dès qu'il contient au moins une ligne (S11).

### 2.4 Lancements suivants

L'application ouvre directement Parc et se reconnecte au dernier BMU utilisé. Tant que rien n'est lu, la grille est vide et le dit : **aucune valeur d'une session précédente n'est affichée**. Si le BMU n'est pas trouvé en 15 s [reco] : causes et boutons de E2.

### 2.5 Échecs d'appairage

**L'application ne sait pas distinguer ces cas de façon sûre** : ni la fenêtre, ni le nombre d'échecs, ni la table des appareils ne sont publiés, et iOS rend des erreurs générales. L'écran du BMU, lui, le dit. E3 demande donc « Que voit-on sur l'écran du BMU ? » et donne le geste qui correspond.

| Cas | Ce que montre le BMU | Ce que dit l'application | Suite |
|---|---|---|---|
| Fenêtre fermée | `Appareils appaires : N`, pas de code | « La fenêtre d'appairage est fermée. Elle dure 60 secondes. Rouvrez-la sur le BMU. » | Étape 1 |
| Code faux ou expiré | `Appairage ouvert : 32 s (echecs 1/3)` | « Le code n'a pas été accepté. Un code dure 30 secondes. Un nouveau code va s'afficher. » | « Réessayer » |
| Trois échecs | `Appairage ferme : 3 echecs de code` | « Après trois codes faux, le BMU ferme l'appairage. Rouvrez la fenêtre sur le BMU. » | Étape 1 |
| Table pleine | `Appareils appaires : 3` | « Trois téléphones sont déjà enregistrés, c'est le maximum. Sur le BMU, « Oublier tous les appareils » libère la place, **mais les trois téléphones devront être appairés à nouveau.** » | Étape 1 |
| Autre téléphone en cours | `Autre demande d'appairage refusee` | « Un autre téléphone s'appaire en ce moment. Attendez qu'il ait fini. » | « Réessayer » |
| BMU qui a oublié ce téléphone | Rien de particulier | « Ce BMU ne reconnaît plus ce téléphone. Dans Réglages > Bluetooth, touchez le BMU puis « Oublier cet appareil », puis recommencez l'appairage. » | Étape 1 |
| Bluetooth coupé | Sans objet | « Le Bluetooth est coupé. Activez-le dans le centre de contrôle ou dans Réglages. » | Reprise automatique |
| Autorisation refusée | Sans objet | « L'application n'a pas le droit d'utiliser le Bluetooth. » | « Ouvrir Réglages » (page de l'application) |
| BMU introuvable | Sans objet | « Aucun BMU trouvé. Il est éteint, trop loin, ou déjà relié à trois téléphones : il ne s'annonce plus. » | « Chercher à nouveau » |

Le cas « BMU qui a oublié ce téléphone » est proposé en premier quand le BMU était déjà connu de l'application et que l'échec porte sur le chiffrement. Le code d'erreur iOS exact est à vérifier par le développeur.

---

## 3. Écrans

Les réponses communes du tableau d'accès sont en partie 8.1, sous les noms **K1 à K10** ; chaque écran ne donne que ce qui lui est propre. États communs « données anciennes » et « lien perdu » : partie 2.2, plus valeurs grisées et commandes désactivées avec la raison écrite.

### E1. Bluetooth

**But** : obtenir l'autorisation en disant pourquoi. **Situation** : S4. **Besoins** : B9.

```
┌──────────────────────────────┐
│                              │
│        (symbole ondes)       │
│   Relier ce téléphone        │
│   au BMU                     │
│                              │
│  L'application parle au BMU  │
│  en Bluetooth, sans internet.│
│                              │
│  Elle ne surveille pas le    │
│  parc quand elle est fermée  │
│  ou en arrière-plan.         │
│                              │
│ ┌──────────────────────────┐ │
│ │        Continuer         │ │
│ └──────────────────────────┘ │
└──────────────────────────────┘
```

**Composants** : pile verticale défilante, bouton proéminent. Un seul bouton, jamais intitulé « Autoriser » [H privacy].
**États** : contenu ; autorisation refusée ; Bluetooth coupé (textes en 2.5). Chargement, vide, données anciennes, lien perdu : impossibles, rien n'est encore relié.

| Accès | Réponse |
|---|---|
| AX5 | K1 ; le bouton suit le texte |
| 44 pt | K2 |
| Geste | Aucun |
| VoiceOver | Titre, deux phrases, bouton ; symbole masqué |
| Contraste | K5 |
| Mouvement | Aucune animation |
| Une main | « Continuer » en bas |
| Clavier | Sans objet : aucune saisie |
| Retour d'arrière-plan | L'autorisation est relue |
| Lien profond | K10 |

### E2. Choisir un BMU

**But** : trouver le bon boîtier. **Situations** : S4, S9. **Besoins** : B15, B9. Plein écran au premier lancement, feuille ensuite.

```
┌──────────────────────────────┐
│ Fermer   Choisir un BMU      │
│                              │
│ DÉJÀ APPAIRÉS                │
│ ┌──────────────────────────┐ │
│ │ ✓ gocab                  │ │
│ │   Relié                  │ │
│ ├──────────────────────────┤ │
│ │   tender                 │ │
│ │   Hors de portée         │ │
│ └──────────────────────────┘ │
│ À PORTÉE                (◌)  │
│ ┌──────────────────────────┐ │
│ │   k-led1       le + proche│ │
│ │   Signal fort · à appairer│ │
│ ├──────────────────────────┤ │
│ │   k-led2                 │ │
│ │   Signal faible · à appairer│
│ └──────────────────────────┘ │
│ Un BMU absent ? Il est éteint│
│ ou relié à trois téléphones. │
│ [Chercher à nouveau][Journal]│
└──────────────────────────────┘
```

**Contenu** : appairés d'abord, puis à portée, par signal décroissant à l'ouverture. **L'ordre ne bouge plus ensuite** : une ligne qui se déplace fait choisir le mauvais parc [reco]. Nom = nom annoncé, sans `KXKM-BMU-`. Signal en mots (fort, moyen, faible), sans dBm.
**Deux BMU de même nom** : « Même nom que le précédent » et un repère court propre à ce téléphone (`A3F2`). La certitude vient de l'appairage : le code s'affiche sur l'écran du BMU visé. Le guide le dit : « Vérifiez que le code apparaît sur le BMU voulu. »
**Changer de BMU** : confirmation « Quitter gocab pour tender ? ». Impossible pendant une commande.
**Composants** : liste à sections, indicateur d'activité, boutons.

| État | Affichage |
|---|---|
| Chargement | « Recherche des BMU… », liste remplie au fil de l'eau |
| Vide (15 s) | « Aucun BMU trouvé » et causes (2.5) |
| Données anciennes | Un BMU non vu depuis 10 s passe « Hors de portée », sans disparaître |
| Lien perdu | Le BMU relié passe « Non relié » |
| Erreur | Bluetooth coupé ou refusé (2.5) |

| Accès | Réponse |
|---|---|
| AX5 | K1 ; nom, signal et état empilés |
| 44 pt | K2 ; lignes d'au moins 60 pt |
| Geste | Glisser pour fermer : bouton « Fermer » |
| VoiceOver | « k-led1, signal fort, le plus proche, à appairer, bouton » |
| Contraste | Signal en mots, coche plus « Relié » |
| Mouvement | Indicateur système seulement |
| Une main | « Chercher à nouveau » en bas |
| Clavier | Sans objet |
| Retour d'arrière-plan | La recherche repart, les signaux sont effacés |
| Lien profond | K10 |

### E3. Appairage guidé

**But** : réussir dans la fenêtre de 60 s. **Situation** : S4. **Besoins** : B9.

```
┌──────────────────────────────┐
│ ‹ Retour   Appairer k-led1   │
│ Étape 1 sur 3                │
│                              │
│ Sur l'écran du BMU :         │
│  1  Onglet « Config »        │
│  2  Section « SECURITE »     │
│  3  « Appairer un appareil » │
│     puis confirmer           │
│                              │
│ Le BMU affiche               │
│ « Appairage ouvert : 60 s ». │
│                              │
│ ┌──────────────────────────┐ │
│ │  La fenêtre est ouverte  │ │
│ └──────────────────────────┘ │
│  Ça ne marche pas            │
└──────────────────────────────┘

┌──────────────────────────────┐  ┌──────────────────────────────┐
│ Étape 2 sur 3                │  │ L'appairage n'a pas abouti   │
│ Saisissez le code            │  │ Que voit-on sur le BMU ?     │
│                              │  │ ┌──────────────────────────┐ │
│ Les 6 chiffres sont en grand │  │ │ Aucun code            ›  │ │
│ sur l'écran du BMU.          │  │ │ « Appairage ouvert »  ›  │ │
│ Tapez-les sans espace dans   │  │ │ « 3 echecs de code »  ›  │ │
│ la fenêtre d'iOS.            │  │ │ « Appareils : 3 »     ›  │ │
│                              │  │ │ « Autre demande… »    ›  │ │
│ (◌) Connexion à k-led1…      │  │ └──────────────────────────┘ │
│  Annuler                     │  │ [      Réessayer           ] │
└──────────────────────────────┘  └──────────────────────────────┘
```

**Étape 3** : « Vérification… », puis « Ce téléphone est appairé avec k-led1 » et « Voir le parc ». Le champ du code appartient à iOS : l'application n'en dessine pas. Elle n'affiche **pas de compte à rebours**, faute de connaître l'heure d'ouverture : celui du BMU fait foi. Après un échec, pas de reconnexion en boucle : elle attend « Réessayer ».
**Composants** : pile de navigation, liste numérotée, bouton proéminent, liste de choix, indicateur d'activité.

| État | Affichage |
|---|---|
| Chargement | « Connexion… », puis « Vérification… » ; délai d'abandon 40 s [reco] (code de 30 s plus marge) |
| Vide | Impossible : le contenu est un guide |
| Données anciennes | Impossible : rien n'est lu |
| Lien perdu | « Le BMU a fermé la liaison » puis la question |
| Erreur | Tableau 2.5 |
| Succès | Texte et bouton, sans passage automatique |

| Accès | Réponse |
|---|---|
| AX5 | K1 ; étapes numérotées empilées |
| 44 pt | K2 |
| Geste | Retour par le bord : bouton Retour |
| VoiceOver | « Étape 1 sur 3 » lu comme titre ; changement d'étape annoncé |
| Contraste | K5 |
| Mouvement | Transition système, fondu si Réduire les animations |
| Une main | Bouton principal en bas |
| Clavier | Clavier de la fenêtre iOS ; le rappel « 6 chiffres sur l'écran du BMU » est en haut pour rester visible |
| Retour d'arrière-plan | Reprise à l'étape 1 si le lien est tombé, avec la raison |
| Lien profond | K10 |

Recopier un code est imposé par le protocole ; [W 3.3.8] demanderait une autre voie, qui n'existe pas.

### E4. Parc

**But** : savoir d'un coup d'œil si toutes les batteries portent la charge, et laquelle voir. **Situations** : S1, S2, S6, S8, S12. **Besoins** : B1, B2, B8, B15, B16, B17. Détail complet en partie 4.

```
┌──────────────────────────────┐
│ Parc                 Actions │
│ gocab · relié · lu il y a 1 s│
│┌────────────────────────────┐│
││⚠ Courant hors commande   › ││
││  Batteries 5, 6, 7, 8      ││
││  Le BMU ne peut pas couper ││
│└────────────────────────────┘│
│ 10 connectées sur 16         │
│ À voir : [3] [5] [6] [7] [8] [12]│
│                              │
│ Carte 1                      │
│┌─────┐┌─────┐┌─────┐┌─────┐ │
││1    ││2    ││3 SCN││4    │ │
││✓    ││✓    ││🔒   ││✓    │ │
││Conn.││Conn.││Verr.││Conn.│ │
││26,8V││26,7V││26,1V││26,8V│ │
││↓4,2A││↓4,0A││  0 A││↓4,3A│ │
│└─────┘└─────┘└─────┘└─────┘ │
│ Carte 2 …  3 …  4 …          │
│                              │
│ Pas de surveillance quand    │
│ l'application est fermée.    │
├──────────────────────────────┤
│ [Parc] Solaire Système Journal│
└──────────────────────────────┘
```

Le croquis abrège les états faute de place ; l'écran écrit les mots entiers, avec des symboles SF Symbols (pas d'emoji).
**Action principale** : toucher une batterie. « Actions » ouvre E5.
**Composants** : vue défilante, grille paresseuse, boutons, bandeau, barre d'outils, actualisation par glissement.

| État | Affichage |
|---|---|
| Chargement | Ligne « Lecture du parc… », cases grises sans valeur, une par emplacement connu |
| Partiel | Cases lues affichées, autres « Lecture… » ; résumé « 9 lues sur 16 » |
| Vide | « Le BMU ne voit aucune carte. Vérifiez les cartes, puis l'onglet Système. » |
| Données anciennes | Valeurs grisées, résumé remplacé par « État à 14:32:07 » |
| Lien perdu | Idem, plus la consigne de 2.2 ; détail consultable, commandes désactivées |
| Erreur | État du parc illisible : « **Alertes du parc non disponibles.** Regardez l'écran du BMU. » Jamais « aucune alerte » |

| Accès | Réponse |
|---|---|
| AX5 | Une colonne, voir 8.2 |
| 44 pt | Cases d'environ 80 × 96 pt, écart 8 pt [reco] ; repères « À voir » de 44 pt |
| Geste | Tirer pour relire : la relecture est automatique et « Relire » figure dans E5 |
| VoiceOver | Bandeau, résumé, « à voir », puis cartes en titres ; case : 8.3 |
| Contraste | Mot + symbole + fond ; 8.4 |
| Mouvement | Aucun clignotement ; changement d'état en fondu |
| Une main | Les cases occupent le milieu et le bas ; « Actions », en haut, est aussi atteint par le bandeau |
| Clavier | Sans objet |
| Retour d'arrière-plan | Tout grisé et « Relecture… » jusqu'à la première lecture |
| Lien profond | K10 |

### E5. Alertes et actions du parc (feuille)

**But** : comprendre une alerte de parc et agir sur tout le parc. **Situations** : S2, S5, S6. **Besoins** : B2, B5, B6, B7, B8.

```
┌──────────────────────────────┐
│ Fermer  Alertes et actions   │
│ gocab · relié · lu il y a 1 s│
│ ALERTES                      │
│ ┌──────────────────────────┐ │
│ │⛔ Surcharge du parc       │ │
│ │ Le BMU a tout ouvert.    │ │
│ │ La plus chargée : bat. 7 │ │
│ │ À faire sur le BMU :     │ │
│ │ Config > SECURITE >      │ │
│ │ « Acquitter surcharge    │ │
│ │ parc »                   │ │
│ └──────────────────────────┘ │
│ ACTIONS                      │
│ ┌──────────────────────────┐ │
│ │ Mettre le parc en charge │ │
│ │ 3 batteries en attente   │ │
│ ├──────────────────────────┤ │
│ │ Tout déverrouiller       │ │
│ │ 2 batteries verrouillées │ │
│ ├──────────────────────────┤ │
│ │ Réinitialiser les verrous│ │
│ │ Inutile : mémoire saine  │ │
│ ├──────────────────────────┤ │
│ │ Confirmer une carte      │ │
│ │ retirée                  │ │
│ │ Aucune carte en attente  │ │
│ └──────────────────────────┘ │
│ Relire maintenant            │
└──────────────────────────────┘
```

Les quatre actions sont toujours listées, avec leur compte ou la raison de leur indisponibilité : on les découvre avant d'en avoir besoin. La surcharge n'a **pas de bouton**, seulement le chemin sur le BMU. Dans l'exemple, la mise en charge est désactivée tant que la surcharge dure : la ligne dit alors « Impossible pendant une surcharge ».
**Composants** : feuille redimensionnable avec poignée, liste à sections, boites d'alerte.

| État | Affichage |
|---|---|
| Chargement | « Lecture de l'état du parc… » ; actions désactivées |
| Vide | « Aucune alerte signalée par le BMU. » puis « Une voie en marche forcée qui porte moins de 0,5 A n'est pas détectée. » |
| Données anciennes, lien perdu | Alertes grisées et datées ; actions désactivées, « Non relié » |
| Erreur | « État du parc non disponible. Regardez l'écran du BMU. » ; réinitialisation et carte retirée désactivées ; déverrouillage groupé possible, l'état LOCKED étant lu ailleurs |
| Succès, refus | Résultat sous l'action concernée (partie 5) |

| Accès | Réponse |
|---|---|
| AX5 | Feuille en pleine hauteur, K1 |
| 44 pt | K2 ; lignes d'au moins 60 pt |
| Geste | Glisser pour fermer : bouton « Fermer » |
| VoiceOver | Alertes puis actions, en titres ; la raison est lue avec l'action |
| Contraste | Symbole et texte pour chaque alerte |
| Mouvement | Feuille système |
| Une main | Actions dans la moitié basse |
| Clavier | Sans objet |
| Retour d'arrière-plan | K9 |
| Lien profond | K10 |

### E6. Batterie

**But** : comprendre une batterie et la commander. **Situations** : S2, S3, S6, S10, S12. **Besoins** : B2, B3, B4, B5, B8, B12, B13, B17. Contenu détaillé en 7.1.

```
┌──────────────────────────────┐
│ ‹ Parc   Batterie 3    Nom   │
│ gocab · relié · lu il y a 1 s│
│ ┌──────────────────────────┐ │
│ │ Scene G · carte 1, voie 3│ │
│ │ 🔒 Verrouillée            │ │
│ │ Coupée trop souvent.     │ │
│ │ Elle ne reviendra pas    │ │
│ │ seule.                   │ │
│ │  26,1 V        0,0 A     │ │
│ └──────────────────────────┘ │
│ ┌──────────────────────────┐ │
│ │      Déverrouiller       │ │
│ └──────────────────────────┘ │
│ Résultat de la commande ici  │
│ Pour couper à coup sûr :     │
│ écran du BMU.                │
│ COURBE DEPUIS LA CONNEXION   │
│  V ▁▂▂▃▃▂▂                   │
│  A ▇▇▆▆▁▁▁                   │
│ DÉTAILS TECHNIQUES         › │
├──────────────────────────────┤
│ [Parc] Solaire Système Journal│
└──────────────────────────────┘
```

**Bouton principal**, un seul selon l'état :

| État affiché | Bouton | Autre |
|---|---|---|
| Connectée, Reconnexion | Couper | |
| Coupée | Connecter | Garder coupée (envoie OFF : pas de retour seul) |
| Arrêt | Connecter | |
| En attente | Annuler la demande (envoie OFF) | |
| Verrouillée | Déverrouiller | |
| Écartée | Réintégrer | Garder coupée |
| Coupure non confirmée | Couper à nouveau | |
| Erreur | **Aucun** : « À acquitter sur l'écran du BMU : onglet Batt, batterie 3, Acquitter » | |
| Passante (seule) | **Aucun** : « Ni le téléphone ni le BMU ne peuvent couper cette batterie » | |
| Passante et écartée | Réintégrer, comme l'écran du BMU | |
| Pas de mesure, inconnu | Couper | Connecter absent : le BMU le refuserait |

**Composants** : vue défilante, regroupements, boutons pleine largeur, deux graphiques en courbe, groupe repliable, boîte d'alerte.

| État | Affichage |
|---|---|
| Chargement | État et valeurs « Lecture… », bouton désactivé |
| Vide | « Pas de mesure. Emplacement vide ou capteur muet : le BMU ne fait pas la différence. » |
| Données anciennes, lien perdu | Grisé et daté ; bouton désactivé, « Non relié : utilisez l'écran du BMU » |
| Erreur | R_int ou SOH absents du firmware : lignes « Non disponible sur ce BMU » |
| Commande en cours, issue | Partie 5, sous le bouton |

| Accès | Réponse |
|---|---|
| AX5 | Ordre : état, bouton, explication, valeurs, courbe ; le bouton reste au premier écran |
| 44 pt | Bouton principal d'au moins 56 pt de haut [reco] ; 24 pt avant le bouton secondaire |
| Geste | Retour par le bord : bouton Retour ; curseur du graphique : valeurs lues aussi en texte |
| VoiceOver | Titre « Batterie 3, Scene G » ; état, explication, valeurs, bouton, résultat |
| Contraste | Couper : rôle destructif et mot « Couper » |
| Mouvement | Indicateur dans le bouton ; courbe sans animation |
| Une main | Bouton au milieu de l'écran |
| Clavier | Sans objet (saisie dans E7) |
| Retour d'arrière-plan | K9 ; commande en cours : « Issue à vérifier », puis relecture |
| Lien profond | K10 |

### E7. Renommer (feuille)

**But** : donner à une batterie le nom qu'on lui connaît. **Situation** : S10. **Besoins** : B17.

```
┌──────────────────────────────┐
│ Annuler  Renommer  Enregistrer│
│ Batterie 3 · gocab           │
│ ┌──────────────────────────┐ │
│ │ Scene G                 ×│ │
│ └──────────────────────────┘ │
│ 7 sur 8 caractères           │
│ Lettres sans accent, chiffres│
│ espace, tiret. L'écran du BMU│
│ n'affiche pas les accents.   │
│ Remettre « B3 »              │
│ ┌──────────────────────────┐ │
│ │         clavier          │ │
└──────────────────────────────┘
```

Huit octets au plus, jamais vide : le firmware refuse un nom vide. Un accent est remplacé pendant la frappe (« è » devient « e ») et la ligne le dit. « Enregistrer » ouvre la confirmation. Le BMU répond 0 même en cas d'échec : l'application **relit le nom** avant de dire « enregistré ».

| État | Affichage |
|---|---|
| Chargement | « Enregistrement… » dans le bouton |
| Vide | Champ vide : Enregistrer inactif, « Un nom est nécessaire » |
| Données anciennes, lien perdu | Enregistrer inactif, saisie gardée |
| Erreur | « Nom non enregistré par le BMU », saisie gardée |

| Accès | Réponse |
|---|---|
| AX5 | K1 |
| 44 pt | K2 |
| Geste | Glisser pour fermer : « Annuler » ; demande si le nom a changé |
| VoiceOver | « Nom de la batterie 3, champ de texte, 7 caractères sur 8 » |
| Contraste | Limite dite en texte |
| Mouvement | Système |
| Une main | Clavier : la touche « OK » vaut Enregistrer |
| Clavier | Champ, compteur et règle visibles ; le reste défile |
| Retour d'arrière-plan | Saisie gardée |
| Lien profond | K10 |

### E8. Solaire

**But** : savoir si le solaire charge le parc. **Situation** : S7. **Besoins** : B10.

```
┌──────────────────────────────┐
│ Solaire                      │
│ gocab · relié · lu il y a 4 s│
│ ┌──────────────────────────┐ │
│ │ ☀ En charge              │ │
│ │ Puissance maximale (bulk)│ │
│ │                          │ │
│ │  312 W                   │ │
│ │  venant du panneau       │ │
│ └──────────────────────────┘ │
│ Produit aujourd'hui  1,24 kWh│
│ Courant de charge     11,6 A │
│ Tension batterie      26,9 V │
│ Tension panneau       58,2 V │
│ Erreur du chargeur    Aucune │
└──────────────────────────────┘
```

| Code | Libellé | Explication |
|---|---|---|
| 0 | À l'arrêt | Le chargeur ne charge pas |
| 2 | En défaut | Voir le code d'erreur et le chargeur |
| 3 | En charge | Puissance maximale (bulk) |
| 4 | En charge | Fin de charge (absorption) |
| 5 | Charge terminée | Maintien (float) |
| 7 | Égalisation | |
| 245 | Démarrage | |
| 252 | Commande externe | |
| autre | État inconnu (n) | |

Erreur non nulle : « Code 33 : voir la notice du chargeur », sans traduction inventée. « Produit aujourd'hui » est le compteur du chargeur. Valeur en butée du champ : « 65,5 V ou plus », « 32,7 A ou plus » (limite `SYS:131-133`).
**Composants** : regroupement, liste de valeurs.

| État | Affichage |
|---|---|
| Chargement | « Lecture du chargeur… » |
| Vide (`valide` = 0) | « **Aucun chargeur solaire détecté.** Le BMU ne reçoit rien du chargeur Victron par câble (VE.Direct). S'il est branché, vérifiez le câble. » Aucun zéro affiché |
| Données anciennes, lien perdu | Grisé, daté |
| Erreur | Lecture impossible : « Solaire non disponible », nouvelle tentative au tour suivant |

| Accès | Réponse |
|---|---|
| AX5 | K1 ; libellé au-dessus de la valeur |
| 44 pt | Seule la ligne de liaison est touchable |
| Geste | Tirer pour relire : la relecture est automatique |
| VoiceOver | « En charge, puissance maximale, 312 watts venant du panneau » |
| Contraste | État en mots |
| Mouvement | Aucun |
| Une main | Aucune action sur cet écran |
| Clavier | Sans objet |
| Retour d'arrière-plan | K9 |
| Lien profond | K10 |

### E9. Système

**But** : distinguer un défaut du boîtier d'un défaut de batterie. **Situations** : S2, S10. **Besoins** : B11.

```
┌──────────────────────────────┐
│ Système                      │
│ gocab · relié · lu il y a 6 s│
│ BOÎTIER                      │
│  Cartes    ✓ 4 cartes, 16 voies│
│  En marche depuis   3 j 4 h  │
│  Version            2.0.0    │
│  Mémoire libre      142 ko   │
│ BATTERIES DU PARC            │
│  Chimie             Li-ion 7S│
│  Coupure haute      29,4 V   │
│  Coupure basse      24,0 V   │
│  Retour après décharge 25,2 V│
│  Fixés dans le BMU.          │
│ APPAREILS                    │
│  Victron vus en Bluetooth 2 ›│
│ APPLICATION                  │
│  BMU appairé, à propos     › │
└──────────────────────────────┘
```

Topologie en faute : « ⚠ Cartes incohérentes : une carte n'a pas répondu complètement. Tant que c'est le cas, rien ne se ferme. » Version inférieure à 2.0.0 : « Cette version du BMU est trop ancienne pour cette application » et commandes désactivées. Chimie et seuils : [à venir] ; sinon « Non transmis ». Durée de marche qui repart à zéro : « Le BMU a redémarré » dans le journal.
**Composants** : liste à sections, lignes libellé et valeur.

| État | Affichage |
|---|---|
| Chargement | « Lecture… » ligne par ligne |
| Vide | 0 carte : « Aucune carte détectée » |
| Données anciennes, lien perdu | Grisé, daté ; la section Application reste active |
| Erreur | Ligne concernée « Non disponible » |

| Accès | Réponse |
|---|---|
| AX5 | K1 ; valeur sous le libellé |
| 44 pt | K2 |
| Geste | Aucun |
| VoiceOver | Sections en titres ; « Coupure haute, 29,4 volts » |
| Contraste | Coche ou triangle, plus le texte |
| Mouvement | Aucun |
| Une main | Lignes à ouvrir dans la moitié basse |
| Clavier | Sans objet |
| Retour d'arrière-plan | K9 |
| Lien profond | K10 |

### E10. Appareils Victron

**But** : voir quels appareils Victron le BMU capte en Bluetooth. **Situation** : S7. **Besoins** : B10 en partie ; annexe gardée par le propriétaire.

```
┌──────────────────────────────┐
│ ‹ Système  Appareils Victron │
│ ┌──────────────────────────┐ │
│ │ Chargeur solaire         │ │
│ │ C4:11:9A:20:7F:03        │ │
│ │ Données protégées        │ │
│ ├──────────────────────────┤ │
│ │ Moniteur de batterie     │ │
│ │ 26,8 V · 4,1 A · 82 %    │ │
│ └──────────────────────────┘ │
│ « Données protégées » : le   │
│ BMU n'a pas la clé de cet    │
│ appareil. Elle ne peut pas   │
│ être saisie ici.             │
│ Quatre appareils au plus.    │
└──────────────────────────────┘
```

Types : chargeur solaire, moniteur de batterie, onduleur, convertisseur DC-DC, « type inconnu (n) ». Adresse réécrite dans l'ordre habituel. Signal non affiché : toujours 0. Mention « valeurs transmises par l'appareil, non vérifiées ».

| État | Affichage |
|---|---|
| Chargement | « Lecture… » |
| Vide | « Aucun appareil Victron capté. Ils doivent être à portée du BMU, pas du téléphone. » |
| Données anciennes, lien perdu | Grisé, daté |
| Erreur | « Liste non disponible » |

| Accès | Réponse |
|---|---|
| AX5 | K1 ; adresse sur deux lignes |
| 44 pt | Lignes non touchables |
| Geste | Retour par le bord : bouton Retour |
| VoiceOver | « Chargeur solaire, données protégées », adresse ensuite |
| Contraste | Texte seul |
| Mouvement | Aucun |
| Une main | Aucune action |
| Clavier | Sans objet |
| Retour d'arrière-plan | K9 |
| Lien profond | K10 |

### E11. Journal

**But** : relire ce qui a été fait et vu. **Situation** : S11. **Besoins** : B14. Détail en partie 6.

```
┌──────────────────────────────┐
│ Journal          Filtre Export│
│ [ Tout | Commandes | Alertes ]│
│ JEUDI 25 DÉCEMBRE            │
│ 14:32:09 gocab               │
│  Couper · batterie 3 Scene G │
│  ✓ Coupée, vérifiée          │
│ 14:31:40 gocab               │
│  Connecter · batterie 12     │
│  ✕ Refusée                   │
│ ── 14:02 à 14:17 non relié ──│
│    rien n'a été observé      │
│ 14:01:55 gocab               │
│  ⚠ Batterie 7 : Verrouillée  │
│                              │
│ Ce téléphone seulement.      │
├──────────────────────────────┤
│ Parc Solaire Système [Journal]│
└──────────────────────────────┘
```

**Composants** : liste à sections par jour, sélecteur segmenté, menu de filtre, lien de partage.

| État | Affichage |
|---|---|
| Chargement | Lignes récentes d'abord, la suite au défilement |
| Vide | « Rien pour l'instant. Les commandes de ce téléphone et les changements vus pendant la liaison s'inscriront ici. » |
| Vide après filtre | « Aucune ligne pour ce filtre » et « Tout afficher » |
| Données anciennes, lien perdu | Sans effet : le journal est local ; la ligne de liaison le dit |
| Erreur | « Le journal n'a pas pu être lu » ; écriture impossible : bandeau « Les commandes ne sont plus inscrites au journal » ; elles restent possibles |

| Accès | Réponse |
|---|---|
| AX5 | K1 ; segments remplacés par un menu |
| 44 pt | K2 |
| Geste | Aucun glissement pour supprimer |
| VoiceOver | « 14 heures 32, couper, batterie 3 Scene G, coupée, vérifiée » |
| Contraste | Symbole et mot pour l'issue |
| Mouvement | Nouvelle ligne sans animation |
| Une main | Lecture ; filtre et export en haut, usage assis (S11) |
| Clavier | Sans objet : pas de recherche libre |
| Retour d'arrière-plan | Coupure « non relié » ajoutée si le lien est tombé |
| Lien profond | K10 |

### E12. Application

**But** : gérer le lien avec le BMU et savoir ce que fait l'application. **Besoins** : B9, B15.

```
┌──────────────────────────────┐
│ ‹ Système     Application    │
│ BMU APPAIRÉS                 │
│  gocab        Relié          │
│  Oublier gocab               │
│  Appairer un autre BMU       │
│ JOURNAL                      │
│  1 284 lignes depuis le 3 nov│
│  Effacer le journal          │
│ À PROPOS                     │
│  Version 2.0 (1)             │
│  Pas de surveillance quand   │
│  l'application est fermée ou │
│  en arrière-plan.            │
│  Aucune donnée n'est envoyée │
│  sur internet.               │
└──────────────────────────────┘
```

**Oublier** : « Oublier gocab ? L'application ne s'y reliera plus. Pour l'effacer complètement, oubliez-le aussi dans Réglages > Bluetooth. Le BMU garde ce téléphone en mémoire jusqu'à « Oublier tous les appareils » sur son écran. » Boutons « Oublier », « Annuler ». Le journal est conservé.
**États** : contenu ; vide, aucun BMU : retour à E2 ; lien perdu : tout reste utilisable ; chargement, données anciennes, erreur : impossibles, tout est local.

| Accès | Réponse |
|---|---|
| AX5 | K1 |
| 44 pt | K2 ; actions destructives séparées du reste |
| Geste | Aucun |
| VoiceOver | Sections en titres ; « Oublier gocab, bouton » |
| Contraste | Rôle destructif et verbe |
| Mouvement | Aucun |
| Une main | Liste courte |
| Clavier | Sans objet |
| Retour d'arrière-plan | Rien à relire |
| Lien profond | K10 |

---

## 4. Tableau de bord en détail

### 4.1 De 1 à 16 batteries

Le BMU publie 4 emplacements par carte. Une seule batterie donne donc une carte de 4 emplacements, dont trois « Pas de mesure ». Rien ne distingue un emplacement vide d'un capteur muet : les quatre restent affichés, le vide en gris et sans relief.

| Parc | Disposition (texte standard) | Contenu d'une case |
|---|---|---|
| 1 batterie (1 carte) | 2 × 2 | Numéro, nom, état, V, A, phrase courte |
| 4 (1 carte) | 2 × 2 | Idem |
| 8 (2 cartes) | Deux blocs de 2 × 2, défilement possible | Idem, phrase courte si anormale |
| 16 (4 cartes) | 4 colonnes × 4 rangées, **une rangée = une carte** | Numéro, nom, état, V, A |
| 17 à 32 | Idem, défilement | Idem |

```
4 batteries                       16 batteries
┌────────────┐┌────────────┐      Carte 1 ▢ ▢ ▢ ▢
│1 Scene G   ││2 Scene D   │      Carte 2 ▢ ▢ ▣ ▢   ▣ = à voir
│✓ Connectée ││⏻ Arrêt     │      Carte 3 ▢ ▢ ▢ ▢
│26,8 V      ││26,7 V      │      Carte 4 ▢ ▢ ▢ ▢
│↓ 4,2 A     ││0,0 A       │
│            ││Arrêtée par │
│            ││l'opérateur │
└────────────┘└────────────┘
```

Calcul pour 16 sur l'écran le plus étroit visé (375 pt) : (375 − 32 − 3 × 8) / 4 ≈ 80 pt par case. Hauteur utile sur 667 pt : environ 460 pt pour 4 rangées de 96 pt plus les titres, sans bandeau. Avec un bandeau, la dernière carte défile ; le résumé reste au-dessus. À vérifier sur appareil, et avec l'affichage agrandi (320 pt), où l'on passe à 2 colonnes.

### 4.2 Hiérarchie

1. **Bandeau d'alerte du parc** : ce qui concerne tout le parc ou échappe au BMU. Une alerte affichée en entier, les autres comptées (« + 1 autre »). Il ne se ferme pas à la main : il disparaît avec la cause.
2. **Résumé** : « 14 connectées sur 16 », puis « À voir » avec les numéros, qui ouvrent la batterie. « Sur 16 » compte les emplacements avec mesure ; les autres sont dits à part : « 2 sans mesure ».
3. **État d'une case** : symbole, mot, fond si anormal.
4. **Valeurs** : V, puis A avec sens (« ↓ » décharge, « ↑ » charge). Sans couleur de seuil (C10). Sous 0,05 A : « 0,0 A », sans flèche.

Ordre des alertes du bandeau [reco] : passante hors commande, surcharge parc, coupure non confirmée, verrous perdus, carte perdue, cartes incohérentes. La première est la seule où le BMU ne protège plus la voie.

**« À voir »** : Erreur, Verrouillée, Passante, Écartée, Coupure non confirmée, capteur muet, Coupée en attente de recharge, état inconnu. **Pas « à voir »** : Arrêt (voulu), En attente, Reconnexion, Coupée depuis moins de 15 s, sans mesure.

### 4.3 Quel état afficher quand plusieurs sont vrais

De haut en bas, le premier vrai l'emporte ; même ordre que `ui_channel_view()`, sauf la première ligne :

1. coupure non confirmée (drapeau du BMU, ou règle C3) ; 2. ERROR ; 3. LOCKED ; 4. passante ; 5. écartée ; 6. capteur muet ; 7. arrêt opérateur ; 8. ON en attente ; 9. connectée ; 10. reconnexion ; 11. coupée, avec sa cause.

**Écart voulu avec l'écran du BMU** : pour une ouverture non confirmée, le BMU écrit « COUPEE » et met le doute dans la cause. L'application n'écrit jamais « Coupée » dans ce cas (C1). ERROR ou LOCKED avec passante ou coupure non confirmée : les deux mots, « Erreur, passante ».

Un raté de lecture isolé (0 V et état 1) garde l'état précédent jusqu'à la lecture suivante (cadrage 5.5).

### 4.4 Correspondance : états d'une voie

« Téléphone » = action possible ici ; « BMU » = geste sur l'écran du BMU.

| Firmware | Libellé | Symbole | Explication | Téléphone | BMU |
|---|---|---|---|---|---|
| `CONNECTED` (0) | Connectée | coche | La batterie est reliée au parc. | Couper | Rien |
| `DISCONNECTED` (1) | Coupée | cercle barré | La batterie est séparée du parc. La cause suit. | Connecter ; Garder coupée | Selon la cause |
| `RECONNECTING` (2) | Reconnexion | flèches | Le BMU vient de la refermer et vérifie. | Couper | Rien |
| `ERROR` (3), `error_latched` | Erreur | octogone | Défaut grave : le BMU la garde coupée jusqu'à un acquittement sur place. | **Aucune** | Batt > batterie > Acquitter, une fois la cause disparue |
| `LOCKED` (4), `locked` | Verrouillée | cadenas | Coupée trop souvent. Elle ne reviendra pas seule. | Déverrouiller | Ou là-bas : Deverrouiller |
| autre valeur | État inconnu | point d'interrogation | Le BMU envoie un état que l'application ne connaît pas. | Couper | Lire l'état |
| tension = 0 | Pas de mesure | tiret | Emplacement vide ou capteur muet. | Couper | Vérifier la carte |
| `stray_current` | Passante | triangle | **Du courant passe alors que le BMU a coupé.** Cavalier de marche forcée (J3) posé, ou transistor resté passant. | **Aucune** : ni le téléphone ni le BMU ne peuvent la couper | Vérifier le cavalier de la carte. Ne pas le retirer en charge |
| `off_unconfirmed` | Coupure non confirmée | triangle | Le BMU a demandé la coupure sans pouvoir la vérifier. **Elle est peut-être encore reliée.** | Couper à nouveau | Vérifier l'état ; isoler la batterie si besoin |
| C3 : état 1, 3 ou 4, tension non nulle, 0,5 A ou plus | Coupure non confirmée | triangle | Le BMU la dit coupée, mais du courant passe. | Couper à nouveau | Vérifier l'état |
| `close_blocked` | Écartée | cercle à tiret | Le BMU n'a pas réussi à la refermer et ne l'essaie plus. | Réintégrer | Ou là-bas : Reintegrer |
| `held` | Coupée | cercle barré | Le capteur ou la carte ne répond plus. Elle reviendra seule si la réponse revient. | Garder coupée | Vérifier la carte |
| `operator_off` | Arrêt | marche/arrêt | Arrêtée à la demande de quelqu'un. Reste arrêtée, même si le BMU redémarre. | Connecter | Rien |
| `on_pending` | En attente | sablier | La connexion est demandée. Elle se fera avec les autres, en 10 s environ. | Annuler la demande | Rien |
| `return_required` / `waiting_return` | Coupée, à recharger | batterie basse | Déchargée. Elle reviendra seule au-dessus de 25,2 V (Li-ion) ou 25,6 V (LiFePO4). | Connecter ; Mettre le parc en charge | Rien |
| `auto_suspended` | Coupée, retour suspendu | pause | Une autre batterie est passante : plus rien ne se referme seul. | Connecter | Traiter la batterie passante |

Le seuil affiché dans la phrase est celui que le BMU publie [à venir], jamais une constante de l'application. `held` : sa publication séparée n'est pas confirmée ; à défaut, la cause `BMU_CUT_HOLD` donne la même phrase.

### 4.5 Correspondance : causes de la dernière coupure

Affichée sous « Coupée » ; sous « Connectée », seulement dans les détails (« Dernière coupure : … »). « Revient seule » suppose qu'aucune batterie n'est passante et qu'aucune alerte de parc ne bloque.

| Firmware `cut_cause` | Libellé | Explication | Revient seule | Téléphone | BMU |
|---|---|---|---|---|---|
| `NONE` (0) | Pas de cause connue | Aucune coupure depuis le démarrage du BMU. | Oui, dès que les conditions sont réunies | Connecter | Rien |
| `UNDERVOLTAGE` | Trop déchargée | Tension passée sous la coupure basse. | Au seuil de retour | Connecter pour la recharger | Rien |
| `OVERVOLTAGE` | Tension trop haute | Tension passée au-dessus de la coupure haute, souvent en fin de charge. | Oui, après 10 s environ si la tension redescend ; sinon passe en Erreur | Garder coupée | Vérifier le chargeur |
| `OVERCURRENT` | Trop de courant | Plus de 10 A sur cette batterie. | Oui, après 10 s environ | Garder coupée | Réduire la charge |
| `VOLTAGE_JUMP` | Tension instable | La tension a changé trop brusquement. | Oui, après 10 s environ | Garder coupée | Vérifier les connexions |
| `IMBALANCE` | Trop différente des autres | Sa tension s'écarte trop du reste du parc. | Oui, quand l'écart repasse sous 0,5 V | Garder coupée | Rien |
| `SENSOR` | Capteur muet | La mesure de cette batterie a disparu ou la carte a changé. | Oui, si la mesure revient | Garder coupée | Vérifier la carte |
| `HOLD` | Carte ou capteur muet | Le BMU la garde coupée tant que la carte ne répond pas. | Oui, si la carte répond | Garder coupée | Vérifier la carte |
| `TOPOLOGY` | Cartes incohérentes | Le BMU ne retrouve pas ses cartes au complet. | Oui, quand les cartes sont complètes | Confirmer la carte retirée, si elle l'est | Vérifier les cartes |
| `OPERATOR` | Arrêtée par l'opérateur | Coupure demandée depuis un téléphone ou l'écran. | **Non** | Connecter | Rien |
| `FLEET_OVERLOAD` | Surcharge du parc | Le parc entier a été ouvert. | **Non** | **Aucune** | Config > SECURITE > Acquitter surcharge parc |
| `SWITCH_COUNT` | Coupée trop souvent | Trop de coupures de suite. | **Non** | Déverrouiller | Chercher la cause |
| `CLOSE_FAILED` | Connexion non confirmée | Le BMU l'a refermée sans pouvoir le vérifier. | Il réessaie ; ensuite Écartée | Réintégrer si Écartée | Vérifier la carte |
| `RINT` | Mesure en cours | Coupée quelques secondes pour mesurer sa résistance. | Oui, après 10 s au moins | Attendre | Rien |
| autre valeur | Cause inconnue (n) | L'application ne connaît pas ce code. | Non établi | Selon l'état | Lire la cause |

Les intensités (10 A) et l'écart (0,5 V) sont des réglages de compilation. S'ils ne sont pas publiés, la phrase ne donne pas de chiffre : « trop de courant sur cette batterie ».

### 4.6 Correspondance : cause d'un ERROR

Même liste que 4.5, précédée de « Erreur : ». Dans le code lu, le verrou ERROR est posé avec deux causes ; les autres valeurs restent traduites si elles arrivent.

| Firmware `error_cause` | Libellé | Explication | Téléphone | BMU |
|---|---|---|---|---|
| `OVERVOLTAGE` | Erreur : tension trop haute | Restée trop haute environ une seconde, ou au-dessus de 30 V. | **Aucune** | Vérifier le chargeur, puis Acquitter |
| `OVERCURRENT` | Erreur : courant dangereux | Courant très au-dessus de la limite (1,4 fois). | **Aucune** | Chercher un court-circuit ou une charge trop forte, puis Acquitter |
| `NONE` | Erreur, cause oubliée | Le BMU a redémarré depuis : il garde l'erreur, pas sa cause. | **Aucune** | Vérifier la batterie, puis Acquitter |
| autre | Erreur : libellé de 4.5 | | **Aucune** | Acquitter une fois la cause disparue |

### 4.7 Correspondance : alertes et informations du parc

| Firmware | Libellé du bandeau | Explication | Téléphone | BMU |
|---|---|---|---|---|
| `fleet_overload`, `overload_worst` | Surcharge du parc | Trop de courant pour les batteries restantes : le BMU a tout ouvert. La plus chargée : batterie 7. | **Aucune** | Réduire la charge, puis Config > SECURITE > Acquitter surcharge parc |
| `overload_worst` = −1 | (même alerte) | La plus chargée : non connue. | **Aucune** | Idem |
| `store_ok` = faux | Verrous perdus | Le BMU ne relit plus sa mémoire des erreurs et verrous. Rien ne se ferme tant que ce n'est pas réglé. | Réinitialiser les verrous | Ou là-bas : Reinitialiser les verrous |
| Carte perdue (`ui_board_pending_removal`) | Carte 2 perdue | La carte ne répond plus et ses batteries 5 à 8 sont peut-être encore reliées. | Confirmer la carte retirée, **si elle l'est vraiment** | Ou là-bas : Confirmer carte retiree |
| `stray_current` | Courant hors commande | Du courant passe par les batteries 5, 6, 7, 8 alors que le BMU les a coupées. | **Aucune** | Vérifier le cavalier J3 ; ne pas le retirer en charge |
| `auto_suspended` | (sous l'alerte précédente) | Tant que cela dure, aucune batterie ne se reconnecte seule et la mesure de résistance est refusée. | Connecter à la main | Idem |
| `off_unconfirmed` | Coupure non confirmée | Batterie 3 : peut-être encore reliée. | Couper à nouveau | Vérifier |
| `topology_ok` = faux | Cartes incohérentes | Une carte ne répond pas complètement. Rien ne se ferme. | Voir Système | Vérifier les cartes |
| `chemistry` 0 / 1 / autre | Li-ion 7S / LiFePO4 8S / Chimie inconnue (n) | Fixée à la fabrication du logiciel du BMU. | Aucune (information) | Aucune |

---

## 5. Commandes

### 5.1 Règles communes

- **Boîte de confirmation** : alerte système à deux boutons, un verbe et « Annuler », « Annuler » étant le choix par défaut pour une action destructive [H alerts, H buttons]. Le titre nomme l'action et la batterie ; le texte donne le BMU et la conséquence.
- **À la validation**, l'application revérifie le lien, l'âge des données et l'état. Si l'état a changé pendant que la boîte était ouverte, rien ne part : « L'état a changé, relisez avant de confirmer ».
- **Pendant** : l'indicateur est dans le bouton, dont le texte change ; l'état affiché ne bouge pas. La case du parc porte « Commande… ».
- **Une commande à la fois** (C14), **sauf OFF**, possible pendant qu'un ON est « en attente » : attendre 15 s pour couper n'est pas acceptable. Le résultat est reconnu par `last_cmd` et l'indice. Une seconde au moins entre deux ON ou mises en charge.
- **L'issue** s'inscrit sous le bouton, avec l'heure, et reste jusqu'à la commande suivante ou un toucher sur « Masquer ». Pas de message qui disparaît seul [H accessibility]. Hors de l'écran, la ligne de liaison la reprend : « Batterie 3 : coupée, vérifiée ». Elle est annoncée par VoiceOver, avec un retour haptique distinct pour succès et échec.
- **Délais** : 3 s pour la réponse à l'écriture, 15 s pour une attente (cadrage 5.4).
- **Aucun renvoi automatique** d'une commande après une reconnexion.
- **Textes communs**
  - Délai dépassé : « **Pas de réponse du BMU.** La commande a peut-être été exécutée. Vérifiez sur l'écran du BMU. »
  - Lien perdu : « **Liaison perdue pendant la commande.** Résultat inconnu. Vérifiez sur l'écran du BMU. » À la reconnexion, une relecture ajoute « Après reconnexion, le BMU indique : Connectée », sans réécrire l'issue.
  - Code 1 : « Le BMU ne connaît pas cette batterie. »
  - Lien non authentifié : « Ce téléphone n'est plus appairé avec ce BMU », bouton « Appairer ».

### 5.2 Couper (OFF, 0x0030)

**Confirmation** : « **Couper la batterie 3 (Scene G) ?** BMU gocab. Elle restera coupée, même après un redémarrage du BMU, jusqu'à ce que quelqu'un la reconnecte. Pour couper à coup sûr, utilisez l'écran du BMU. » [Couper] [Annuler]
Ajout si c'est la **dernière connectée** : « **C'est la dernière batterie connectée : l'installation ne sera plus alimentée par le parc.** » Ajout sinon : « Les autres batteries prendront sa charge. »
« Garder coupée » : « **Garder la batterie 3 coupée ?** Elle ne se reconnectera plus seule. » [Garder coupée] [Annuler]. « Annuler la demande » : « **Annuler la connexion de la batterie 3 ?** Elle restera à l'arrêt. » [Arrêter] [Retour]

| Moment | Affichage |
|---|---|
| Pendant | « Coupure demandée… » |
| Accepté (0) | D'abord « Coupure acceptée, vérification… ». Puis, sur une lecture faite 2 s après au moins, si C2 est entièrement vrai et `off_unconfirmed` faux : « **Coupée, vérifiée à 14:32:09.** » Sinon : « **Coupure non confirmée.** Du courant passe encore, ou la mesure manque. Vérifiez sur l'écran du BMU. » |
| En attente (4) | N'existe pas pour un OFF. Reçu quand même : traité comme « pas de réponse » |
| Refusé (3) | « **Coupure NON confirmée.** Le BMU n'a pas pu la faire ou la vérifier. L'ordre peut encore s'exécuter. Utilisez l'écran du BMU. » |
| Délai dépassé | Texte commun, précédé de « Ne considérez pas la batterie comme coupée. » |
| Lien perdu | Idem |

### 5.3 Connecter (ON, 0x0030)

**Confirmation** : « **Connecter la batterie 3 (Scene G) ?** BMU gocab. Elle rejoindra le parc si sa tension est proche des autres. » [Connecter] [Annuler]
Si à recharger : « Elle est déchargée. La connecter permet de la recharger ; sans chargeur, elle sera coupée à nouveau. » Si une batterie est passante : « Attention : du courant passe déjà par la batterie 5 hors commande. »

| Moment | Affichage |
|---|---|
| Pendant | « Connexion demandée… » |
| Accepté (0) | « Acceptée, vérification… », puis, état relu à 0 ou 2 : « **Connectée à 14:32:09.** » Sinon : « Acceptée, mais le BMU indique : Coupée » |
| En attente (4) | « **En attente.** Aucune batterie n'est encore reliée : elles se connecteront ensemble, en 10 s environ. » Bouton « Annuler la demande ». Le résultat définitif remplace ce texte |
| Refusé (2) | Selon l'état lu : Erreur « à acquitter sur l'écran du BMU » ; Verrouillée « déverrouillez-la d'abord » avec le bouton ; surcharge « à acquitter sur l'écran du BMU » ; Écartée « réintégrez-la d'abord » ; sinon « Un verrou du BMU l'empêche. Voir l'écran du BMU » |
| Refusé (3) | « **Connexion refusée.** Le BMU ne dit pas pourquoi. » Puis « À vérifier », seulement ce que les données lues rendent plausible (liste ci-dessous) |
| Délai dépassé, lien perdu | Textes communs |

« À vérifier », jamais présenté comme la cause : écart de plus de 0,5 V avec les batteries connectées (les deux tensions sont affichées) ; coupée depuis moins de 10 s, réessayer ; pas de mesure ; tension hors limites ; cartes incohérentes ; verrous perdus ; coupure précédente non confirmée. Si rien n'est plausible : « Voir l'écran du BMU ».

### 5.4 Déverrouiller, réintégrer (0x0031, action 0)

**Confirmation** : « **Déverrouiller la batterie 3 (Scene G) ?** BMU gocab. Elle a été coupée trop souvent : cherchez la cause avant. **Elle peut se reconnecter seule aussitôt.** » [Déverrouiller] [Annuler]
Réintégrer : « **Réintégrer la batterie 3 ?** Le BMU n'arrivait pas à la refermer. Il va réessayer. » [Réintégrer] [Annuler]

| Moment | Affichage |
|---|---|
| Pendant | « Déverrouillage… » |
| Accepté (0) | Après relecture : « **Déverrouillée.** Le BMU indique : Coupée », puis l'état suit |
| En attente | N'existe pas : le verrou est levé ou non ; la reconnexion qui suit est un changement d'état ordinaire |
| Refusé (2) | « Cette batterie est en erreur : à acquitter sur l'écran du BMU. » |
| Refusé (3) | « **Verrou gardé.** La cause est encore présente (tension, courant ou capteur), ou le BMU n'a pas répondu à temps. » |
| Délai dépassé, lien perdu | Textes communs |

### 5.5 Tout déverrouiller (0x0031, action 1)

**Confirmation** : « **Déverrouiller 2 batteries ?** BMU gocab : 3 (Scene G), 12. Elles peuvent se reconnecter seules aussitôt. Les erreurs ne sont pas concernées. » [Déverrouiller] [Annuler]

| Moment | Affichage |
|---|---|
| Pendant | « Déverrouillage de 2 batteries… » |
| Accepté (0) | « **Plus aucune batterie verrouillée.** » après relecture |
| En attente | N'existe pas |
| Refusé (3) | « **1 batterie reste verrouillée : 12.** Sa cause est encore présente. » (d'après la relecture) |
| Délai dépassé, lien perdu | Textes communs |

### 5.6 Réinitialiser les verrous (0x0031, action 3)

**Confirmation** : « **Réinitialiser les verrous ?** BMU gocab. Le BMU a perdu sa mémoire des erreurs et des verrous. **Une batterie qui était en erreur peut se reconnecter sans avoir été vérifiée.** Les verrous perdus ne reviennent pas. Le parc va se remettre en service. » [Réinitialiser] [Annuler]

| Moment | Affichage |
|---|---|
| Pendant | « Réinitialisation… » |
| Accepté (0) | « **Verrous réinitialisés.** Surveillez les batteries qui se reconnectent. » |
| En attente | N'existe pas |
| Refusé (3) | « **Non réinitialisés.** La mémoire est déjà saine, ou elle ne peut pas être écrite. » Si l'alerte persiste : « La mémoire du BMU est peut-être en panne. » |
| Délai dépassé, lien perdu | Textes communs |

### 5.7 Confirmer une carte retirée (0x0031, action 2)

**Confirmation** : « **La carte 2 est-elle retirée ?** BMU gocab, batteries 5 à 8. **Confirmez seulement si vous l'avez débranchée vous-même.** Si elle est encore en place, ses batteries sont peut-être encore reliées. » [Carte retirée] [Annuler]. Plusieurs cartes perdues : une ligne et une confirmation par carte. La trame porte l'indice d'une voie de la carte.

| Moment | Affichage |
|---|---|
| Pendant | « Vérification de la carte 2… » |
| Accepté (0) | « **Carte 2 déclarée retirée.** » |
| En attente | N'existe pas |
| Refusé (3) | « **La carte 2 répond encore.** Elle n'est pas retirée, ou un de ses capteurs répond, ou le BMU n'a pas répondu à temps. » |
| Délai dépassé, lien perdu | Textes communs |

### 5.8 Mettre le parc en charge (0x0031, action 4)

Offerte s'il y a au moins une batterie en attente du seuil de retour, sans surcharge et avec une mémoire des verrous saine. C19 est levée côté firmware (action 4 commitée) ; la trame de référence reste à produire avant livraison.
**Confirmation** : « **Mettre le parc en charge ?** BMU gocab. **Branchez le chargeur avant.** 3 batteries déchargées se connecteront ensemble si leurs tensions sont proches : 2, 5, 9. Sans chargeur, elles seront coupées à nouveau. » [Mettre en charge] [Annuler]

| Moment | Affichage |
|---|---|
| Pendant | « Mise en charge demandée… » |
| Accepté (0, n voies) | « **Acceptée pour 3 batteries.** » puis le suivi relu : « Connectées : 2, 5. Encore coupée : 9. » Jamais « parc en charge ». Après 15 s, pour les coupées : « tension trop différente des autres, peut-être » |
| En attente | Pas de code dédié : le suivi ci-dessus en tient lieu |
| Refusé (2) | « Le parc est en surcharge : à acquitter sur l'écran du BMU. » |
| Refusé (3) | « **Refusée.** Aucune batterie n'est concernée, ou les verrous sont perdus, ou les cartes sont incohérentes. » |
| Délai dépassé, lien perdu | Textes communs |

Dans cette réponse, l'octet 1 est un **nombre de voies**. `last_cmd` valant 1 comme pour les autres actions de 0x0031, seule la règle « une commande à la fois » permet de l'attribuer.

### 5.9 Mesurer la résistance interne (service Batterie, 0x0038)

**Confirmation** : « **Mesurer la batterie 3 (Scene G) ?** BMU gocab. **Elle sera coupée 10 secondes au moins**, puis reconnectée. Les autres prendront sa charge. » [Mesurer] [Annuler]. La mesure de tout le parc n'est pas proposée : elle coupe les batteries l'une après l'autre, et le besoin B12 porte sur une batterie [reco].
Désactivée, avec la raison : moins de deux batteries connectées ; une batterie en erreur ou verrouillée ; une batterie passante ; celle-ci non connectée ; mesure demandée il y a moins de 10 s.

| Moment | Affichage |
|---|---|
| Pendant (envoi) | « Demande de mesure… » |
| Accepté | « **Mesure demandée.** » : l'écriture acceptée ne prouve pas que la mesure aura lieu |
| En attente | « Mesure en cours, jusqu'à 30 s. L'ancien résultat reste affiché, daté « avant ». » Puis « Nouveau résultat : 15,3 mΩ » |
| Refusé (0x0E) | « Une mesure est en cours ou trop récente. Réessayez dans 10 s. » |
| Mesure rejetée (`valide` = 0, tension non nulle) | « Mesure inutilisable : courant trop faible, sans doute. Il faut au moins 0,5 A. » |
| Délai dépassé (30 s) | « **Pas de nouveau résultat.** Le BMU a pu refuser la mesure, ou retrouver la même valeur. » |
| Lien perdu | « Liaison perdue pendant la mesure. La batterie doit se reconnecter seule ; vérifiez sur l'écran du BMU. » |

### 5.10 Renommer (service Contrôle, 0x0036)

**Confirmation** : « **Renommer la batterie 3 en « Scene G » ?** BMU gocab. Le nom change aussi sur l'écran du BMU et les autres téléphones. » [Renommer] [Annuler]

| Moment | Affichage |
|---|---|
| Pendant | « Enregistrement… » |
| Accepté | Seulement si le nom relu est identique : « **Nom enregistré.** » |
| En attente | N'existe pas |
| Refusé | Code non nul, erreur d'écriture, ou nom relu différent : « **Nom non enregistré par le BMU.** » |
| Délai dépassé, lien perdu | « Résultat inconnu. Le nom sera relu à la reconnexion. » |

### 5.11 Ce que l'application n'offre pas

| Action | Où | Ce que dit l'application |
|---|---|---|
| Acquitter une erreur | BMU, onglet Batt, batterie | « Une erreur se vérifie devant la batterie : l'acquittement se fait sur l'écran du BMU. » |
| Acquitter une surcharge du parc | BMU, Config > SECURITE | Même raison, avec le chemin |
| Couper une batterie passante | Sur place | « Ni le téléphone ni le BMU ne peuvent la couper. » |
| Tout couper | Aucune commande du firmware | Non proposé : seize OFF successifs donneraient une fausse impression d'arrêt d'urgence |
| Ouvrir l'appairage, oublier les téléphones | BMU, Config > SECURITE | Chemin donné dans E3 et E12 |
| Régler les seuils, le WiFi, MQTT, le nom du BMU | Nulle part ici | Seuils : « Fixés dans le BMU ». Le reste n'est pas mentionné |

---

## 6. Journal d'audit

### 6.1 Contenu d'une ligne

| Champ | Exemple | Note |
|---|---|---|
| Heure | 14:32:09, jour en titre | Heure du téléphone, fuseau enregistré |
| BMU | gocab | Plus un identifiant interne, pour deux BMU de même nom |
| Type | Commande, État, Alerte, Liaison | |
| Objet | Batterie 3, Scene G | Nom **au moment des faits** ; « Parc » ou « Carte 2 » sinon |
| Fait | Couper | |
| Issue | Coupée, vérifiée | Commandes seulement |
| Détail | Résultat 0, état 1, 26,1 V, 0,0 A | Au toucher de la ligne |

**Commandes** : inscrites **à l'envoi**, « Issue inconnue », puis complétées. Une application tuée entre-temps laisse donc une trace juste. Issues : exécutée et vérifiée, acceptée non vérifiée, en attente, refusée, sans réponse, liaison perdue. Une confirmation annulée n'est pas inscrite.
**Événements vus** : changement d'état d'une batterie avec sa cause, début et fin d'une alerte de parc, redémarrage du BMU, version changée, chargeur solaire apparu ou disparu, liaison établie ou perdue. À chaque liaison, une ligne « État à la connexion : 14 connectées, 1 verrouillée (3), 1 arrêt (8) ».
**Provenance** : un changement sans commande de ce téléphone porte « vu par ce téléphone », sans désigner d'auteur ; il peut venir de l'écran, d'un autre téléphone ou de la protection.
**Trous** : les périodes sans liaison et en arrière-plan apparaissent comme des coupures explicites : « non relié, rien n'a été observé ».

### 6.2 Filtres

Tout, Commandes, Alertes (alertes et états anormaux) dans le sélecteur ; BMU, batterie et période dans le menu « Filtre ». Un filtre actif se lit en clair : « Batterie 3, gocab · Tout afficher ».

### 6.3 Export

- **CSV** en UTF-8 avec BOM, séparateur point-virgule, pour s'ouvrir directement dans un tableur en français [reco]. Colonnes : date et heure ISO 8601 avec décalage, BMU, type, carte, batterie, nom, fait, issue, code du résultat, état, tension en mV, courant en mA, version du BMU.
- Une valeur non disponible est une cellule vide, jamais 0. Un nom commençant par `=`, `+`, `-` ou `@` est précédé d'une apostrophe, pour ne pas être lu comme une formule.
- L'export porte sur le filtre en cours et le dit : « Exporter 42 lignes ». Partage par la feuille système : AirDrop, Fichiers, mail. Nom : `journal-gocab-2026-12-25.csv`. Fichier temporaire supprimé après le partage.

### 6.4 Conservation et effacement

- Conservé sur ce téléphone jusqu'à effacement, dans la limite de 12 mois (hypothèse, question 5). La purge laisse une ligne : « Lignes antérieures au 25/12/2025 effacées ».
- Aucune ligne ne se supprime ou ne se modifie seule : ce serait contraire à l'audit.
- « Effacer le journal » est dans E12, pas dans E11 : « **Effacer 1 284 lignes ?** Exportez-les avant si vous en avez besoin. C'est définitif. » [Effacer] [Annuler]. Première ligne du nouveau journal : « Journal effacé le … ».
- Oublier un BMU ne touche pas au journal.

---

## 7. Écrans secondaires

### 7.1 Batterie (E6), sous la commande

**Courbe depuis la connexion.** Deux graphiques empilés sur la même échelle de temps, tension puis courant ; pas de double axe. Titre : « Depuis 14:02 ». Mention permanente : « **Le BMU n'enregistre pas d'historique : rien n'existe avant la connexion de ce téléphone.** » Une liaison perdue ou un passage en arrière-plan laisse un trou, jamais un trait. Coupures haute et basse en lignes fines étiquetées, si le BMU les publie. Moins de deux points : « La courbe commence. » Gardée en mémoire tant que l'application tourne sur le même BMU, puis perdue ; au-delà de 2 h, les points anciens sont regroupés en gardant minimum et maximum [reco].

**Détails techniques** (groupe repliable, fermé par défaut) :

| Ligne | Affichage | Non disponible |
|---|---|---|
| Déchargé / rechargé | « 12,4 Ah / 3,1 Ah depuis le démarrage du BMU » | État illisible : « Non disponible » |
| Reconnexions comptées | « 3 » et « Verrouillée au-delà de la limite du BMU » | 0xFF : « Non disponible » |
| Dernière coupure | Libellé 4.5 | « Aucune depuis le démarrage du BMU » |
| Résistance interne | « 15,3 mΩ (totale 18,5 mΩ), à 4,1 A » et « Mesurer » | « Jamais mesurée » ou « Mesure inutilisable » |
| Santé estimée (SOH) | « 92 % » et, sur la ligne, « **estimation non validée** » | « Non disponible » et la raison |
| Emplacement | « Carte 1, voie 3 » | |
| Code d'état | « 4 LOCKED » | |

**SOH.** Texte sous la valeur : « Calculé par un modèle qui n'a pas été vérifié sur de vraies batteries. Ne remplacez pas une batterie sur ce seul chiffre. » Ni couleur, ni jauge, ni seuil, ni présence dans la grille. Non disponible : « Il faut environ une minute de mesures avec un courant qui varie. » La résistance interne n'a pas de date dans le BMU : l'application n'en donne une que pour une mesure qu'elle a vue changer.

**Renommage** : bouton « Nom » en haut, ouvre E7.

### 7.2 Solaire, système, application

E8, E9, E10 et E12, décrits en partie 3. Unités : V et A à une décimale, sauf la tension d'une batterie dans E6, à deux décimales (« 26,12 V »), utile pour comparer à l'écart de 0,5 V. Virgule décimale.

---

## 8. Accessibilité et robustesse

### 8.1 Réponses communes (K)

| N° | Contrôle | Réponse commune |
|---|---|---|
| K1 | Très grandes tailles (AX5) | Styles de texte système ; tout défile ; libellé au-dessus de la valeur ; aucune troncature, retour à la ligne [H typography] |
| K2 | Cibles | 44 × 44 pt au moins ; environ 12 pt entre éléments à fond, 24 pt sans fond [H buttons, H accessibility] |
| K3 | Gestes | Chaque glissement double un bouton visible [W 2.5.7] ; aucun appui long |
| K4 | VoiceOver | Titre unique, sections en titres, éléments groupés, changements annoncés [H voiceover] |
| K5 | Contraste | 4,5:1 pour le texte, 3:1 pour symboles et contours, en clair et en sombre [W 1.4.3, W 1.4.11] |
| K6 | Réduire les animations | Fondu à la place des déplacements ; aucune information par le mouvement [H motion] |
| K7 | Une main | Action principale au milieu ou en bas [H designing-for-ios] |
| K8 | Clavier | Seulement E7 et la fenêtre de code d'iOS |
| K9 | Retour d'arrière-plan | Valeurs grisées, « Relecture… », commandes désactivées jusqu'à la première lecture complète |
| K10 | Lien profond, notification | Il n'y en a pas : l'ouverture se fait toujours par l'icône |

### 8.2 Dynamic Type sur la grille

| Taille | 16 batteries | Contenu |
|---|---|---|
| Jusqu'à L (standard) | 4 colonnes | Complet |
| XL à XXXL | 2 colonnes, blocs par carte | Complet |
| AX1 à AX5 | 1 colonne, en liste, titre « Carte 1 » | État en entier, V et A sur leur ligne |

La bascule suit la place réelle : si « Coupure non confirmée » ne tient pas sur trois lignes dans la case, on réduit le nombre de colonnes. À une colonne, seize lignes ne tiennent plus à l'écran : le résumé et « À voir » restent en tête et gardent la vue d'ensemble. En 4 colonnes, « Coupure non confirmée » s'écrit « Non confirmée » ; le libellé entier est dans E6 et pour VoiceOver.

### 8.3 VoiceOver

- **Case** : « Batterie 3, Scene G. Verrouillée. Coupée trop souvent. 26,1 volts, 0 ampère. Bouton. » L'état précède les valeurs.
- **Courant** : « décharge de 4,2 ampères », jamais « flèche bas ».
- **Sans mesure** : « Batterie 14. Pas de mesure. »
- **Données anciennes** : préfixe « Il y a 40 secondes : ».
- **Annonces** : début et fin d'une alerte de parc, issue d'une commande, perte et retour du lien. Pas les variations de valeur.
- **Rotor** : titres « Carte 1 » à « Carte 4 ».
- **Graphique** : description courte, « Tension entre 25,9 et 26,8 volts depuis 14 h 02 ».
- **Contrôle vocal** : noms des boutons identiques au texte affiché ; numéro de batterie prononçable (« Toucher Batterie 3 »).

### 8.4 Couleur, nuit, plein soleil

| Groupe | Fond | Symbole et mot |
|---|---|---|
| Normal (Connectée) | Aucun | Coche, vert système |
| Voulu ou transitoire (Arrêt, En attente, Reconnexion) | Gris léger | Symbole propre, texte principal |
| À voir (Verrouillée, Écartée, à recharger, capteur muet) | Orange pâle et contour | Symbole propre |
| Grave (Erreur, Passante, Coupure non confirmée) | Plein, rouge système foncé | Symbole et texte blancs |
| Ancien, sans mesure | Aucun, contour en tirets | Gris |

- Chaque état a une **forme différente** : on les distingue en niveaux de gris. À contrôler avec le filtre Niveaux de gris d'iOS.
- **Clair et sombre suivent le système** ; le sombre n'est plus forcé. En plein soleil, le mode clair est le plus lisible [reco] : À propos le conseille en une phrase. Le contraste élevé d'iOS a ses propres variantes de couleurs.
- Pas de graisse fine, pas de texte sous 11 pt [H typography]. Les ampères d'une case sont en style « caption », non en « caption 2 » [reco].
- Pas de fond translucide sous les valeurs ; le verre reste aux barres [H materials].

### 8.5 Orientation, iPad, textes longs

- **Portrait d'abord, paysage accepté** : tout défile. La grille garde 4 colonnes en paysage. Raison : un téléphone posé près de l'armoire, et [W 1.3.4] déconseille de bloquer l'orientation (critère cité de mémoire, absent de la source relue).
- **iPad toléré, non visé** : en mode compatible iPhone, sans mise en page propre ni essai.
- **Textes longs** : le nom du BMU (32 caractères) passe sur deux lignes ; un nom de batterie (8) sur deux lignes dans une case. Un nom par défaut (« B3 ») n'est pas répété à côté du numéro.
- **Écran allumé** : l'application n'empêche pas la mise en veille [reco].

### 8.6 Éléments hors motifs documentés

| Élément | Pourquoi | Équivalent |
|---|---|---|
| Ligne de liaison sous le titre | Aucun composant standard ne porte un état permanent commun aux onglets ; C8 et B15 l'exigent. Contenu fixe sous la barre de navigation | Bouton ordinaire, lu par VoiceOver |
| Bandeau d'alerte du parc | Une alerte système interromprait à chaque retour de la cause ; un état se dit à côté de ce qu'il concerne [H feedback] | Bouton ordinaire vers E5 |

Pas de bouton flottant, pas de geste inventé.

### 8.7 Essais sur appareil, moins d'une minute chacun

| Écran | Faire | Voir | Échec si |
|---|---|---|---|
| E1 | Refuser le Bluetooth | Explication et « Ouvrir Réglages » | Écran vide ou recherche sans fin |
| E2 | Éteindre un BMU listé | « Hors de portée » en 10 s environ, sans saut de ligne | La liste se réordonne |
| E3 | Saisir un code faux | La question « Que voit-on ? » puis le bon geste | Reconnexions en boucle |
| E4 | 16 batteries, filtre Niveaux de gris, à bout de bras | Les batteries à voir se repèrent en 3 s | Deux états confondus |
| E4 | Texte en AX5 | Une colonne, aucun mot coupé | Troncature |
| E5 | Mémoire saine, ouvrir la feuille | Réinitialiser inactif, avec la raison | Bouton actif ou absent |
| E6 | Couper, puis Bluetooth coupé aussitôt | « Résultat inconnu », en 15 s au plus | « Coupée » |
| E6 | Ouvrir une batterie en Erreur | Chemin sur le BMU, aucun bouton | Tout bouton d'acquittement |
| E7 | Taper « Scène Gauche » | « Scene Ga », limite dite | Nom tronqué sans le dire |
| E8 | Débrancher le chargeur | « Aucun chargeur » en 20 s | « 0 W » |
| E9 | Redémarrer le BMU | Durée repartie de zéro | Ancienne durée |
| E10 | Sans clé enregistrée | « Données protégées » | Des zéros |
| E11 | Exporter, ouvrir dans un tableur | Colonnes et accents justes | Tout dans une colonne |
| E12 | Oublier le BMU | Retour à E2, journal gardé | Journal perdu |

---

## 9. Couverture

### 9.1 Besoins

| Besoin | Écran | Élément |
|---|---|---|
| B1 État, tension, courant de chaque batterie | E4 | Grille, résumé |
| B2 Reviendra seule, téléphone ou BMU | E6, E4, E5 | Phrase d'explication, tables 4.4 à 4.7. **Dépend de [à venir]** |
| B3 ON ou OFF | E6 | Connecter, Couper |
| B4 Issue de la commande | E6, E5 | Partie 5 |
| B5 Lever un ou tous les verrous | E6, E5 | Déverrouiller, Tout déverrouiller |
| B6 Verrous perdus, carte retirée | E5 | Deux actions. **Dépend de [à venir]** |
| B7 Mise en charge | E5 | Mettre le parc en charge |
| B8 Voie passante | E4, E5, E6 | Bandeau en tête, batteries nommées |
| B9 Appairage guidé | E1, E2, E3 | Trois étapes, « Que voit-on ? » |
| B10 Solaire | E8, E10 | État, puissance, production |
| B11 Boîtier | E9 | Cartes, durée, version, mémoire |
| B12 Résistance interne | E6 | Détails, Mesurer |
| B13 SOH | E6 | Ligne avec réserve |
| B14 Relire | E11 | Journal, export |
| B15 Bon BMU | E2, ligne de liaison | Nom permanent, nom dans chaque confirmation |
| B16 Lien et âge | Tous | Ligne de liaison, valeurs grisées |
| B17 Noms | E4, E6, E7 | Nom à côté du numéro |

Aucun besoin sans écran.

### 9.2 Contraintes

| Contrainte | Réponse |
|---|---|
| C1, C6 Pas d'état supposé | 5.1, 5.2 : état relu seulement |
| C2 Preuve de coupure | 5.2, renforcée par `off_unconfirmed` |
| C3 Courant sur une voie dite coupée | 4.3, 4.4 « Coupure non confirmée » |
| C4 Acquittements | 5.11 ; aucun bouton dans E4, E5, E6 |
| C5 Écran du BMU, moyen sûr | E6, confirmation 5.2, ligne de liaison 2.2 |
| C7 Non disponible | États de chaque écran, 7.1, export 6.3 |
| C8 Âge des données | 2.2 |
| C9 Pas de surveillance | E1, bas de E4, E12, trous du journal |
| C10 Pas de seuil dans l'application | 4.2 ; les seuils publiés sont affichés, sans couleur |
| C11 Rien de fictif | 2.4, états vides ; pas de mode de démonstration |
| C12 SOH sans verdict | 7.1 |
| C13 Écritures permises | Partie 5 : 0x0030 ; 0x0031, actions 0 à 4 ; 0x0038 Batterie ; 0x0036. Nom du BMU (0x0038 Contrôle) jamais écrit |
| C14 Une commande à la fois | 5.1, **avec une exception pour OFF** |
| C15 Attribution du résultat | 5.1, 5.8 |
| C16 Une seconde entre deux ON | 5.1 |
| C17 Confirmation | Toutes les commandes de la partie 5 |
| C18 Service et caractéristique | Sans effet à l'écran ; à la charge du développeur |
| C19 Mise en charge | 5.8 ; reste la trame de référence |
| C20 iOS 17 | Composants standard d'iOS 17 ; rendu à vérifier aussi sur iOS 27 |
| C21, C22 Fonctions retirées | Absentes de la navigation |
| C23 Décodeur unique et tests | Hors écrans ; à la charge du développeur |
| C24 Français | Tous les textes |
| C25 Mots du BMU | 4.4 ; écarts : « Coupure non confirmée », « Pas de mesure », « Coupée, à recharger ». Les chemins citent le texte exact de l'écran, sans accents |
| C26 Nuit, soleil, texte agrandi | Partie 8 |

### 9.3 Non couvert, ou couvert en partie

- **Alerte hors de l'application** : exclue par décision ; dite à l'écran.
- **Cause exacte d'un refus** : le firmware rend un seul code 3 (question 1).
- **Raison exacte d'un échec d'appairage** : non publiée ; contournée par « Que voit-on ? » (question 2).
- **Température ambiante** : publiée seulement dans le service SmartShunt émulé ; non affichée, aucun besoin ne la demande.
- **Arrêt de tout le parc** : aucune commande du firmware, aucun besoin exprimé.

---

## 10. Questions et hypothèses

### 10.1 Questions pour le propriétaire

1. **Le firmware peut-il donner la cause d'un refus de connexion ?** Aujourd'hui un seul code couvre l'écart de tension, le délai de 10 s, la mesure absente et les cartes incohérentes. *Bloque* : « refusé, avec la cause en clair » (5.3). Recommandé : oui, dans la caractéristique « état du parc ». Sans cela, l'application liste des points à vérifier.
2. **« État du parc » peut-il aussi publier la fenêtre d'appairage** (ouverte, temps restant, échecs, nombre d'appareils) ? La lecture est possible avant l'appairage. *Bloque* : un message d'échec direct au lieu de la question « Que voit-on ? » (2.5). Recommandé : oui.
3. **Combien de techniciens utiliseront un même BMU ?** Trois téléphones au plus, et libérer une place oblige à réappairer les trois. *Bloque* : le texte « table pleine », et peut-être la limite du firmware.
4. **Chaque BMU livré a-t-il son propre nom Bluetooth ?** Il est fixé à la compilation ; deux boîtiers compilés sans le changer sont identiques dans la liste. *Bloque* : la sûreté du choix du BMU (E2). Recommandé : un nom par boîtier, écrit aussi sur le boîtier.
5. **Combien de temps garder le journal ?** *Bloque* : le stockage et la purge (6.4). Recommandé : 12 mois.

### 10.2 Hypothèses

- La caractéristique « état du parc » donnera, par voie : `off_unconfirmed`, `close_blocked`, cause de coupure, cause d'ERROR, arrêt opérateur, attente du seuil de retour, ON en attente ; pour le parc : surcharge et voie la plus chargée, mémoire des verrous, cartes perdues, fermetures suspendues, chimie, seuils. Toute donnée absente s'affiche « non disponible ».
- Un courant positif est une décharge. Le sens reste à vérifier au banc : s'il est faux, les flèches sont inversées partout.
- OFF pendant un ON en attente est accepté : le firmware annule alors la demande de la même voie (`bmu_protection_web_switch`). Pour une autre voie, le résultat du OFF et celui de l'attente partagent 0x0033 ; ils sont distingués par l'indice. À couvrir par un test.
- « Réintégrer » est permis par BLE au même titre que la levée de LOCKED : même trame.
- Les cadences sont celles du cadrage : 2 s pour les batteries et l'état du parc, 10 s pour le solaire et le système. La durée d'un tour complet à 16 batteries n'est pas établie ; « données anciennes » peut demander un ajustement.
- Les chemins cités sur l'écran du BMU sont ceux de `7d3e769` ; s'ils changent, les textes de E3, E5, E6 et 2.5 changent aussi.
- Le propriétaire fait les essais sur iPhone et sur carte.
