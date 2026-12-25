import Foundation

/// Why a command cannot be requested or sent. Nothing was written.
enum CommandBlock: Error, Equatable, Sendable {
    case noLink, busy, tooSoon, staleData, stateChanged, unsupportedFirmware, invalid
}

/// Why the write itself failed.
enum WriteFailure: Equatable, Sendable {
    case notPaired
    case att(Int)
    case timeout
    case other
}

enum CommandOutcome: Equatable, Sendable {
    /// Accepted and proven by a later re-read.
    case verified
    /// Accepted by the BMU, the re-read does not show the effect.
    case acceptedNotVerified
    /// OFF accepted but the conditions of a proven cut are not met.
    case cutNotConfirmed
    case acceptedForChannels(Int)
    case refused(ResultCode)
    /// Rename answered "done" but the label read back differs.
    case notSaved
    case noResponse
    case linkLost
    case writeFailed(WriteFailure)
    /// Replaced by an OFF of the same channel.
    case superseded
    case measured
    case measurementRejected
    case noNewMeasurement

    var isSuccess: Bool {
        switch self {
        case .verified, .acceptedForChannels, .measured: true
        default: false
        }
    }
}

enum CommandPhase: Equatable, Sendable {
    /// Written, response awaited.
    case sending
    /// Response received, 0x0033 not read yet.
    case awaitingResult
    /// Result 4: ON waiting for the group.
    case pending
    /// Accepted, waiting for the re-read that proves it.
    case verifying
    case finished(CommandOutcome)
}

/// A command the user has been asked to confirm. Only `CommandTracker` makes one,
/// so nothing can be written without going through a confirmation.
struct PendingConfirmation: Equatable, Sendable {
    let command: BMUCommand
    fileprivate let fingerprint: [String]
}

struct CommandRecord: Identifiable, Equatable, Sendable {
    let id: UUID
    let command: BMUCommand
    var phase: CommandPhase = .sending
    let sentAt: Date
    /// Start of the current phase, for its deadline.
    var phaseSince: Date
    /// Date of the result that moved the command to `verifying`.
    var resultAt: Date?
    /// From 0x003E; nil when the BMU did not say why.
    var refusalCause: RefusalCause?
    fileprivate var refusalCounterBefore: UInt8?
    fileprivate var rintBefore: RintMeasurement?

    var outcome: CommandOutcome? { if case .finished(let o) = phase { o } else { nil } }
    var isInFlight: Bool { outcome == nil }
    var channel: Int? {
        switch command {
        case .switchOn(let c), .switchOff(let c), .unlock(let c), .confirmBoardRemoved(let c),
             .measureRint(let c), .rename(let c, _): c
        case .unlockAll, .resetLatchStore, .chargeFleet: nil
        }
    }
}

/// Command state machine. Pure: it is fed with events and tells what to read.
struct CommandTracker: Sendable {
    enum Effect: Equatable, Sendable {
        case read(BMUCharacteristic)
    }

    /// Framing document 5.4: 3 s for the write, 15 s for a pending ON.
    static let responseTimeout: TimeInterval = 3
    static let pendingTimeout: TimeInterval = 15
    static let verificationTimeout: TimeInterval = 15
    static let rintTimeout: TimeInterval = 30
    /// A cut is judged on a reading made at least this long after the result (C2).
    static let cutProofDelay: TimeInterval = 2
    /// Firmware limit between two closing commands (CONFIG_BMU_BLE_SWITCH_MIN_INTERVAL_MS).
    static let closingInterval: TimeInterval = 1
    static let minimumFirmwareMajor = 2

    private(set) var records: [CommandRecord] = []
    private var lastClosingSentAt: Date?

    var inFlight: [CommandRecord] { records.filter(\.isInFlight) }

    /// True when the channel has not been read since the last command that could
    /// have changed it: its displayed state is then from before that command.
    func readingPredatesCommand(channel: Int, state: ParkState) -> Bool {
        let sent = records.filter {
            if case .rename = $0.command { return false }
            return $0.channel == channel || $0.channel == nil
        }.map(\.sentAt).max()
        guard let sent else { return false }
        guard let read = state.channelReadAt(channel) else { return true }
        return read <= sent
    }

