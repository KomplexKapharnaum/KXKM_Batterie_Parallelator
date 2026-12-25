import Foundation

/// A BMU in memory, fed with the firmware's reference frames. Used by the tests,
/// the SwiftUI previews and the Debug build on a simulator.
@MainActor
final class SimulatedTransport: BMUTransport {
    var eventHandler: ((TransportEvent) -> Void)?

    static let bmuID = UUID(uuidString: "00000000-0000-0000-0000-00000000B001")!
    static let bmuName = "KXKM-BMU-k-led1-A3F2"

    var values: [BMUCharacteristic: Data]
    /// Delivers events by itself; tests leave it off and call `pump()`.
    var autoDeliver = false
    /// Reads of these characteristics are never answered.
    var muted: Set<BMUCharacteristic> = []
    /// Error answered to the pairing probe.
    var pairingError: TransportError?
    /// Called for every write but the pairing probe; nil answers success with no effect.
    var onWrite: ((BMUWrite) -> Void)?
    /// When false, writes get no response until `complete` is called.
    var answersWrites = true

    private(set) var writes: [BMUWrite] = []
    private(set) var reads: [BMUCharacteristic] = []
    private(set) var subscriptions: Set<BMUCharacteristic> = []
    private(set) var isConnected = false
    private var queue: [TransportEvent] = []

    init(values: [BMUCharacteristic: Data] = [:]) {
        self.values = values
    }

    func emit(_ event: TransportEvent) {
        queue.append(event)
        if autoDeliver { Task { @MainActor in self.pump() } }
    }

    /// Delivers queued events, including those they cause. Bounded so that a
    /// request loop fails a test instead of hanging it.
    func pump(limit: Int = 2000) {
        var delivered = 0
        while !queue.isEmpty, delivered < limit {
            delivered += 1
            eventHandler?(queue.removeFirst())
        }
    }

    func startScan() {
        emit(.discovered(DiscoveredBMU(id: Self.bmuID, name: Self.bmuName, rssi: -60, lastSeen: Date())))
    }

    func stopScan() {}

    func connect(_ id: UUID) {
        isConnected = true
        emit(.connected(id))
        emit(.ready(Array(values.keys) + [.switchControl, .actions, .rintTrigger]))
    }

    /// A disconnection asked for by the app produces no event.
    func disconnect() {
        isConnected = false
        queue.removeAll()
    }

    func drop(_ error: TransportError?) {
        isConnected = false
        queue.removeAll()
        emit(.disconnected(error))
    }

    func read(_ characteristic: BMUCharacteristic) {
        reads.append(characteristic)
        guard isConnected, !muted.contains(characteristic) else { return }
        if let data = values[characteristic] {
            emit(.value(characteristic, data))
        } else {
            emit(.readFailed(characteristic, .att(0x01)))
        }
    }

    func write(_ write: BMUWrite) {
        writes.append(write)
        guard isConnected else { return }
        if write == PairingProbe.write {
            emit(.writeCompleted(write.characteristic, pairingError))
            return
        }
        onWrite?(write)
        if answersWrites { complete(write.characteristic) }
    }

    func complete(_ characteristic: BMUCharacteristic, error: TransportError? = nil) {
        emit(.writeCompleted(characteristic, error))
    }

    func subscribe(_ characteristic: BMUCharacteristic) {
        subscriptions.insert(characteristic)
    }

    /// Changes a value and notifies it, as the firmware does.
    func notify(_ characteristic: BMUCharacteristic, _ data: Data) {
        values[characteristic] = data
        if subscriptions.contains(characteristic) { emit(.value(characteristic, data)) }
    }

    // MARK: - Reference frames

    private struct FrameFile: Decodable {
        struct Case: Decodable { let name: String; let characteristics: [Frame] }
        struct Frame: Decodable {
            let uuid: String
            let bytes: String
            let fields: [String: Ignored]
        }
        struct Ignored: Decodable { init(from decoder: Decoder) throws {} }
        let cases: [Case]
    }

    /// The values of one case of `ble_frames_v1.json`.
    static func frames(from file: Data, case name: String) -> [BMUCharacteristic: Data] {
        guard let decoded = try? JSONDecoder().decode(FrameFile.self, from: file),
              let testCase = decoded.cases.first(where: { $0.name == name }) else { return [:] }
        var out: [BMUCharacteristic: Data] = [:]
        for frame in testCase.characteristics {
            // UUIDs 0x0020-0x002F exist in two services; a battery frame has a voltage.
            let services: [BMUService] = frame.uuid.hasPrefix("68C1") ? [.smartShunt]
                : frame.fields["voltage_mv"] != nil ? [.battery] : [.system, .control, .park, .battery]
            guard let characteristic = services.lazy
                .compactMap({ BMUCharacteristic(service: $0, uuidString: frame.uuid) }).first
            else { continue }
            out[characteristic] = Data(hexadecimal: frame.bytes)
        }
        return out
    }

    #if DEBUG
    /// The bundled reference file (Debug builds only).
    static func bundled(case name: String = "healthy_16") -> SimulatedTransport {
        let data = Bundle.main.url(forResource: "ble_frames_v1", withExtension: "json")
            .flatMap { try? Data(contentsOf: $0) } ?? Data()
        let transport = SimulatedTransport(values: frames(from: data, case: name))
        transport.autoDeliver = true
        return transport
    }
    #endif
}

extension Data {
    init(hexadecimal: String) {
        var bytes: [UInt8] = []
        var pending: UInt8?
        for character in hexadecimal {
            guard let digit = character.hexDigitValue else { continue }
            if let high = pending {
                bytes.append(high << 4 | UInt8(digit))
                pending = nil
            } else {
                pending = UInt8(digit)
            }
        }
        self.init(bytes)
    }
}
