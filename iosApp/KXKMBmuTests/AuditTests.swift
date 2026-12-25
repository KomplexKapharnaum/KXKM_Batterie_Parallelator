import Foundation
import Testing
@testable import KXKMBmu

@Suite @MainActor struct AuditTests {
    private func temporaryURL() -> URL {
        URL.temporaryDirectory.appending(path: "audit-test-\(UUID().uuidString).jsonl")
    }

    private func entry(_ date: Date, _ fact: String, label: String? = nil) -> AuditEntry {
        AuditEntry(date: date, utcOffsetSeconds: 3600, bmuName: "gocab", bmuID: "x", kind: .command,
                   channel: 2, label: label, fact: fact)
    }

    @Test func startsEmptyAndSurvivesARestart() throws {
        let url = temporaryURL()
        let log = try AuditLog(url: url)
        #expect(log.entries.isEmpty)
        var line = entry(Date(timeIntervalSince1970: 1_800_000_000), "Couper")
        line.outcome = "Issue inconnue"
        try log.record(line)
        line.outcome = "Coupée, vérifiée"
        try log.record(line)
        let again = try AuditLog(url: url)
        #expect(again.entries.count == 1)
        #expect(again.entries.first?.outcome == "Coupée, vérifiée")
    }

    @Test func corruptLineDoesNotSwallowTheNextOne() throws {
        let url = temporaryURL()
        try Data("{\"id\":".utf8).write(to: url)
        let log = try AuditLog(url: url)
        #expect(log.unreadableLines == 1)
        try log.record(entry(Date(), "Connecter"))
        #expect(try AuditLog(url: url).entries.map(\.fact) == ["Connecter"])
    }

    @Test func purgesBeyondTwelveMonths() throws {
        let url = temporaryURL()
        let log = try AuditLog(url: url)
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        try log.record(entry(calendar.date(byAdding: .month, value: -13, to: now)!, "ancienne"))
        try log.record(entry(calendar.date(byAdding: .month, value: -11, to: now)!, "récente"))
        try log.purge(now: now, calendar: calendar)
        let kept = try AuditLog(url: url).entries
        #expect(kept.count == 2)
        #expect(kept.first?.fact == "récente")
        #expect(kept.last?.kind == .journal)
        try log.purge(now: now, calendar: calendar)
        #expect(log.entries.count == 2, "nothing left to purge, no second notice")
    }

    @Test func exportsCSV() throws {
        let log = try AuditLog(url: temporaryURL())
        var line = entry(Date(timeIntervalSince1970: 0), "Couper", label: "=1+1")
        line.outcome = "Refusée ; \"test\""
        try log.record(line)
        let data = log.csv()
        #expect(data.prefix(3) == Data([0xEF, 0xBB, 0xBF]))
        let rows = String(decoding: data.dropFirst(3), as: UTF8.self).components(separatedBy: "\r\n")
        #expect(rows[0] == AuditLog.csvHeader.joined(separator: ";"))
        #expect(rows[1] == "1970-01-01T01:00:00+01:00;gocab;Commande;1;3;'=1+1;Couper;\"Refusée ; \"\"test\"\"\";;;;;")
        let file = try log.exportFile(bmuName: "go/cab", now: Date(timeIntervalSince1970: 0))
        #expect(file.lastPathComponent == "journal-gocab-1970-01-01.csv")
        #expect(try Data(contentsOf: file) == data)
    }

    @Test func commandIsJournaledAtSendingThenCompleted() throws {
        let h = try Harness()
        h.sim.answersWrites = false
        let id = try h.send(.switchOff(channel: 0))
        let sent = try #require(try AuditLog(url: h.audit.url).entries.first { $0.id == id })
        #expect(sent.outcome == "Issue inconnue")
        #expect(sent.date == h.now)
        #expect(sent.bmuName == "k-led1")
        #expect(sent.channel == 0)
        h.advance(4)
        let done = try AuditLog(url: h.audit.url).entries.filter { $0.id == id }
        #expect(done.count == 1)
        #expect(done.first?.outcome == "Sans réponse : coupure non confirmée")
    }

    @Test func observedChangesLinkAndGap() throws {
        let h = try Harness()
        let facts = { h.audit.entries.map(\.fact) }
        #expect(facts().contains("Liaison établie"))
        #expect(facts().contains("État à la connexion : 4 Connectée (1, 2, 3, 4)"))
        h.set(2, state: 4, current: 0, cut: 11)
        #expect(h.audit.entries.last { $0.kind == .state }?.fact == "Verrouillée")
        #expect(h.audit.entries.last { $0.kind == .state }?.channel == 2)
        let snapshots = facts().filter { $0.hasPrefix("État à la connexion") }.count
        h.sim.drop(.timeout)
        h.clock.now += 60
        h.sim.pump()
        h.advance(3)
        #expect(facts().contains("Liaison perdue : rien n'est observé"))
        #expect(facts().filter { $0.hasPrefix("État à la connexion") }.count == snapshots + 1)
        #expect(facts().last { $0.hasPrefix("État") }?.contains("1 Verrouillée (3)") == true)
    }
}
