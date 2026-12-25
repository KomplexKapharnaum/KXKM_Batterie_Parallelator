import Foundation

/// GATT services of the BMU. Source: docs/ble-protocol.md, "UUIDs".
enum BMUService: UInt16, Sendable, CaseIterable {
    case battery = 0x0001
    case system = 0x0002
    case control = 0x0003
    case park = 0x0004
    /// Victron SmartShunt emulation, separate UUID base. Not a BMU service number.
    case smartShunt = 0x6800

    var uuidString: String {
        // docs/ble-protocol.md, "UUIDs": 68C100SS-B17F-4D3A-A290-34AD6499937C
        if self == .smartShunt { return BMUUUID.smartShunt(0x00) }
        return BMUUUID.bmu(rawValue)
    }
}

enum BMUUUID {
    /// docs/ble-protocol.md, "UUIDs": 4B584B4D-SSSS-4B4D-424D-55424C450000
    static func bmu(_ short: UInt16) -> String {
        String(format: "4B584B4D-%04X-4B4D-424D-55424C450000", short)
    }

    static func smartShunt(_ ss: UInt8) -> String {
        String(format: "68C100%02X-B17F-4D3A-A290-34AD6499937C", ss)
    }

    /// Advertised name prefix. docs/ble-protocol.md, "Discovery".
    static let namePrefix = "KXKM-BMU-"
    /// Short name used by two advertising slots while Victron Instant Readout runs.
    static let shortNamePrefix = "K-"
}

/// A characteristic identified by its service *and* its UUID: suffixes
/// 0x0020-0x002F and 0x0038 exist in two services.
enum BMUCharacteristic: Hashable, Sendable {
    // Battery service
    case battery(channel: Int)  // 0x0010 + i
    case rintTrigger            // 0x0038
    case rintResults            // 0x0039
    case soh                    // 0x003A
    case balancer               // 0x003B
    // System service
    case firmwareVersion, freeHeap, uptime, ipAddress, topology, solar, victronDevices  // 0x0020-0x0026
    // Control service
    case switchControl, actions, thresholds, commandStatus, wifiConfig, wifiStatus  // 0x0030-0x0035
    case labels, mqttConfig, deviceName  // 0x0036-0x0038
    // Park service
    case parkSummary, parkChannels, parkSession  // 0x003C-0x003E
    // SmartShunt emulation
    case smartShunt(UInt8)

    static let maxChannels = 32

    var service: BMUService {
        switch self {
        case .battery, .rintTrigger, .rintResults, .soh, .balancer: .battery
        case .firmwareVersion, .freeHeap, .uptime, .ipAddress, .topology, .solar, .victronDevices: .system
        case .switchControl, .actions, .thresholds, .commandStatus, .wifiConfig, .wifiStatus,
             .labels, .mqttConfig, .deviceName: .control
        case .parkSummary, .parkChannels, .parkSession: .park
        case .smartShunt: .smartShunt
        }
    }

    private static let fixed: [(BMUCharacteristic, UInt16)] = [
        (.rintTrigger, 0x0038), (.rintResults, 0x0039), (.soh, 0x003A), (.balancer, 0x003B),
        (.firmwareVersion, 0x0020), (.freeHeap, 0x0021), (.uptime, 0x0022), (.ipAddress, 0x0023),
        (.topology, 0x0024), (.solar, 0x0025), (.victronDevices, 0x0026),
        (.switchControl, 0x0030), (.actions, 0x0031), (.thresholds, 0x0032), (.commandStatus, 0x0033),
        (.wifiConfig, 0x0034), (.wifiStatus, 0x0035), (.labels, 0x0036), (.mqttConfig, 0x0037),
        (.deviceName, 0x0038),
        (.parkSummary, 0x003C), (.parkChannels, 0x003D), (.parkSession, 0x003E),
    ]

    var uuidString: String {
        switch self {
        case .battery(let channel): return BMUUUID.bmu(0x0010 + UInt16(channel))
        case .smartShunt(let ss): return BMUUUID.smartShunt(ss)
        default:
            // Every other case is listed in `fixed`.
            let short = Self.fixed.first { $0.0 == self }?.1 ?? 0
            return BMUUUID.bmu(short)
        }
    }

    init?(service: BMUService, uuidString: String) {
        let uuid = uuidString.uppercased()
        if service == .smartShunt {
            let known: [UInt8] = [0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x20, 0x21]
            guard let ss = known.first(where: { BMUUUID.smartShunt($0) == uuid }) else { return nil }
            self = .smartShunt(ss)
            return
        }
        if service == .battery {
            if let channel = (0..<Self.maxChannels).first(where: { BMUUUID.bmu(0x0010 + UInt16($0)) == uuid }) {
                self = .battery(channel: channel)
                return
            }
        }
        guard let match = Self.fixed.first(where: { $0.0.service == service && BMUUUID.bmu($0.1) == uuid })
        else { return nil }
        self = match.0
    }
}
