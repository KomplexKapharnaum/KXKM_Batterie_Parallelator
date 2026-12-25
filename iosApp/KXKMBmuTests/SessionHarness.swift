import Foundation
import Testing
@testable import KXKMBmu

/// One channel of a synthetic 0x003D, encoded as documented.
struct Ch {
    var state: UInt8 = 0
    var flags: UInt8 = 0x40
    var cut: UInt8 = 0
    var error: UInt8 = 0
}

enum Frames {
    static func battery(voltage: Int32 = 26700, current: Int32 = 1500, state: UInt8 = 0) -> Data {
        var data = Data()
        for value in [voltage, current] { withUnsafeBytes(of: value.littleEndian) { data.append(contentsOf: $0) } }
        data.append(state)
        data.append(contentsOf: [0xDC, 0x05, 0, 0, 0xFA, 0, 0, 0, 0])
        return data
    }

    /// 0x003C and 0x003D built from the healthy_4 reference summary, with its CRC.
    static func park(_ channels: [Ch], flags: UInt8 = 0, lost: UInt8 = 0) -> (summary: Data, channels: Data) {
        var table = Data([1, UInt8(channels.count)])
        for c in channels { table.append(contentsOf: [c.state, c.flags, c.cut, c.error, 0]) }
        var summary = FrameFile.frame("healthy_4", BMUCharacteristic.parkSummary.uuidString)
        summary[1] = flags
        summary[2] = lost
        summary[15] = UInt8(channels.count)
        let crc = BMUDecoder.crc16(table)
        summary[16] = UInt8(crc & 0xFF)
        summary[17] = UInt8(crc >> 8)
        return (summary, table)
    }
}

/// A session linked to the simulated BMU, with a hand-driven clock.
@MainActor
final class Harness {
    final class Clock { var now = Date(timeIntervalSince1970: 1_800_000_000) }

    let clock = Clock()
    let sim: SimulatedTransport
    let store = MemoryBMUStore()
    let audit: AuditLog
    let session: BMUSession
    var channels = [Ch](repeating: Ch(), count: 4)
    var parkFlags: UInt8 = 0

    static let target = KnownBMU(id: SimulatedTransport.bmuID, name: "k-led1")

    init(case name: String = "healthy_4", connect: Bool = true) throws {
        sim = SimulatedTransport(values: SimulatedTransport.frames(from: FrameFile.data, case: name))
        audit = try AuditLog(url: URL.temporaryDirectory.appending(path: "audit-\(UUID().uuidString).jsonl"))
        let clock = clock
        session = BMUSession(transport: sim, store: store, audit: audit, clock: { clock.now })
        if connect {
            session.connect(to: Self.target)
            sim.pump()
        }
    }

    var now: Date { clock.now }

    /// Advances the clock in half-second steps, as the app timer does.
    func advance(_ seconds: Double) {
        for _ in 0..<Int((seconds * 2).rounded()) {
            clock.now += 0.5
            session.tick()
            sim.pump()
        }
    }

    /// Changes a channel in the BMU; `notify` false loses the notifications.
    func set(_ index: Int, state: UInt8, flags: UInt8 = 0x40, voltage: Int32 = 26700, current: Int32 = 1500,
             cut: UInt8 = 0, notify: Bool = true) {
        channels[index] = Ch(state: state, flags: flags, cut: cut)
        let park = Frames.park(channels, flags: parkFlags)
        let updates: [(BMUCharacteristic, Data)] = [
            (.battery(channel: index), Frames.battery(voltage: voltage, current: current, state: state)),
            (.parkChannels, park.channels), (.parkSummary, park.summary),
        ]
        for (characteristic, data) in updates {
            if notify { sim.notify(characteristic, data) } else { sim.values[characteristic] = data }
        }
        sim.pump()
    }

    func status(_ last: UInt8, _ channel: UInt8, _ result: UInt8) -> Data { Data([last, channel, result]) }

    /// The BMU publishes a 0x0033 value and notifies it.
    func publish(_ last: UInt8, _ channel: UInt8, _ result: UInt8) {
        sim.notify(.commandStatus, status(last, channel, result))
    }

    /// Answer the next command writes with this status, as the firmware does:
    /// stored and notified before the write response.
    func answer(_ last: UInt8, _ channel: UInt8, _ result: UInt8) {
        sim.onWrite = { [unowned self] _ in publish(last, channel, result) }
    }

    @discardableResult
    func send(_ command: BMUCommand) throws -> UUID {
        let id = try session.confirm(session.request(command))
        sim.pump()
        return id
    }

    func phase(_ id: UUID) -> CommandPhase? { session.record(id)?.phase }
    func outcome(_ id: UUID) -> CommandOutcome? { session.record(id)?.outcome }
}
