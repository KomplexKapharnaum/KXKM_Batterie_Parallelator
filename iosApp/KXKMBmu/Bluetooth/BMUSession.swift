import Foundation
import Observation

enum LinkPhase: Equatable, Sendable {
    case idle, scanning, connecting, preparing, pairing, ready, reconnecting
    case failed(LinkFailure)
}

enum LinkFailure: Equatable, Sendable {
    case pairingFailed
    /// A BMU known to this phone refuses its key.
    case bondForgotten
    case pairingTimeout
    case connectionFailed
    case linkClosedWhilePairing
}

/// All the sequencing of the link: what to read and when, pairing, commands and
/// journal. It talks to any `BMUTransport`, and time only enters through `clock`
/// and `tick()`, so tests drive it without a radio or a timer.
@MainActor
@Observable
final class BMUSession {
    static let pairingTimeout: TimeInterval = 40
    static let statusPollPeriod: TimeInterval = 0.5
    /// A read not answered after this long may be asked again.
    static let readRetryDelay: TimeInterval = 5
    /// Immediate re-reads after a bad frame, before waiting for the next period.
    static let maxImmediateRereads = 2

    private(set) var phase: LinkPhase = .idle
    private(set) var availability: BluetoothAvailability = .unknown
    private(set) var discovered: [DiscoveredBMU] = []
    private(set) var state = ParkState()
    private(set) var tracker = CommandTracker()
    private(set) var bmu: KnownBMU?
    /// The screen must say that commands are no longer written to the journal.
    private(set) var auditFailed = false
    private(set) var lastDecodeError: (characteristic: BMUCharacteristic, error: DecodeError)?

    let audit: AuditLog?
    private let transport: BMUTransport
    private let store: KnownBMUStore
    private let clock: () -> Date

    private var available: Set<BMUCharacteristic> = []
    private var outstanding: [BMUCharacteristic: Date] = [:]
    private var lastRead: [BMUCharacteristic: Date] = [:]
    private var rereads: [BMUCharacteristic: Int] = [:]
    private var rawSummary: (data: Data, date: Date)?
    private var rawChannels: (data: Data, date: Date)?
    /// Command writes awaiting their response, in order, per characteristic.
    private var pendingWrites: [BMUCharacteristic: [UUID?]] = [:]
    private var phaseSince = Date.distantPast
    private var observer = AuditObserver()
    private var wantsScan = false

    init(transport: BMUTransport, store: KnownBMUStore, audit: AuditLog?, clock: @escaping () -> Date = { Date() }) {
        self.transport = transport
        self.store = store
        self.audit = audit
        self.clock = clock
        transport.eventHandler = { [weak self] event in self?.handle(event) }
        if let audit {
            do { try audit.purge(now: clock()) } catch { auditFailed = true }
        }
    }

    // MARK: - Intents

    var knownBMUs: [KnownBMU] { store.known }

    func startScan() {
        wantsScan = true
        if phase == .idle { setPhase(.scanning) }
        transport.startScan()
    }

    func stopScan() {
        wantsScan = false
        if phase == .scanning { setPhase(.idle) }
        transport.stopScan()
    }

    func connect(to target: KnownBMU) {
        stopScan()
        if bmu?.id != target.id {
            if bmu != nil { leave() }
            state = ParkState()
            tracker = CommandTracker()
            observer.reset()
        }
        bmu = target
        setPhase(.connecting)
        transport.connect(target.id)
    }

    /// Closes the link on purpose: no automatic reconnection.
    func disconnect() {
        leave()
        setPhase(.idle)
    }

    func forget(_ target: KnownBMU) {
        if bmu?.id == target.id {
            disconnect()
            bmu = nil
            state = ParkState()
        }
        store.known.removeAll { $0.id == target.id }
    }

    func block(for command: BMUCommand) -> CommandBlock? {
        tracker.block(for: command, state: state, now: clock())
    }

    /// The returned value is what the confirmation dialog shows.
    func request(_ command: BMUCommand) throws -> PendingConfirmation {
        try tracker.request(command, state: state, now: clock())
    }

