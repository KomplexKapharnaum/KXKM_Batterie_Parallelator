import Foundation

enum BluetoothAvailability: Equatable, Sendable {
    case unknown, ready, poweredOff, unauthorized, unsupported
}

enum TransportError: Error, Equatable, Sendable {
    case insufficientAuthentication
    case insufficientEncryption
    /// The BMU no longer knows this phone.
    case peerRemovedPairing
    case encryptionTimedOut
    case att(Int)
    case timeout
    case other(String)

    var isSecurityFailure: Bool {
        switch self {
        case .insufficientAuthentication, .insufficientEncryption, .peerRemovedPairing, .encryptionTimedOut: true
        case .att(let code): code == 0x05 || code == 0x0C || code == 0x0F
        case .timeout, .other: false
        }
    }
}

struct DiscoveredBMU: Identifiable, Equatable, Sendable {
    let id: UUID
    var name: String
    var rssi: Int
    var lastSeen: Date
}

enum TransportEvent: Equatable, Sendable {
    case availability(BluetoothAvailability)
    case discovered(DiscoveredBMU)
    case connected(UUID)
    case connectFailed(TransportError?)
    /// Services and characteristics are discovered.
    case ready([BMUCharacteristic])
    /// A read response or a notification: CoreBluetooth does not tell them apart.
    case value(BMUCharacteristic, Data)
    case readFailed(BMUCharacteristic, TransportError)
    case writeCompleted(BMUCharacteristic, TransportError?)
    case disconnected(TransportError?)
}

/// The radio, without any sequencing: every decision is in `BMUSession`.
@MainActor
protocol BMUTransport: AnyObject {
    var eventHandler: ((TransportEvent) -> Void)? { get set }
    func startScan()
    func stopScan()
    func connect(_ id: UUID)
    func disconnect()
    func read(_ characteristic: BMUCharacteristic)
    func write(_ write: BMUWrite)
    func subscribe(_ characteristic: BMUCharacteristic)
}