    /// Why `command` cannot start now, nil if it can. An OFF only needs a link.
    func block(for command: BMUCommand, state: ParkState, now: Date) -> CommandBlock? {
        guard state.isLinked else { return .noLink }
        if (try? command.encoded()) == nil { return .invalid }
        if case .switchOff = command { return nil }
        if let version = state.firmwareVersion?.value,
           let major = Int(version.prefix { $0 != "." }), major < Self.minimumFirmwareMajor {
            return .unsupportedFirmware
        }
        if !inFlight.isEmpty { return .busy }
        if closes(command), let last = lastClosingSentAt, now.timeIntervalSince(last) < Self.closingInterval {
            return .tooSoon
        }
        if isStale(command, state: state, now: now) { return .staleData }
        return nil
    }

    /// Step 1: the screen shows the confirmation for the returned value.
    func request(_ command: BMUCommand, state: ParkState, now: Date) throws -> PendingConfirmation {
        if let block = block(for: command, state: state, now: now) { throw block }
        return PendingConfirmation(command: command, fingerprint: fingerprint(command, state: state))
    }

    /// Step 2: the user confirmed. Everything is checked again; if the state
    /// changed while the dialog was open, nothing is sent (except an OFF).
    mutating func confirm(_ pending: PendingConfirmation, state: ParkState, now: Date) throws -> (id: UUID, write: BMUWrite) {
        let command = pending.command
        if let block = block(for: command, state: state, now: now) { throw block }
        if case .switchOff(let channel) = command {
            for index in records.indices where records[index].isInFlight {
                if records[index].command == .switchOn(channel: channel)
                    || records[index].command == .switchOff(channel: channel) {
                    records[index].phase = .finished(.superseded)
                }
            }
        } else if fingerprint(command, state: state) != pending.fingerprint {
            throw CommandBlock.stateChanged
        }
        let write = try command.encoded()
        var record = CommandRecord(id: UUID(), command: command, sentAt: now, phaseSince: now)
        record.refusalCounterBefore = state.session?.value.refusalCounter
        if case .measureRint(let channel) = command { record.rintBefore = measurement(channel, in: state) }
        if closes(command) { lastClosingSentAt = now }
        records.append(record)
        return (record.id, write)
    }

    mutating func writeCompleted(_ id: UUID, failure: WriteFailure?, state: ParkState, now: Date) -> [Effect] {
        guard let index = records.firstIndex(where: { $0.id == id }), records[index].isInFlight else { return [] }
        if let failure {
            move(index, to: .finished(.writeFailed(failure)), at: now)
            return []
        }
        // The status is notified before the response: it may already be resolved.
        guard records[index].phase == .sending else { return [] }
        if case .measureRint = records[index].command {
            // Accepted means queued, nothing is written to 0x0033.
            records[index].resultAt = now
            move(index, to: .verifying, at: now)
            return []
        }
        move(index, to: .awaitingResult, at: now)
        return [.read(.commandStatus)]
    }

    /// 0x0033 is shared by all phones and carries no sequence number: a value is
    /// only taken if `last_cmd` and the channel match a command in flight.
    mutating func statusReceived(_ status: CommandStatus, state: ParkState, now: Date) -> [Effect] {
        guard let index = records.firstIndex(where: {
            ($0.phase == .sending || $0.phase == .awaitingResult || $0.phase == .pending)
                && matches(status, $0.command)
        }) else { return [] }
        let command = records[index].command

        if status.result == .pending {
            // An OFF is never pending: this is somebody else's value.
            if case .switchOff = command { return [] }
            if records[index].phase != .pending { move(index, to: .pending, at: now) }
            return []
        }
        guard status.result == .done else {
            move(index, to: .finished(.refused(status.result)), at: now)
            if let session = state.session?.value { attribute(session, to: index) }
            return [.read(.parkSession)]
        }
        records[index].resultAt = now
        switch command {
        case .chargeFleet:
            move(index, to: .finished(.acceptedForChannels(Int(status.channelByte))), at: now)
        case .rename:
            move(index, to: .verifying, at: now)
            return [.read(.labels)]
        default:
            move(index, to: .verifying, at: now)
        }
        var effects: [Effect] = [.read(.parkSummary), .read(.parkChannels)]
        if let channel = records[index].channel { effects.append(.read(.battery(channel: channel))) }
        return effects
    }