    /// The user confirmed: the frame is written.
    @discardableResult
    func confirm(_ pending: PendingConfirmation) throws -> UUID {
        let before = tracker.records
        let (id, write) = try tracker.confirm(pending, state: state, now: clock())
        // Journal before sending: a killed app leaves "issue inconnue".
        journalCommands(since: before)
        pendingWrites[write.characteristic, default: []].append(id)
        transport.write(write)
        return id
    }

    func readingPredatesCommand(channel: Int) -> Bool {
        tracker.readingPredatesCommand(channel: channel, state: state)
    }

    func record(_ id: UUID) -> CommandRecord? { tracker.records.first { $0.id == id } }

    /// Deadlines, periodic re-reads and status polling. Call about twice a second.
    func tick() {
        let now = clock()
        if phase == .pairing || phase == .preparing, now.timeIntervalSince(phaseSince) >= Self.pairingTimeout {
            fail(phase == .pairing ? .pairingTimeout : .connectionFailed)
            return
        }
        updateCommands { $0.evaluate(state: state, now: now) }
        guard phase == .ready else { return }
        schedule(now)
    }

    // MARK: - Events

    func handle(_ event: TransportEvent) {
        let now = clock()
        switch event {
        case .availability(let value):
            availability = value
            if value == .ready {
                if wantsScan { transport.startScan() }
                if let bmu, phase == .reconnecting || phase == .connecting { transport.connect(bmu.id) }
            } else if phase == .ready {
                linkDropped()
                setPhase(.reconnecting)
            }
        case .discovered(let found):
            if let index = discovered.firstIndex(where: { $0.id == found.id }) {
                // Two advertising slots carry a short name: keep the full one.
                var merged = found
                if found.name.hasPrefix(BMUUUID.shortNamePrefix) { merged.name = discovered[index].name }
                discovered[index] = merged
            } else {
                discovered.append(found)
            }
        case .connected:
            guard phase == .connecting || phase == .reconnecting else { return }
            setPhase(.preparing)
        case .connectFailed(let error):
            fail(isKnown && error?.isSecurityFailure == true ? .bondForgotten : .connectionFailed)
        case .ready(let characteristics):
            guard phase == .preparing else { return }
            prepare(characteristics)
        case .value(let characteristic, let data):
            receive(characteristic, data, at: now)
        case .readFailed(let characteristic, let error):
            outstanding[characteristic] = nil
            if error.isSecurityFailure { fail(securityFailure(error)) }
        case .writeCompleted(let characteristic, let error):
            writeCompleted(characteristic, error, at: now)
        case .disconnected(let error):
            disconnected(error)
        }
    }

    // MARK: - Link

    private var isKnown: Bool { store.known.contains { $0.id == bmu?.id } }

    private func securityFailure(_ error: TransportError) -> LinkFailure {
        error == .peerRemovedPairing || isKnown ? .bondForgotten : .pairingFailed
    }

    private func setPhase(_ new: LinkPhase) {
        phase = new
        phaseSince = clock()
    }

    private func leave() {
        linkDropped()
        setPhase(.idle)
        transport.disconnect()
    }

    private func fail(_ failure: LinkFailure) {
        linkDropped()
        setPhase(.failed(failure))
        transport.disconnect()
    }

    private func linkDropped() {
        let wasLinked = state.isLinked
        state.isLinked = false
        updateCommands { $0.linkLost() }
        outstanding = [:]
        lastRead = [:]
        rereads = [:]
        pendingWrites = [:]
        available = []
        rawSummary = nil
        rawChannels = nil
        if wasLinked {
            journal(AuditObserver.Observation(kind: .link, fact: "Liaison perdue : rien n'est observé"))
            observer.linkLost()
        }
    }

    private func disconnected(_ error: TransportError?) {
        switch phase {
        case .ready:
            linkDropped()
            setPhase(.reconnecting)
            if let bmu { transport.connect(bmu.id) }
        case .pairing, .preparing:
            linkDropped()
            if let error, error.isSecurityFailure {
                setPhase(.failed(securityFailure(error)))
            } else {
                setPhase(.failed(.linkClosedWhilePairing))
            }
        case .connecting, .reconnecting:
            linkDropped()
            setPhase(.failed(error?.isSecurityFailure == true ? securityFailure(error!) : .connectionFailed))
        case .idle, .scanning, .failed:
            linkDropped()
        }
    }

