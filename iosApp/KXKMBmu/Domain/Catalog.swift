import Foundation

/// Words, explanations and possible actions for every firmware state, from the
/// screen specification, part 4. Screens take their texts here.
enum Catalog {
    enum Severity: Sendable { case normal, transient, attention, critical, unavailable }

    /// What the phone may offer. There is no acknowledge: ERROR and fleet
    /// overload are acknowledged on the BMU screen only.
    enum PhoneAction: Sendable { case cut, connect, keepCut, cancelOn, cutAgain, unlock, reintegrate, chargeFleet }

    struct StateText: Sendable {
        let label: String
        let explanation: String
        /// SF Symbols name.
        let symbol: String
        let severity: Severity
        /// First one is the main button.
        let actions: [PhoneAction]
        let bmuHint: String?
        /// Listed in "À voir" (4.2).
        let needsAttention: Bool
    }

    /// `returnMv` is the threshold published by the BMU, never a constant.
    static func state(_ kind: ChannelKind, returnMv: UInt16? = nil) -> StateText {
        switch kind {
        case .reading:
            StateText(label: "Lecture…", explanation: "État pas encore lu.", symbol: "ellipsis.circle",
                      severity: .unavailable, actions: [], bmuHint: nil, needsAttention: false)
        case .cutUnconfirmed:
            StateText(label: "Coupure non confirmée",
                      explanation: "La coupure n'a pas pu être vérifiée. La batterie est peut-être encore reliée.",
                      symbol: "exclamationmark.triangle.fill", severity: .critical, actions: [.cutAgain],
                      bmuHint: "Vérifier l'état ; isoler la batterie si besoin", needsAttention: true)
        case .error:
            StateText(label: "Erreur", explanation: "Défaut grave : le BMU la garde coupée jusqu'à un acquittement sur place.",
                      symbol: "xmark.octagon.fill", severity: .critical, actions: [],
                      bmuHint: "Batt > batterie > Acquitter, une fois la cause disparue", needsAttention: true)
        case .locked:
            StateText(label: "Verrouillée", explanation: "Coupée trop souvent. Elle ne reviendra pas seule.",
                      symbol: "lock.fill", severity: .attention, actions: [.unlock], bmuHint: "Ou là-bas : Deverrouiller",
                      needsAttention: true)
        case .stray:
            StateText(label: "Passante",
                      explanation: "Du courant passe alors que le BMU a coupé. Ni le téléphone ni le BMU ne peuvent la couper.",
                      symbol: "bolt.trianglebadge.exclamationmark.fill", severity: .critical, actions: [],
                      bmuHint: "Vérifier le cavalier de la carte. Ne pas le retirer en charge", needsAttention: true)
        case .setAside:
            StateText(label: "Écartée", explanation: "Le BMU n'a pas réussi à la refermer et ne l'essaie plus.",
                      symbol: "minus.circle", severity: .attention, actions: [.reintegrate, .keepCut],
                      bmuHint: "Ou là-bas : Reintegrer", needsAttention: true)
        case .sensorSilent:
            StateText(label: "Coupée",
                      explanation: "Le capteur ou la carte ne répond plus. Elle reviendra seule si la réponse revient.",
                      symbol: "circle.slash", severity: .attention, actions: [.keepCut], bmuHint: "Vérifier la carte",
                      needsAttention: true)
        case .unknownState:
            StateText(label: "État inconnu", explanation: "Le BMU envoie un état que l'application ne connaît pas.",
                      symbol: "questionmark.circle", severity: .attention, actions: [.cut], bmuHint: "Lire l'état",
                      needsAttention: true)
        case .noMeasurement:
            StateText(label: "Pas de mesure", explanation: "Emplacement vide ou capteur muet.", symbol: "minus",
                      severity: .unavailable, actions: [.cut], bmuHint: "Vérifier la carte", needsAttention: false)
        case .operatorStop:
            StateText(label: "Arrêt", explanation: "Arrêtée à la demande de quelqu'un. Reste arrêtée, même si le BMU redémarre.",
                      symbol: "power", severity: .transient, actions: [.connect], bmuHint: nil, needsAttention: false)
        case .onPending:
            StateText(label: "En attente", explanation: "La connexion est demandée. Elle se fera avec les autres, en 10 s environ.",
                      symbol: "hourglass", severity: .transient, actions: [.cancelOn], bmuHint: nil, needsAttention: false)
        case .connected:
            StateText(label: "Connectée", explanation: "La batterie est reliée au parc.", symbol: "checkmark.circle.fill",
                      severity: .normal, actions: [.cut], bmuHint: nil, needsAttention: false)
        case .reconnecting:
            StateText(label: "Reconnexion", explanation: "Le BMU vient de la refermer et vérifie.",
                      symbol: "arrow.triangle.2.circlepath", severity: .transient, actions: [.cut], bmuHint: nil,
                      needsAttention: false)
        case .waitingRecharge:
            StateText(label: "Coupée, à recharger",
                      explanation: "Déchargée. Elle reviendra seule au-dessus "
                          + (returnMv.map { "de \(volts($0))." } ?? "du seuil de retour."),
                      symbol: "battery.25percent", severity: .attention, actions: [.connect, .chargeFleet],
                      bmuHint: nil, needsAttention: true)
        case .returnSuspended:
            StateText(label: "Coupée, retour suspendu",
                      explanation: "Une autre batterie est passante : plus rien ne se referme seul.",
                      symbol: "pause.circle", severity: .attention, actions: [.connect],
                      bmuHint: "Traiter la batterie passante", needsAttention: false)
        case .cut:
            StateText(label: "Coupée", explanation: "La batterie est séparée du parc.", symbol: "circle.slash",
                      severity: .transient, actions: [.connect, .keepCut], bmuHint: nil, needsAttention: false)
        }
    }

