import Foundation

/// A frame to write, always with response.
struct BMUWrite: Equatable, Sendable {
    let characteristic: BMUCharacteristic
    let data: Data
}

enum EncodeError: Error, Equatable, Sendable {
    case invalidChannel(Int)
    case invalidLabel
}

/// The writes the app is allowed to send. There is deliberately no encoder for
/// thresholds (0x0032), WiFi (0x0034), MQTT (0x0037) or the device name.
enum BMUCommand: Equatable, Hashable, Sendable {
    case switchOn(channel: Int)
    case switchOff(channel: Int)
    /// Action 0: lift LOCKED, reintegrate a set-aside channel.
    case unlock(channel: Int)
    case unlockAll
    case confirmBoardRemoved(channel: Int)
    case resetLatchStore
    case chargeFleet
    case measureRint(channel: Int)
    case rename(channel: Int, label: String)

    /// docs/ble-protocol.md, "Control service", and 0x0038 of the Battery service.
    func encoded() throws -> BMUWrite {
        switch self {
        case .switchOn(let channel): try Self.write(.switchControl, channel, 1)
        case .switchOff(let channel): try Self.write(.switchControl, channel, 0)
        case .unlock(let channel): try Self.write(.actions, channel, 0)
        case .unlockAll: Self.parkAction(1)
        case .confirmBoardRemoved(let channel): try Self.write(.actions, channel, 2)
        case .resetLatchStore: Self.parkAction(3)
        case .chargeFleet: Self.parkAction(4)
        case .measureRint(let channel):
            BMUWrite(characteristic: .rintTrigger, data: Data([try Self.byte(channel)]))
        case .rename(let channel, let label):
            BMUWrite(characteristic: .labels, data: Data([try Self.byte(channel)]) + (try Self.labelBytes(label)))
        }
    }

    /// Channel byte of a park-wide action: ignored by the firmware and echoed in 0x0033.
    static let noChannel: UInt8 = 0xFF
    /// docs/ble-protocol.md, 0x0036: 1 to 8 bytes of text.
    static let maxLabelBytes = 8

    private static func byte(_ channel: Int) throws -> UInt8 {
        guard (0..<BMUCharacteristic.maxChannels).contains(channel) else { throw EncodeError.invalidChannel(channel) }
        return UInt8(channel)
    }

    private static func write(_ characteristic: BMUCharacteristic, _ channel: Int, _ value: UInt8) throws -> BMUWrite {
        BMUWrite(characteristic: characteristic, data: Data([try byte(channel), value]))
    }

    private static func parkAction(_ action: UInt8) -> BMUWrite {
        BMUWrite(characteristic: .actions, data: Data([noChannel, action]))
    }

    /// Printable ASCII only: the BMU screen shows no accents.
    private static func labelBytes(_ label: String) throws -> Data {
        let bytes = Data(label.utf8)
        guard (1...maxLabelBytes).contains(bytes.count),
              bytes.allSatisfy({ $0 >= 0x20 && $0 < 0x7F }),
              bytes.contains(where: { $0 != 0x20 })
        else { throw EncodeError.invalidLabel }
        return bytes
    }
}

/// Not a user command: an OFF for channel 0xFF, which no board can have. The
/// firmware transmits nothing to the protection and answers status `00 FF 01`.
/// Its only use is to find out whether the link may write (pairing).
enum PairingProbe {
    static let write = BMUWrite(characteristic: .switchControl, data: Data([0xFF, 0x00]))
}
