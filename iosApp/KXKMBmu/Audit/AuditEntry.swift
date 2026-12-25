import Foundation

/// One line of the journal. No personal data beyond the BMU and battery names.
struct AuditEntry: Codable, Identifiable, Equatable, Sendable {
    enum Kind: String, Codable, Sendable {
        case command, state, alert, link, journal
    }

    var id = UUID()
    /// Phone clock: the BMU has none.
    var date: Date
    var utcOffsetSeconds = TimeZone.current.secondsFromGMT()
    var bmuName: String
    var bmuID: String
    var kind: Kind
    var channel: Int?
    var board: Int?
    /// Battery name at the time of the event.
    var label: String?
    var fact: String
    /// Commands only.
    var outcome: String?
    var resultCode: Int?
    var state: Int?
    var voltageMv: Int?
    var currentMa: Int?
    var firmware: String?
}