    private static func volts(_ millivolts: UInt16) -> String {
        (Double(millivolts) / 1000).formatted(.number.precision(.fractionLength(1)).locale(Locale(identifier: "fr_FR"))) + " V"
    }

    /// Label with both words when two states matter: "Erreur, passante",
    /// "Verrouillée, coupure non confirmée".
    static func label(for status: ChannelStatus) -> String {
        var label = state(status.kind).label
        if status.kind == .cutUnconfirmed {
            let latched: ChannelKind? = switch ChannelState(status.rawState) {
            case .error: .error
            case .locked: .locked
            default: nil
            }
            if let latched { label = state(latched).label + ", " + label.lowercased() }
        }
        let qualified: [ChannelKind] = [.error, .locked, .cutUnconfirmed]
        return status.isStray && qualified.contains(status.kind) ? label + ", passante" : label
    }

    /// A stray channel that is also set aside keeps "Réintégrer", as on the BMU.
    static func actions(for status: ChannelStatus) -> [PhoneAction] {
        if status.kind == .stray && status.isSetAside { return [.reintegrate] }
        return state(status.kind).actions
    }

    // MARK: - Causes (4.5, 4.6)

    struct CauseText: Sendable {
        let label: String
        let explanation: String
        /// nil: not established.
        let returnsAlone: Bool?
        let phoneAction: PhoneAction?
        let bmuHint: String?
    }

    static func cut(_ cause: CutCause) -> CauseText {
        func text(_ l: String, _ e: String, _ r: Bool?, _ a: PhoneAction?, _ b: String? = nil) -> CauseText {
            CauseText(label: l, explanation: e, returnsAlone: r, phoneAction: a, bmuHint: b)
        }
        switch cause {
        case .none: return text("Pas de cause connue", "Aucune coupure depuis le démarrage du BMU.", true, .connect)
        case .undervoltage: return text("Trop déchargée", "Tension passée sous la coupure basse.", true, .connect)
        case .overvoltage:
            return text("Tension trop haute", "Tension passée au-dessus de la coupure haute, souvent en fin de charge.",
                        true, .keepCut, "Vérifier le chargeur")
        case .overcurrent: return text("Trop de courant", "Trop de courant sur cette batterie.", true, .keepCut, "Réduire la charge")
        case .voltageJump:
            return text("Tension instable", "La tension a changé trop brusquement.", true, .keepCut, "Vérifier les connexions")
        case .imbalance:
            return text("Trop différente des autres", "Sa tension s'écarte trop du reste du parc.", true, .keepCut)
        case .sensorChanged:
            return text("Capteur muet", "La mesure de cette batterie a disparu ou la carte a changé.", true, .keepCut,
                        "Vérifier la carte")
        case .hotplugHold:
            return text("Carte ou capteur muet", "Le BMU la garde coupée tant que la carte ne répond pas.", true, .keepCut,
                        "Vérifier la carte")
        case .topology:
            return text("Cartes incohérentes", "Le BMU ne retrouve pas ses cartes au complet.", true, nil, "Vérifier les cartes")
        case .operatorRequest:
            return text("Arrêtée par l'opérateur", "Coupure demandée depuis un téléphone ou l'écran.", false, .connect)
        case .fleetOverload:
            return text("Surcharge du parc", "Le parc entier a été ouvert.", false, nil,
                        "Config > SECURITE > Acquitter surcharge parc")
        case .tooManyCuts:
            return text("Coupée trop souvent", "Trop de coupures de suite.", false, .unlock, "Chercher la cause")
        case .closeNotConfirmed:
            return text("Connexion non confirmée", "Le BMU l'a refermée sans pouvoir le vérifier.", true, nil,
                        "Vérifier la carte")
        case .rintMeasurement:
            return text("Mesure en cours", "Coupée quelques secondes pour mesurer sa résistance.", true, nil)
        case .unknown(let code):
            return text("Cause inconnue (\(code))", "L'application ne connaît pas ce code.", nil, nil, "Lire la cause")
        }
    }