    private func prepare(_ characteristics: [BMUCharacteristic]) {
        available = Set(characteristics)
        let notifying: [BMUCharacteristic] = [.commandStatus, .parkSummary, .parkChannels, .parkSession,
                                              .freeHeap, .solar]
            + (0..<BMUCharacteristic.maxChannels).map { .battery(channel: $0) }
        for characteristic in notifying where available.contains(characteristic) {
            transport.subscribe(characteristic)
        }
        setPhase(.pairing)
        pendingWrites[PairingProbe.write.characteristic, default: []].append(nil)
        transport.write(PairingProbe.write)
    }

    private func paired(at now: Date) {
        setPhase(.ready)
        state.isLinked = true
        state.linkedSince = now
        if let bmu {
            store.known.removeAll { $0.id == bmu.id }
            store.known.insert(bmu, at: 0)
        }
        journal(AuditObserver.Observation(kind: .link, fact: "Liaison établie"))
        schedule(now)
    }

    // MARK: - Reads

    private func read(_ characteristic: BMUCharacteristic, at now: Date) {
        guard available.contains(characteristic) else { return }
        if let since = outstanding[characteristic], now.timeIntervalSince(since) < Self.readRetryDelay { return }
        outstanding[characteristic] = now
        lastRead[characteristic] = now
        transport.read(characteristic)
    }

    private func readIfDue(_ characteristic: BMUCharacteristic, every period: TimeInterval, at now: Date) {
        if let last = lastRead[characteristic], now.timeIntervalSince(last) < period { return }
        read(characteristic, at: now)
    }

    /// Notifications can be missed or truncated: everything shown is re-read.
    private func schedule(_ now: Date) {
        let live = RefreshClass.live.period
        let slow = RefreshClass.slow.period
        readIfDue(.firmwareVersion, every: .infinity, at: now)
        readIfDue(.deviceName, every: .infinity, at: now)
        readIfDue(.topology, every: slow, at: now)
        for channel in 0..<state.channelCount {
            readIfDue(.battery(channel: channel), every: live, at: now)
        }
        for characteristic: BMUCharacteristic in [.parkSummary, .parkChannels, .parkSession] {
            readIfDue(characteristic, every: live, at: now)
        }
        for characteristic: BMUCharacteristic in [.uptime, .freeHeap, .solar, .victronDevices, .soh] {
            readIfDue(characteristic, every: slow, at: now)
        }
        let renaming = tracker.inFlight.contains { if case .rename = $0.command { true } else { false } }
        readIfDue(.labels, every: renaming ? live : slow, at: now)
        let measuring = tracker.inFlight.contains { if case .measureRint = $0.command { true } else { false } }
        readIfDue(.rintResults, every: measuring ? live : slow, at: now)
        if tracker.inFlight.contains(where: { $0.phase == .pending }) {
            readIfDue(.commandStatus, every: Self.statusPollPeriod, at: now)
        }
    }

    private func receive(_ characteristic: BMUCharacteristic, _ data: Data, at now: Date) {
        outstanding[characteristic] = nil
        guard phase == .ready else { return }
        let value: BMUValue
        do {
            value = try BMUDecoder.decode(characteristic, data)
        } catch {
            lastDecodeError = (characteristic, error as? DecodeError ?? .notReadable)
            // A truncated notification means "changed": read the value.
            reread(characteristic, at: now)
            return
        }
        switch characteristic {
        case .parkSummary: rawSummary = (data, now)
        case .parkChannels: rawChannels = (data, now)
        default: rereads[characteristic] = nil
        }
        state.apply(value, at: now)
        switch value {
        case .parkSummary, .parkChannels: assemblePark(changed: characteristic, at: now)
        case .commandStatus(let status):
            perform(updateCommands { $0.statusReceived(status, state: state, now: now) }, at: now)
        case .parkSession(let session): updateCommands { $0.sessionReceived(session) }
        case .topology: schedule(now)
        default: break
        }
        updateCommands { $0.evaluate(state: state, now: now) }
        observer.observe(state).forEach(journal)
    }

    private func reread(_ characteristic: BMUCharacteristic, at now: Date) {
        let count = rereads[characteristic, default: 0]
        guard count < Self.maxImmediateRereads else { return }
        rereads[characteristic] = count + 1
        read(characteristic, at: now)
    }

