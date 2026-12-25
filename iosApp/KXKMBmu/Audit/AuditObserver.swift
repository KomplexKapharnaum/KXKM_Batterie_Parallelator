import Foundation

/// Turns successive park states into journal events: what this phone saw while
/// linked, without naming an author.
struct AuditObserver: Sendable {
    struct Observation: Equatable, Sendable {
        var kind: AuditEntry.Kind
        var channel: Int?
        var fact: String
    }

    private var kinds: [Int: String]?
    private var alerts: [ParkAlert] = []
    private var lastUptime: UInt32?
    private var lastVersion: String?
    private var solarValid: Bool?

    /// After a link loss: what changed in the gap was not observed.
    mutating func linkLost() {
        kinds = nil
        alerts = []
        solarValid = nil
    }

    /// Another BMU: nothing carries over.
    mutating func reset() { self = AuditObserver() }

    mutating func observe(_ state: ParkState) -> [Observation] {
        var out: [Observation] = []
        if let uptime = state.uptime?.value {
            if let last = lastUptime, uptime < last { out.append(Observation(kind: .state, fact: "Le BMU a redémarré")) }
            lastUptime = uptime
        }
        if let version = state.firmwareVersion?.value {
            if let last = lastVersion, last != version {
                out.append(Observation(kind: .state, fact: "Version du BMU : \(version)"))
            }
            lastVersion = version
        }
        if let valid = state.solar?.value.isValid {
            if let last = solarValid, last != valid {
                out.append(Observation(kind: .state, fact: valid ? "Chargeur solaire détecté" : "Chargeur solaire disparu"))
            }
            solarValid = valid
        }
        out.append(contentsOf: observeChannels(state))
        return out
    }

    private mutating func observeChannels(_ state: ParkState) -> [Observation] {
        guard state.alertsAvailable, state.channelCount > 0 else { return [] }
        var current: [Int: String] = [:]
        var all: [Int: ChannelStatus] = [:]
        for channel in 0..<state.channelCount {
            let status = state.status(of: channel)
            guard status.kind != .reading else { continue }
            all[channel] = status
            var text = Catalog.label(for: status)
            if status.kind == .error { text = Catalog.errorCause(status.errorCause).label }
            if status.kind == .cut { text += " (\(Catalog.cut(status.cutCause).label))" }
            current[channel] = text
        }

        var out: [Observation] = []
        if let previous = kinds {
            for channel in current.keys.sorted() {
                if let text = current[channel], previous[channel] != text {
                    out.append(Observation(kind: .state, channel: channel, fact: text))
                }
            }
            for alert in state.alerts where !alerts.contains(where: { Self.same($0, alert) }) {
                out.append(Observation(kind: .alert, fact: "Début : \(Catalog.alert(alert).title)"))
            }
            for alert in alerts where !state.alerts.contains(where: { Self.same($0, alert) }) {
                out.append(Observation(kind: .alert, fact: "Fin : \(Catalog.alert(alert).title)"))
            }
        } else {
            // The snapshot waits for every channel.
            guard current.count == state.channelCount, state.allChannelsReadOnThisLink else { return [] }
            var order: [String] = []
            var groups: [String: [Int]] = [:]
            for channel in current.keys.sorted() {
                let label = Catalog.label(for: all[channel]!)
                if groups[label] == nil { order.append(label) }
                groups[label, default: []].append(channel + 1)
            }
            let summary = order.map { label in
                let channels = groups[label]!
                return "\(channels.count) \(label) (\(channels.map(String.init).joined(separator: ", ")))"
            }.joined(separator: ", ")
            out.append(Observation(kind: .link, fact: "État à la connexion : \(summary)"))
            for alert in state.alerts {
                out.append(Observation(kind: .alert, fact: "Alerte : \(Catalog.alert(alert).title)"))
            }
        }
        kinds = current
        alerts = state.alerts
        return out
    }

    /// Same alert, whatever the channels concerned.
    private static func same(_ a: ParkAlert, _ b: ParkAlert) -> Bool {
        Catalog.alert(a).title == Catalog.alert(b).title
    }
}