    mutating func sessionReceived(_ session: PairingSession) {
        // Only the latest refusal is published: give it to the latest refused command.
        guard let index = records.lastIndex(where: {
            if case .finished(.refused) = $0.phase { true } else { false }
        }), records[index].refusalCause == nil else { return }
        attribute(session, to: index)
    }

    /// Checks verifications and deadlines. Call after each reading and on a timer.
    mutating func evaluate(state: ParkState, now: Date) {
        for index in records.indices where records[index].isInFlight {
            let record = records[index]
            let elapsed = now.timeIntervalSince(record.phaseSince)
            switch record.phase {
            case .sending, .awaitingResult:
                if elapsed >= Self.responseTimeout { move(index, to: .finished(.noResponse), at: now) }
            case .pending:
                if elapsed >= Self.pendingTimeout { move(index, to: .finished(.noResponse), at: now) }
            case .verifying:
                if let outcome = verification(of: record, state: state) {
                    move(index, to: .finished(outcome), at: now)
                } else if case .measureRint = record.command {
                    if elapsed >= Self.rintTimeout { move(index, to: .finished(.noNewMeasurement), at: now) }
                } else if elapsed >= Self.verificationTimeout {
                    let outcome: CommandOutcome = switch record.command {
                    case .switchOff: .cutNotConfirmed
                    case .rename: .notSaved
                    default: .acceptedNotVerified
                    }
                    move(index, to: .finished(outcome), at: now)
                }
            case .finished:
                break
            }
        }
    }

    mutating func linkLost() {
        for index in records.indices where records[index].isInFlight {
            records[index].phase = .finished(.linkLost)
        }
    }

    // MARK: - Rules

    private func closes(_ command: BMUCommand) -> Bool {
        switch command {
        case .switchOn, .chargeFleet: true
        default: false
        }
    }

    private func isStale(_ command: BMUCommand, state: ParkState, now: Date) -> Bool {
        switch command {
        case .switchOn(let c), .unlock(let c): state.isStale(channel: c, at: now)
        default: state.summary?.isStale(at: now, after: RefreshClass.live.staleAfter) ?? true
        }
    }

    /// What the confirmation dialog was built from.
    private func fingerprint(_ command: BMUCommand, state: ParkState) -> [String] {
        let flags = state.summary?.value.flags ?? []
        switch command {
        case .switchOff: return []
        case .switchOn(let c), .unlock(let c), .measureRint(let c):
            return ["\(state.status(of: c).kind)", "\(state.status(of: c).isStray)"]
        case .rename(let c, _): return [state.label(of: c) ?? ""]
        case .unlockAll: return state.lockedChannels.map(String.init)
        case .confirmBoardRemoved: return ["\(state.summary?.value.lostBoards ?? 0)"]
        case .resetLatchStore: return ["\(flags.contains(.latchStoreLost))"]
        case .chargeFleet:
            return state.waitingChannels.map(String.init)
                + ["\(flags.contains(.fleetOverload))", "\(flags.contains(.latchStoreLost))"]
        }
    }

    private mutating func move(_ index: Int, to phase: CommandPhase, at now: Date) {
        records[index].phase = phase
        records[index].phaseSince = now
    }