    /// Cause of an ERROR latch. No phone action, ever.
    static func errorCause(_ cause: CutCause) -> CauseText {
        let (label, explanation, hint): (String, String, String) = switch cause {
        case .overvoltage:
            ("Erreur : tension trop haute", "Restée trop haute environ une seconde, ou très au-dessus de la limite.",
             "Vérifier le chargeur, puis Acquitter")
        case .overcurrent:
            ("Erreur : courant dangereux", "Courant très au-dessus de la limite.",
             "Chercher un court-circuit ou une charge trop forte, puis Acquitter")
        case .none:
            ("Erreur, cause oubliée", "Le BMU a redémarré depuis : il garde l'erreur, pas sa cause.",
             "Vérifier la batterie, puis Acquitter")
        default:
            ("Erreur : \(cut(cause).label)", cut(cause).explanation, "Acquitter une fois la cause disparue")
        }
        return CauseText(label: label, explanation: explanation, returnsAlone: false, phoneAction: nil, bmuHint: hint)
    }

    // MARK: - Park alerts (4.7)

    struct AlertText: Sendable {
        let title: String
        let explanation: String
        let phoneAction: PhoneAction?
        let bmuHint: String
    }

    static func alert(_ alert: ParkAlert) -> AlertText {
        func list(_ channels: [Int]) -> String { channels.map { String($0 + 1) }.joined(separator: ", ") }
        switch alert {
        case .strayConduction(let channels):
            return AlertText(title: "Courant hors commande",
                             explanation: "Du courant passe par les batteries \(list(channels)) alors que le BMU les a coupées. "
                                 + "Tant que cela dure, aucune batterie ne se reconnecte seule.",
                             phoneAction: nil, bmuHint: "Vérifier le cavalier J3 ; ne pas le retirer en charge")
        case .fleetOverload(let worst):
            return AlertText(title: "Surcharge du parc",
                             explanation: "Trop de courant pour les batteries restantes : le BMU a tout ouvert. La plus chargée : "
                                 + (worst.map { "batterie \($0 + 1)." } ?? "non connue."),
                             phoneAction: nil, bmuHint: "Réduire la charge, puis Config > SECURITE > Acquitter surcharge parc")
        case .cutUnconfirmed(let channels):
            return AlertText(title: "Coupure non confirmée",
                             explanation: "Batterie \(list(channels)) : peut-être encore reliée.", phoneAction: .cutAgain,
                             bmuHint: "Vérifier")
        case .latchStoreLost:
            return AlertText(title: "Verrous perdus",
                             explanation: "Le BMU ne relit plus sa mémoire des erreurs et verrous. Rien ne se ferme tant que ce n'est pas réglé.",
                             phoneAction: nil, bmuHint: "Ou là-bas : Reinitialiser les verrous")
        case .boardRemovalPending(let boards):
            return AlertText(title: "Carte \(boards.map { String($0 + 1) }.joined(separator: ", ")) perdue",
                             explanation: "La carte ne répond plus et ses batteries sont peut-être encore reliées.",
                             phoneAction: nil, bmuHint: "Ou là-bas : Confirmer carte retiree")
        case .topologyInconsistent:
            return AlertText(title: "Cartes incohérentes", explanation: "Une carte ne répond pas complètement. Rien ne se ferme.",
                             phoneAction: nil, bmuHint: "Vérifier les cartes")
        }
    }

    static func chemistry(_ chemistry: Chemistry) -> String {
        switch chemistry {
        case .liIon7S: "Li-ion 7S"
        case .liFePO4x8S: "LiFePO4 8S"
        case .unknown(let code): "Chimie inconnue (\(code))"
        }
    }

