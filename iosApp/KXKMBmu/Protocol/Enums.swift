import Foundation

/// docs/ble-protocol.md, 0x003D "State"; bmu_ble_wire.h BMU_WIRE_STATE_*.
enum ChannelState: Equatable, Hashable, Sendable {
    case connected, disconnected, reconnecting, error, locked
    case unknown(UInt8)

    init(_ raw: UInt8) {
        switch raw {
        case 0: self = .connected
        case 1: self = .disconnected
        case 2: self = .reconnecting
        case 3: self = .error
        case 4: self = .locked
        default: self = .unknown(raw)
        }
    }

    var raw: UInt8 {
        switch self {
        case .connected: 0
        case .disconnected: 1
        case .reconnecting: 2
        case .error: 3
        case .locked: 4
        case .unknown(let value): value
        }
    }
}

/// docs/ble-protocol.md, "Cut and ERROR cause"; bmu_ble_wire.h BMU_WIRE_CUT_*.
enum CutCause: Equatable, Hashable, Sendable {
    case none, undervoltage, overvoltage, overcurrent, voltageJump, imbalance, sensorChanged
    case hotplugHold, topology, operatorRequest, fleetOverload, tooManyCuts, closeNotConfirmed
    case rintMeasurement
    case unknown(UInt8)

    static let known: [CutCause] = [
        .none, .undervoltage, .overvoltage, .overcurrent, .voltageJump, .imbalance, .sensorChanged,
        .hotplugHold, .topology, .operatorRequest, .fleetOverload, .tooManyCuts, .closeNotConfirmed,
        .rintMeasurement,
    ]

    init(_ raw: UInt8) {
        self = Int(raw) < Self.known.count ? Self.known[Int(raw)] : .unknown(raw)
    }

    var raw: UInt8 {
        if case .unknown(let value) = self { return value }
        return UInt8(Self.known.firstIndex(of: self) ?? 0)
    }
}

/// docs/ble-protocol.md, 0x003E causes; bmu_ble_wire.h BMU_WIRE_REFUSAL_*.
enum RefusalCause: Equatable, Hashable, Sendable {
    case none, channelInError, channelLocked, fleetOverload, latchStoreLost, topologyInvalid
    case voltageOutOfRange, busGap, reconnectDelay, setAside, hotplugHold, rintRunning
    case strayConduction, onRateLimit, nothingConcerned, unspecified, currentOutOfRange
    case invalidRequest
    case unknown(UInt8)

    static let known: [RefusalCause] = [
        .none, .channelInError, .channelLocked, .fleetOverload, .latchStoreLost, .topologyInvalid,
        .voltageOutOfRange, .busGap, .reconnectDelay, .setAside, .hotplugHold, .rintRunning,
        .strayConduction, .onRateLimit, .nothingConcerned, .unspecified, .currentOutOfRange,
        .invalidRequest,
    ]

    init(_ raw: UInt8) {
        self = Int(raw) < Self.known.count ? Self.known[Int(raw)] : .unknown(raw)
    }

    var raw: UInt8 {
        if case .unknown(let value) = self { return value }
        return UInt8(Self.known.firstIndex(of: self) ?? 0)
    }
}

/// `last_cmd` of 0x0033. docs/ble-protocol.md, "0x0033 command status".
enum CommandCode: Equatable, Hashable, Sendable {
    case switching, action, thresholds, wifi, channelLabel, mqtt, deviceName
    case unknown(UInt8)

    static let known: [CommandCode] = [.switching, .action, .thresholds, .wifi, .channelLabel, .mqtt, .deviceName]

    init(_ raw: UInt8) {
        self = Int(raw) < Self.known.count ? Self.known[Int(raw)] : .unknown(raw)
    }

    var raw: UInt8 {
        if case .unknown(let value) = self { return value }
        return UInt8(Self.known.firstIndex(of: self) ?? 0)
    }
}

/// `result` of 0x0033.
enum ResultCode: Equatable, Hashable, Sendable {
    case done, invalid, locked, failed, pending
    case unknown(UInt8)

    static let known: [ResultCode] = [.done, .invalid, .locked, .failed, .pending]

    init(_ raw: UInt8) {
        self = Int(raw) < Self.known.count ? Self.known[Int(raw)] : .unknown(raw)
    }

    var raw: UInt8 {
        if case .unknown(let value) = self { return value }
        return UInt8(Self.known.firstIndex(of: self) ?? 0)
    }
}

/// 0x003C offset 4; bmu_ble_wire.h BMU_WIRE_CHEM_*.
enum Chemistry: Equatable, Sendable {
    case liIon7S, liFePO4x8S
    case unknown(UInt8)

    init(_ raw: UInt8) {
        switch raw {
        case 0: self = .liIon7S
        case 1: self = .liFePO4x8S
        default: self = .unknown(raw)
        }
    }

    var raw: UInt8 {
        switch self {
        case .liIon7S: 0
        case .liFePO4x8S: 1
        case .unknown(let value): value
        }
    }
}

/// VE.Direct CS code (0x0025 offset 8). Codes listed in bmu_vedirect.cpp.
enum ChargeState: Equatable, Sendable {
    case off, fault, bulk, absorption, float, equalize, starting, externalControl
    case unknown(UInt8)

    init(_ raw: UInt8) {
        switch raw {
        case 0: self = .off
        case 2: self = .fault
        case 3: self = .bulk
        case 4: self = .absorption
        case 5: self = .float
        case 7: self = .equalize
        case 245: self = .starting
        case 252: self = .externalControl
        default: self = .unknown(raw)
        }
    }

    var raw: UInt8 {
        switch self {
        case .off: 0
        case .fault: 2
        case .bulk: 3
        case .absorption: 4
        case .float: 5
        case .equalize: 7
        case .starting: 245
        case .externalControl: 252
        case .unknown(let value): value
        }
    }
}

/// 0x003C offset 1.
struct ParkFlags: OptionSet, Equatable, Sendable {
    let rawValue: UInt8
    static let fleetOverload = ParkFlags(rawValue: 0x01)
    static let latchStoreLost = ParkFlags(rawValue: 0x02)
    static let boardRemovalPending = ParkFlags(rawValue: 0x04)
    static let autoCloseSuspended = ParkFlags(rawValue: 0x08)
    static let pairingWindowOpen = ParkFlags(rawValue: 0x10)
    static let rintRunning = ParkFlags(rawValue: 0x20)
}

/// 0x003D channel flags.
struct ChannelFlags: OptionSet, Equatable, Sendable {
    let rawValue: UInt8
    static let operatorStop = ChannelFlags(rawValue: 0x01)
    static let openingNotConfirmed = ChannelFlags(rawValue: 0x02)
    static let setAside = ChannelFlags(rawValue: 0x04)
    static let stray = ChannelFlags(rawValue: 0x08)
    static let waitingReturn = ChannelFlags(rawValue: 0x10)
    static let onPending = ChannelFlags(rawValue: 0x20)
    static let present = ChannelFlags(rawValue: 0x40)
    static let held = ChannelFlags(rawValue: 0x80)
}
