import SwiftUI

/// Placeholder until the screens exist: lists the decoded state.
struct ProvisionalView: View {
    let session: BMUSession

    var body: some View {
        List {
            if KXKMBmuApp.isSimulated {
                Text("Données simulées : aucun BMU réel.").bold()
            }
            Section("Liaison") {
                Text(phaseText)
                if let name = session.state.deviceName?.value { LabeledContent("BMU", value: name) }
                if let version = session.state.firmwareVersion?.value { LabeledContent("Version", value: version) }
                if session.auditFailed { Text("Les commandes ne sont plus inscrites au journal") }
            }
            if session.phase != .ready {
                Section("BMU à portée") {
                    ForEach(session.discovered) { found in
                        Button(found.name) { session.connect(to: KnownBMU(id: found.id, name: found.name)) }
                    }
                    Button("Chercher à nouveau") { session.startScan() }
                }
            }
            Section("Alertes du parc") {
                if !session.state.alertsAvailable {
                    Text("Alertes du parc non disponibles.")
                } else if session.state.alerts.isEmpty {
                    Text("Aucune alerte signalée par le BMU.")
                }
                ForEach(session.state.alerts, id: \.self) { Text(Catalog.alert($0).title) }
            }
            Section("Batteries") {
                ForEach(0..<session.state.channelCount, id: \.self) { channel in
                    row(channel)
                }
            }
        }
    }

    private func row(_ channel: Int) -> some View {
        let status = session.state.status(of: channel)
        let text = Catalog.state(status.kind)
        return VStack(alignment: .leading) {
            Label("Batterie \(channel + 1) \(session.state.label(of: channel) ?? "") : \(Catalog.label(for: status))",
                  systemImage: text.symbol)
            Text("\(value(status.voltageMv, unit: "V")) · \(value(status.currentMa, unit: "A"))")
                .font(.caption)
                .monospacedDigit()
            if session.readingPredatesCommand(channel: channel) {
                Text("Lu avant la dernière commande").font(.caption)
            }
        }
    }

    private func value(_ thousandths: Int32?, unit: String) -> String {
        guard let thousandths else { return "non disponible" }
        let number = (Double(thousandths) / 1000)
            .formatted(.number.precision(.fractionLength(1)).locale(Locale(identifier: "fr_FR")))
        return "\(number) \(unit)"
    }

    private var phaseText: String {
        switch session.phase {
        case .idle: "Non relié"
        case .scanning: "Recherche des BMU…"
        case .connecting: "Connexion…"
        case .preparing: "Découverte…"
        case .pairing: "Appairage…"
        case .ready: "Relié"
        case .reconnecting: "Reconnexion…"
        case .failed(.pairingFailed): "L'appairage n'a pas abouti"
        case .failed(.bondForgotten): "Ce BMU ne reconnaît plus ce téléphone"
        case .failed(.pairingTimeout): "Appairage : délai dépassé"
        case .failed(.connectionFailed): "Connexion impossible"
        case .failed(.linkClosedWhilePairing): "Le BMU a fermé la liaison"
        }
    }
}

#if DEBUG
#Preview {
    let session = BMUSession(transport: SimulatedTransport.bundled(), store: MemoryBMUStore(), audit: nil)
    session.connect(to: KnownBMU(id: SimulatedTransport.bmuID, name: SimulatedTransport.bmuName))
    return ProvisionalView(session: session)
}
#endif
