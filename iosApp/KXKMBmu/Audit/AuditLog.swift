import Foundation

/// Journal stored as JSON lines: appending is one write, a command is completed
/// by appending its line again (the last line of an id wins), and a test only
/// needs a temporary file. Export is CSV for spreadsheets.
@MainActor
final class AuditLog {
    /// Owner decision: 12 months.
    static let retentionMonths = 12

    let url: URL
    private(set) var entries: [AuditEntry] = []
    /// Lines that could not be read back; kept in the file until the next rewrite.
    private(set) var unreadableLines = 0

    init(url: URL) throws {
        self.url = url
        try load()
    }

    static func defaultURL() -> URL {
        URL.applicationSupportDirectory.appending(path: "audit.jsonl")
    }

    private static func encoder() -> JSONEncoder {
        let encoder = JSONEncoder()
        encoder.dateEncodingStrategy = .millisecondsSince1970
        encoder.outputFormatting = [.sortedKeys]
        return encoder
    }

    private func load() throws {
        guard FileManager.default.fileExists(atPath: url.path) else { return }
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .millisecondsSince1970
        var byID: [UUID: Int] = [:]
        for line in try Data(contentsOf: url).split(separator: UInt8(ascii: "\n")) {
            guard let entry = try? decoder.decode(AuditEntry.self, from: Data(line)) else {
                unreadableLines += 1
                continue
            }
            if let index = byID[entry.id] {
                entries[index] = entry
            } else {
                byID[entry.id] = entries.count
                entries.append(entry)
            }
        }
    }

    /// Adds a line, or replaces the one with the same id.
    func record(_ entry: AuditEntry) throws {
        var line = try Self.encoder().encode(entry)
        line.append(UInt8(ascii: "\n"))
        if let index = entries.lastIndex(where: { $0.id == entry.id }) {
            if entries[index] == entry { return }
            entries[index] = entry
        } else {
            entries.append(entry)
        }
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        if !FileManager.default.fileExists(atPath: url.path) {
            try Data().write(to: url)
        }
        let handle = try FileHandle(forUpdating: url)
        defer { try? handle.close() }
        let end = try handle.seekToEnd()
        // A line cut by a crash must not swallow the next one.
        if end > 0 {
            try handle.seek(toOffset: end - 1)
            if try handle.read(upToCount: 1) != Data([UInt8(ascii: "\n")]) { line.insert(UInt8(ascii: "\n"), at: 0) }
            try handle.seekToEnd()
        }
        try handle.write(contentsOf: line)
    }

    private func rewrite() throws {
        var data = Data()
        for entry in entries {
            data.append(try Self.encoder().encode(entry))
            data.append(UInt8(ascii: "\n"))
        }
        try data.write(to: url, options: .atomic)
        unreadableLines = 0
    }

    /// Drops lines older than 12 months and says so in the journal.
    func purge(now: Date, calendar: Calendar = .current) throws {
        guard let limit = calendar.date(byAdding: .month, value: -Self.retentionMonths, to: now),
              entries.contains(where: { $0.date < limit }) else { return }
        entries.removeAll { $0.date < limit }
        let day = limit.formatted(.iso8601.year().month().day())
        entries.append(AuditEntry(date: now, bmuName: "", bmuID: "", kind: .journal,
                                  fact: "Lignes antérieures au \(day) effacées"))
        try rewrite()
    }

    func erase(now: Date) throws {
        entries = [AuditEntry(date: now, bmuName: "", bmuID: "", kind: .journal, fact: "Journal effacé")]
        try rewrite()
    }

    // MARK: - Export

    static let csvHeader = ["date", "bmu", "type", "carte", "batterie", "nom", "fait", "issue",
                            "code_resultat", "etat", "tension_mv", "courant_ma", "version_bmu"]

    /// UTF-8 with BOM, semicolons, ISO 8601 with offset (screen specification 6.3).
    func csv(_ selection: [AuditEntry]? = nil) -> Data {
        var lines = [Self.csvHeader.joined(separator: ";")]
        for entry in selection ?? entries {
            let formatter = ISO8601DateFormatter()
            formatter.timeZone = TimeZone(secondsFromGMT: entry.utcOffsetSeconds)
            let channel = entry.channel
            let cells: [String] = [
                formatter.string(from: entry.date),
                Self.cell(entry.bmuName), Self.kindName(entry.kind),
                (entry.board ?? channel.map { $0 / 4 }).map { String($0 + 1) } ?? "",
                channel.map { String($0 + 1) } ?? "",
                Self.cell(entry.label ?? ""), Self.cell(entry.fact), Self.cell(entry.outcome ?? ""),
                entry.resultCode.map(String.init) ?? "", entry.state.map(String.init) ?? "",
                entry.voltageMv.map(String.init) ?? "", entry.currentMa.map(String.init) ?? "",
                Self.cell(entry.firmware ?? ""),
            ]
            lines.append(cells.joined(separator: ";"))
        }
        return Data([0xEF, 0xBB, 0xBF]) + Data((lines.joined(separator: "\r\n") + "\r\n").utf8)
    }

    private static func kindName(_ kind: AuditEntry.Kind) -> String {
        switch kind {
        case .command: "Commande"
        case .state: "État"
        case .alert: "Alerte"
        case .link: "Liaison"
        case .journal: "Journal"
        }
    }

    /// Text cells: no spreadsheet formula (names come from the BMU), quoted when needed.
    private static func cell(_ text: String) -> String {
        var value = text
        if let first = value.first, "=+-@\t\r".contains(first) { value = "'" + value }
        if value.contains(where: { $0 == ";" || $0 == "\"" || $0.isNewline }) {
            value = "\"" + value.replacingOccurrences(of: "\"", with: "\"\"") + "\""
        }
        return value
    }

    /// Writes the export to a temporary file for the share sheet.
    func exportFile(_ selection: [AuditEntry]? = nil, bmuName: String, now: Date) throws -> URL {
        let safe = bmuName.filter { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") }
        let day = now.formatted(.iso8601.year().month().day())
        let file = URL.temporaryDirectory.appending(path: "journal-\(safe.isEmpty ? "bmu" : safe)-\(day).csv")
        try csv(selection).write(to: file, options: .atomic)
        return file
    }
}