    /// Solar charger state (E8): short word and explanation.
    static func charge(_ state: ChargeState) -> (label: String, explanation: String) {
        switch state {
        case .off: ("À l'arrêt", "Le chargeur ne charge pas")
        case .fault: ("En défaut", "Voir le code d'erreur et le chargeur")
        case .bulk: ("En charge", "Puissance maximale (bulk)")
        case .absorption: ("En charge", "Fin de charge (absorption)")
        case .float: ("Charge terminée", "Maintien (float)")
        case .equalize: ("Égalisation", "")
        case .starting: ("Démarrage", "")
        case .externalControl: ("Commande externe", "")
        case .unknown(let code): ("État inconnu (\(code))", "")
        }
    }

    // MARK: - Commands

    /// Cause of a refusal (0x003E) in plain words.
    static func refusal(_ cause: RefusalCause) -> String {
        switch cause {
        case .none: "Le BMU ne dit pas pourquoi."
        case .channelInError: "Batterie en erreur : à acquitter sur l'écran du BMU."
        case .channelLocked: "Batterie verrouillée : déverrouillez-la d'abord."
        case .fleetOverload: "Parc en surcharge : à acquitter sur l'écran du BMU."
        case .latchStoreLost: "Verrous perdus : rien ne se ferme."
        case .topologyInvalid: "Cartes incohérentes, ou batterie absente."
        case .voltageOutOfRange: "Tension hors des limites."
        case .busGap: "Tension trop différente de celle des batteries connectées."
        case .reconnectDelay: "Coupée trop récemment : réessayez dans quelques secondes."
        case .setAside: "Batterie écartée : réintégrez-la d'abord."
        case .hotplugHold: "Carte ou capteur muet."
        case .rintRunning: "Mesure de résistance en cours sur cette batterie."
        case .strayConduction: "Une batterie conduit hors commande."
        case .onRateLimit: "Commandes trop rapprochées : réessayez."
        case .nothingConcerned: "Rien à faire : aucune batterie ou carte n'est concernée."
        case .unspecified: "Le BMU n'a pas pu exécuter la commande, sans cause connue."
        case .currentOutOfRange: "Courant hors des limites."
        case .invalidRequest: "Demande non reconnue par le BMU."
        case .unknown(let code): "Cause inconnue (\(code))."
        }
    }

    /// Verb of a command, as written in the journal and the confirmation.
    static func verb(_ command: BMUCommand) -> String {
        switch command {
        case .switchOn: "Connecter"
        case .switchOff: "Couper"
        case .unlock: "Déverrouiller"
        case .unlockAll: "Tout déverrouiller"
        case .confirmBoardRemoved: "Confirmer la carte retirée"
        case .resetLatchStore: "Réinitialiser les verrous"
        case .chargeFleet: "Mettre le parc en charge"
        case .measureRint: "Mesurer la résistance"
        case .rename(_, let label): "Renommer en « \(label) »"
        }
    }

    /// Short issue of a command. A cut is never said done unless verified.
    static func outcome(_ record: CommandRecord) -> String {
        let isCut = if case .switchOff = record.command { true } else { false }
        let why = record.refusalCause.map { " " + refusal($0) } ?? ""
        switch record.phase {
        case .sending, .awaitingResult: return "Issue inconnue"
        case .pending: return "En attente"
        case .verifying: return isCut ? "Coupure acceptée, vérification…" : "Acceptée, vérification…"
        case .finished(let outcome):
            switch outcome {
            case .verified:
                if isCut { return "Coupée, vérifiée" }
                if case .switchOn = record.command { return "Connectée, vérifiée" }
                return "Faite, vérifiée"
            case .acceptedNotVerified: return "Acceptée, non vérifiée"
            case .cutNotConfirmed: return "Coupure non confirmée"
            case .acceptedForChannels(let n): return "Acceptée pour \(n) batterie(s)"
            case .refused: return (isCut ? "Coupure non confirmée : refusée." : "Refusée.") + why
            case .notSaved: return "Nom non enregistré par le BMU"
            case .noResponse: return isCut ? "Sans réponse : coupure non confirmée" : "Sans réponse"
            case .linkLost: return "Liaison perdue : résultat inconnu"
            case .writeFailed(.notPaired): return "Non envoyée : téléphone non appairé"
            case .writeFailed(.att(let code)): return code == 0x0E ? "Refusée : mesure en cours ou trop récente" : "Refusée (erreur \(code))"
            case .writeFailed: return isCut ? "Envoi en échec : coupure non confirmée" : "Envoi en échec"
            case .superseded: return "Remplacée par une coupure"
            case .measured: return "Nouvelle mesure reçue"
            case .measurementRejected: return "Mesure inutilisable"
            case .noNewMeasurement: return "Pas de nouveau résultat"
            }
        }
    }
}