    private func matches(_ status: CommandStatus, _ command: BMUCommand) -> Bool {
        let byte = Int(status.channelByte)
        let global = Int(BMUCommand.noChannel)
        return switch command {
        case .switchOn(let c), .switchOff(let c): status.command == .switching && byte == c
        case .unlock(let c), .confirmBoardRemoved(let c): status.command == .action && byte == c
        case .unlockAll, .resetLatchStore: status.command == .action && byte == global
        // After action 4 the byte is a number of channels, never 0xFF.
        case .chargeFleet: status.command == .action && byte != global
        case .rename(let c, _): status.command == .channelLabel && byte == c
        case .measureRint: false
        }
    }

    /// 0x003E holds the last refusal of all links: taken only if the counter moved
    /// since the command was sent and it is about the same command.
    private mutating func attribute(_ session: PairingSession, to index: Int) {
        let record = records[index]
        guard let before = record.refusalCounterBefore, session.refusalCounter != before else { return }
        let code = CommandCode(session.refusalCommandRaw)
        let matching = switch record.command {
        case .switchOn(let c), .switchOff(let c): code == .switching && Int(session.refusalChannelRaw) == c
        case .unlock(let c), .confirmBoardRemoved(let c): code == .action && Int(session.refusalChannelRaw) == c
        // The channel of a park-wide refusal is whatever the protection reports.
        case .unlockAll, .resetLatchStore, .chargeFleet: code == .action
        case .rename: code == .channelLabel
        case .measureRint: false
        }
        if matching { records[index].refusalCause = session.refusalCause }
    }

    /// nil while no reading is late enough to decide.
    private func verification(of record: CommandRecord, state: ParkState) -> CommandOutcome? {
        guard let resultAt = record.resultAt else { return nil }
        let parkRead = state.parkChannels.map { $0.receivedAt > resultAt } ?? false
        func channelReading(_ channel: Int, after threshold: Date) -> (BatteryTelemetry, ParkChannel)? {
            guard let telemetry = state.telemetry[channel], telemetry.receivedAt >= threshold,
                  let park = state.parkChannels, park.receivedAt >= threshold,
                  let entry = state.parkChannel(channel) else { return nil }
            return (telemetry.value, entry)
        }
        // Strictly after the result: a reading of the same instant proves nothing.
        let afterResult = resultAt.addingTimeInterval(0.001)

        switch record.command {
        case .switchOff(let c):
            guard let (t, p) = channelReading(c, after: resultAt.addingTimeInterval(Self.cutProofDelay)) else { return nil }
            return ChannelProof.isOpen(t, p) ? .verified : .cutNotConfirmed
        case .switchOn(let c):
            guard let (t, p) = channelReading(c, after: afterResult) else { return nil }
            return ChannelProof.isClosed(t, p) ? .verified : .acceptedNotVerified
        case .unlock(let c):
            guard let (_, p) = channelReading(c, after: afterResult) else { return nil }
            return p.state != .locked ? .verified : .acceptedNotVerified
        case .unlockAll:
            guard parkRead else { return nil }
            return state.lockedChannels.isEmpty ? .verified : .acceptedNotVerified
        case .confirmBoardRemoved(let c):
            guard parkRead, let summary = state.summary?.value else { return nil }
            return summary.lostBoards & (1 << (c / 4)) == 0 ? .verified : .acceptedNotVerified
        case .resetLatchStore:
            guard parkRead, let summary = state.summary?.value else { return nil }
            return summary.flags.contains(.latchStoreLost) ? .acceptedNotVerified : .verified
        case .rename(let c, let label):
            guard let labels = state.labels, labels.receivedAt > resultAt else { return nil }
            return state.label(of: c) == label ? .verified : .notSaved
        case .measureRint(let c):
            guard let rint = state.rint, rint.receivedAt > resultAt,
                  let now = measurement(c, in: state), now != record.rintBefore else { return nil }
            return !now.isValid && now.vLoadMv != 0 ? .measurementRejected : .measured
        case .chargeFleet:
            return nil
        }
    }

    private func measurement(_ channel: Int, in state: ParkState) -> RintMeasurement? {
        guard let list = state.rint?.value, list.indices.contains(channel) else { return nil }
        return list[channel]
    }
}
