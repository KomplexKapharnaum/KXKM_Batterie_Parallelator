import Foundation

/// 0x0010 + i, 18 bytes. Raw fields, plus "not available" accessors.
struct BatteryTelemetry: Equatable, Sendable {
    let voltageMv: Int32
    let currentMa: Int32
    let state: ChannelState
    let ahDischargeMah: Int32
    let ahChargeMah: Int32
    let switchCountRaw: UInt8

    /// 0 means "no measurement".
    var measuredVoltageMv: Int32? { voltageMv == 0 ? nil : voltageMv }
    /// The current is the last known value: meaningless without a voltage.
    var measuredCurrentMa: Int32? { voltageMv == 0 ? nil : currentMa }
    /// 0xFF means "not available".
    var switchCount: UInt8? { switchCountRaw == 0xFF ? nil : switchCountRaw }
}

/// 0x0039, 11 bytes per channel.
struct RintMeasurement: Equatable, Sendable {
    let rOhmicTenthMilliohm: UInt16
    let rTotalTenthMilliohm: UInt16
    let vLoadMv: UInt16
    let vOcvMv: UInt16
    let iLoadMa: Int16
    let isValid: Bool

    var wasMeasured: Bool {
        isValid || rOhmicTenthMilliohm != 0 || rTotalTenthMilliohm != 0 || vLoadMv != 0 || vOcvMv != 0 || iLoadMa != 0
    }
}

/// 0x003A, 7 bytes per channel.
struct SOHEstimate: Equatable, Sendable {
    let percentRaw: UInt8
    let rOhmicTenthMilliohm: UInt16
    let rTotalTenthMilliohm: UInt16
    let rintValid: Bool
    let confidence: UInt8

    /// Confidence 0 means the SOH is not available.
    var percent: UInt8? { confidence == 0 ? nil : percentRaw }
}

/// 0x003B, 2 bytes per channel.
struct BalancerEntry: Equatable, Sendable {
    let flags: UInt8
    let dutyPercent: UInt8
}

/// 0x0024.
struct SystemTopology: Equatable, Sendable {
    let channelCount: UInt8
    let boardCount: UInt8
    let isValid: Bool
}

/// 0x0025, 15 bytes.
struct SolarData: Equatable, Sendable {
    let batteryVoltageMv: Int16
    let batteryCurrentMa: Int16
    let panelVoltageMv: UInt16
    let panelPowerW: UInt16
    let chargeState: ChargeState
    let errorCode: UInt8
    let yieldTodayWh: UInt32
    let isValid: Bool
}

/// 0x0026, 19 bytes per device.
struct VictronDevice: Equatable, Sendable {
    let recordType: UInt8
    let address: [UInt8]
    let isDecrypted: Bool
    let data: [UInt8]
    let rssi: Int8

    /// The address is published as received (least significant byte first).
    var displayAddress: String {
        address.reversed().map { String(format: "%02X", $0) }.joined(separator: ":")
    }

    var reading: VictronReading? { isDecrypted ? VictronReading(recordType: recordType, data: data) : nil }
}

/// Layout of the 10 data bytes: bmu_ble_victron_scan.cpp, parse_payload().
enum VictronReading: Equatable, Sendable {
    case solar(state: UInt8, error: UInt8, yieldRaw: UInt16, panelPowerW: UInt16, currentDeciA: Int16, voltageCentiV: UInt16)
    case battery(remainingDeciAh: UInt16, voltageCentiV: UInt16, currentDeciA: Int16, socPermille: UInt16, consumedDeciAh: UInt16)
    case inverter(voltageCentiV: UInt16, currentDeciA: Int16, state: UInt8)
    case dcdc(inputCentiV: UInt16, outputCentiV: UInt16, state: UInt8)

    init?(recordType: UInt8, data: [UInt8]) {
        guard data.count == 10 else { return nil }
        func u16(_ i: Int) -> UInt16 { UInt16(data[i]) | UInt16(data[i + 1]) << 8 }
        func i16(_ i: Int) -> Int16 { Int16(bitPattern: u16(i)) }
        switch recordType {
        case 1: self = .solar(state: data[0], error: data[1], yieldRaw: u16(2), panelPowerW: u16(4), currentDeciA: i16(6), voltageCentiV: u16(8))
        case 2: self = .battery(remainingDeciAh: u16(0), voltageCentiV: u16(2), currentDeciA: i16(4), socPermille: u16(6), consumedDeciAh: u16(8))
        case 3: self = .inverter(voltageCentiV: u16(0), currentDeciA: i16(2), state: data[4])
        case 4: self = .dcdc(inputCentiV: u16(0), outputCentiV: u16(2), state: data[4])
        default: return nil
        }
    }
}

/// 0x0033, 3 bytes.
struct CommandStatus: Equatable, Sendable {
    let command: CommandCode
    /// Channel, 0xFF if none; number of channels after action 4.
    let channelByte: UInt8
    let result: ResultCode
}

/// 0x003C, 18 bytes.
struct ParkSummary: Equatable, Sendable {
    let flags: ParkFlags
    let lostBoards: UInt8
    let overloadWorstRaw: UInt8
    let chemistry: Chemistry
    let lowCutMv: UInt16
    let highCutMv: UInt16
    let returnMv: UInt16
    let reversibleCurrentMa: UInt16
    let errorCurrentMa: UInt16
    let channelCount: UInt8
    let channelsCRC: UInt16

    var overloadWorstChannel: Int? { overloadWorstRaw == 0xFF ? nil : Int(overloadWorstRaw) }
    var lostBoardIndices: [Int] { (0..<8).filter { lostBoards & (1 << $0) != 0 } }
}

/// One channel of 0x003D, 5 bytes.
struct ParkChannel: Equatable, Sendable {
    let state: ChannelState
    let flags: ChannelFlags
    let cutCause: CutCause
    let errorCause: CutCause
    let reconnects: UInt8
}

/// 0x003E, 11 bytes.
struct PairingSession: Equatable, Sendable {
    let refusalCounter: UInt8
    let refusalCommandRaw: UInt8
    let refusalChannelRaw: UInt8
    let refusalCause: RefusalCause
    let isWindowOpen: Bool
    let windowRemainingSeconds: UInt16
    let codeFailures: UInt8
    let bonds: UInt8
    let bondCapacity: UInt8
}

/// SmartShunt emulation. The app does not display it; decoded for completeness.
enum SmartShuntValue: Equatable, Sendable {
    case voltageCentiV(UInt16), current(Int16), socCentiPercent(UInt16), consumedDeciAh(Int32)
    case timeToGo(UInt16), temperatureCentiK(Int16), alarms(UInt16), model(String), serial(String)
}

/// Every value that can be read from the BMU.
enum BMUValue: Equatable, Sendable {
    case battery(channel: Int, BatteryTelemetry)
    case rint([RintMeasurement])
    case soh([SOHEstimate])
    case balancer([BalancerEntry])
    case firmwareVersion(String)
    case freeHeap(UInt32)
    case uptime(UInt32)
    case ipNeutral(String)
    case topology(SystemTopology)
    case solar(SolarData)
    case victron([VictronDevice])
    case commandStatus(CommandStatus)
    case wifiNeutral([UInt8])
    case labels([String])
    case mqttNeutral([UInt8])
    case deviceName(String)
    case parkSummary(ParkSummary)
    case parkChannels([ParkChannel])
    case parkSession(PairingSession)
    case smartShunt(SmartShuntValue)
}