    /// 0x003C and 0x003D are applied together, only when the CRC matches.
    private func assemblePark(changed: BMUCharacteristic, at now: Date) {
        guard let summary = rawSummary, let channels = rawChannels else { return }
        do {
            let (s, c) = try BMUDecoder.verifyPark(summary: summary.data, channels: channels.data)
            rereads[.parkSummary] = nil
            rereads[.parkChannels] = nil
            state.applyPark(s, c, at: min(summary.date, channels.date))
        } catch {
            reread(changed == .parkSummary ? .parkChannels : .parkSummary, at: now)
        }
    }

    // MARK: - Commands

    private func writeCompleted(_ characteristic: BMUCharacteristic, _ error: TransportError?, at now: Date) {
        guard var queue = pendingWrites[characteristic], !queue.isEmpty else { return }
        let id = queue.removeFirst()
        pendingWrites[characteristic] = queue
        guard let id else {
            // The pairing probe.
            guard phase == .pairing else { return }
            if let error {
                fail(error.isSecurityFailure ? securityFailure(error) : .connectionFailed)
            } else {
                paired(at: now)
            }
            return
        }
        let failure: WriteFailure? = error.map {
            if $0.isSecurityFailure { return .notPaired }
            if case .att(let code) = $0 { return .att(code) }
            return $0 == .timeout ? .timeout : .other
        }
        perform(updateCommands { $0.writeCompleted(id, failure: failure, state: state, now: now) }, at: now)
    }

    private func perform(_ effects: [CommandTracker.Effect], at now: Date) {
        for case .read(let characteristic) in effects {
            // Asked for after a command: an older outstanding read must not mask it.
            outstanding[characteristic] = nil
            read(characteristic, at: now)
        }
    }

    @discardableResult
    private func updateCommands<T>(_ change: (inout CommandTracker) -> T) -> T {
        let before = tracker.records
        let result = change(&tracker)
        journalCommands(since: before)
        return result
    }

    // MARK: - Journal

    private func journalCommands(since before: [CommandRecord]) {
        for record in tracker.records where before.first(where: { $0.id == record.id }) != record {
            let channel = record.channel
            let status = channel.map { state.status(of: $0) }
            var entry = AuditEntry(date: record.sentAt, bmuName: bmuName, bmuID: bmu?.id.uuidString ?? "",
                                   kind: .command, channel: channel, fact: Catalog.verb(record.command))
            entry.id = record.id
            entry.label = channel.flatMap { state.label(of: $0) }
            entry.outcome = Catalog.outcome(record)
            entry.resultCode = resultCode(record)
            entry.state = status.map { Int($0.rawState) }
            entry.voltageMv = status?.voltageMv.map(Int.init)
            entry.currentMa = status?.currentMa.map(Int.init)
            entry.firmware = state.firmwareVersion?.value
            write(entry)
        }
    }

    private func resultCode(_ record: CommandRecord) -> Int? {
        switch record.phase {
        case .pending: Int(ResultCode.pending.raw)
        case .verifying: Int(ResultCode.done.raw)
        case .finished(.refused(let code)): Int(code.raw)
        case .finished(.verified), .finished(.acceptedNotVerified), .finished(.cutNotConfirmed),
             .finished(.acceptedForChannels):
            record.resultAt == nil ? nil : Int(ResultCode.done.raw)
        default: nil
        }
    }

    private var bmuName: String {
        if let name = state.deviceName?.value, !name.isEmpty { return name }
        return bmu?.name ?? ""
    }

    private func journal(_ observation: AuditObserver.Observation) {
        var entry = AuditEntry(date: clock(), bmuName: bmuName, bmuID: bmu?.id.uuidString ?? "",
                               kind: observation.kind, channel: observation.channel, fact: observation.fact)
        entry.label = observation.channel.flatMap { state.label(of: $0) }
        if let channel = observation.channel {
            let status = state.status(of: channel)
            entry.state = Int(status.rawState)
            entry.voltageMv = status.voltageMv.map(Int.init)
            entry.currentMa = status.currentMa.map(Int.init)
        }
        entry.firmware = state.firmwareVersion?.value
        write(entry)
    }

    private func write(_ entry: AuditEntry) {
        guard let audit else { return }
        do {
            try audit.record(entry)
            auditFailed = false
        } catch {
            auditFailed = true
        }
    }
}
