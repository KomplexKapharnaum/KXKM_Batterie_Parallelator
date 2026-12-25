import Foundation

/// Frames to typed values. Sizes, versions and offsets: docs/ble-protocol.md.
enum BMUDecoder {
    /// docs/ble-protocol.md, "Format version 1".
    static let parkFormatVersion: UInt8 = 1

    static func decode(_ characteristic: BMUCharacteristic, _ data: Data) throws -> BMUValue {
        switch characteristic {
        case .battery(let channel): return .battery(channel: channel, try battery(data))
        case .rintResults: return .rint(try table(data, stride: 11, rint))
        case .soh: return .soh(try table(data, stride: 7, soh))
        case .balancer:
            return .balancer(try counted(data, stride: 2, limit: BMUCharacteristic.maxChannels) {
                BalancerEntry(flags: try $0.u8(), dutyPercent: try $0.u8())
            })
        case .firmwareVersion: return .firmwareVersion(try ascii(data))
        case .freeHeap: return .freeHeap(try word(data))
        case .uptime: return .uptime(try word(data))
        case .ipAddress: return .ipNeutral(try ascii(data))
        case .topology:
            try data.requireLength(3)
            var r = ByteReader(data)
            return .topology(SystemTopology(channelCount: try r.u8(), boardCount: try r.u8(), isValid: try r.boolean()))
        case .solar: return .solar(try solar(data))
        case .victronDevices: return .victron(try counted(data, stride: 19, limit: 4, victron))
        case .commandStatus:
            try data.requireLength(3)
            var r = ByteReader(data)
            return .commandStatus(CommandStatus(command: CommandCode(try r.u8()), channelByte: try r.u8(),
                                                result: ResultCode(try r.u8())))
        case .wifiStatus:
            try data.requireLength(50)
            return .wifiNeutral([UInt8](data))
        case .mqttConfig:
            try data.requireLength(48)
            return .mqttNeutral([UInt8](data))
        case .labels:
            return .labels(try counted(data, stride: 9, limit: BMUCharacteristic.maxChannels) {
                zeroPadded(try $0.take(9))
            })
        case .deviceName:
            try data.requireLength(32)
            return .deviceName(zeroPadded([UInt8](data)))
        case .parkSummary: return .parkSummary(try parkSummary(data))
        case .parkChannels: return .parkChannels(try parkChannels(data))
        case .parkSession: return .parkSession(try parkSession(data))
        case .smartShunt(let ss): return .smartShunt(try smartShunt(ss, data))
        case .switchControl, .actions, .rintTrigger, .thresholds, .wifiConfig:
            throw DecodeError.notReadable
        }
    }

    /// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF, no reflection) of the whole
    /// 0x003D value. docs/ble-protocol.md, 0x003C offset 16.
    static func crc16(_ data: Data) -> UInt16 {
        var crc: UInt16 = 0xFFFF
        for byte in data {
            crc ^= UInt16(byte) << 8
            for _ in 0..<8 {
                crc = crc & 0x8000 != 0 ? (crc << 1) ^ 0x1021 : crc << 1
            }
        }
        return crc
    }

    /// Decodes a summary and the channel table it describes, or throws.
    static func verifyPark(summary: Data, channels: Data) throws -> (ParkSummary, [ParkChannel]) {
        let decodedSummary = try parkSummary(summary)
        let actual = crc16(channels)
        guard actual == decodedSummary.channelsCRC else {
            throw DecodeError.crcMismatch(expected: decodedSummary.channelsCRC, actual: actual)
        }
        return (decodedSummary, try parkChannels(channels))
    }

    // MARK: - Layouts

    private static func battery(_ data: Data) throws -> BatteryTelemetry {
        try data.requireLength(18)
        var r = ByteReader(data)
        return BatteryTelemetry(voltageMv: try r.i32(), currentMa: try r.i32(), state: ChannelState(try r.u8()),
                                ahDischargeMah: try r.i32(), ahChargeMah: try r.i32(), switchCountRaw: try r.u8())
    }

    private static func rint(_ r: inout ByteReader) throws -> RintMeasurement {
        RintMeasurement(rOhmicTenthMilliohm: try r.u16(), rTotalTenthMilliohm: try r.u16(), vLoadMv: try r.u16(),
                        vOcvMv: try r.u16(), iLoadMa: try r.i16(), isValid: try r.boolean())
    }

    private static func soh(_ r: inout ByteReader) throws -> SOHEstimate {
        SOHEstimate(percentRaw: try r.u8(), rOhmicTenthMilliohm: try r.u16(), rTotalTenthMilliohm: try r.u16(),
                    rintValid: try r.boolean(), confidence: try r.u8())
    }

    private static func solar(_ data: Data) throws -> SolarData {
        try data.requireLength(15)
        var r = ByteReader(data)
        return SolarData(batteryVoltageMv: try r.i16(), batteryCurrentMa: try r.i16(), panelVoltageMv: try r.u16(),
                         panelPowerW: try r.u16(), chargeState: ChargeState(try r.u8()), errorCode: try r.u8(),
                         yieldTodayWh: try r.u32(), isValid: try r.boolean())
    }

    private static func victron(_ r: inout ByteReader) throws -> VictronDevice {
        VictronDevice(recordType: try r.u8(), address: try r.take(6), isDecrypted: try r.boolean(),
                      data: try r.take(10), rssi: try r.i8())
    }

    private static func parkSummary(_ data: Data) throws -> ParkSummary {
        try requireVersion(data)
        try data.requireLength(18)
        var r = ByteReader(data)
        _ = try r.u8()
        return ParkSummary(flags: ParkFlags(rawValue: try r.u8()), lostBoards: try r.u8(),
                           overloadWorstRaw: try r.u8(), chemistry: Chemistry(try r.u8()), lowCutMv: try r.u16(),
                           highCutMv: try r.u16(), returnMv: try r.u16(), reversibleCurrentMa: try r.u16(),
                           errorCurrentMa: try r.u16(), channelCount: try r.u8(), channelsCRC: try r.u16())
    }

    private static func parkChannels(_ data: Data) throws -> [ParkChannel] {
        try requireVersion(data)
        var r = ByteReader(data)
        _ = try r.u8()
        let count = Int(try r.u8())
        guard count <= BMUCharacteristic.maxChannels else { throw DecodeError.tooManyEntries(count) }
        try data.requireLength(2 + 5 * count)
        return try (0..<count).map { _ in
            ParkChannel(state: ChannelState(try r.u8()), flags: ChannelFlags(rawValue: try r.u8()),
                        cutCause: CutCause(try r.u8()), errorCause: CutCause(try r.u8()), reconnects: try r.u8())
        }
    }

    private static func parkSession(_ data: Data) throws -> PairingSession {
        try requireVersion(data)
        try data.requireLength(11)
        var r = ByteReader(data)
        _ = try r.u8()
        return PairingSession(refusalCounter: try r.u8(), refusalCommandRaw: try r.u8(),
                              refusalChannelRaw: try r.u8(), refusalCause: RefusalCause(try r.u8()),
                              isWindowOpen: try r.boolean(), windowRemainingSeconds: try r.u16(),
                              codeFailures: try r.u8(), bonds: try r.u8(), bondCapacity: try r.u8())
    }

    /// docs/ble-protocol.md, "SmartShunt emulation".
    private static func smartShunt(_ ss: UInt8, _ data: Data) throws -> SmartShuntValue {
        var r = ByteReader(data)
        switch ss {
        case 0x11: try data.requireLength(2); return .voltageCentiV(try r.u16())
        case 0x12: try data.requireLength(2); return .current(try r.i16())
        case 0x13: try data.requireLength(2); return .socCentiPercent(try r.u16())
        case 0x14: try data.requireLength(4); return .consumedDeciAh(try r.i32())
        case 0x15: try data.requireLength(2); return .timeToGo(try r.u16())
        case 0x16: try data.requireLength(2); return .temperatureCentiK(try r.i16())
        case 0x17: try data.requireLength(2); return .alarms(try r.u16())
        case 0x20: return .model(try ascii(data))
        case 0x21: return .serial(try ascii(data))
        default: throw DecodeError.notReadable
        }
    }

    // MARK: - Shapes

    private static func requireVersion(_ data: Data) throws {
        guard let version = data.first else { throw DecodeError.invalidLength(0) }
        guard version == parkFormatVersion else { throw DecodeError.unsupportedVersion(version) }
    }

    private static func word(_ data: Data) throws -> UInt32 {
        try data.requireLength(4)
        var r = ByteReader(data)
        return try r.u32()
    }

    /// Tables without a count byte (0x0039, 0x003A).
    private static func table<T>(_ data: Data, stride: Int, _ entry: (inout ByteReader) throws -> T) throws -> [T] {
        let count = data.count / stride
        guard data.count % stride == 0, count <= BMUCharacteristic.maxChannels else {
            throw DecodeError.invalidLength(data.count)
        }
        var r = ByteReader(data)
        return try (0..<count).map { _ in try entry(&r) }
    }

    /// Tables with a leading u8 count (0x0026, 0x0036, 0x003B).
    private static func counted<T>(_ data: Data, stride: Int, limit: Int,
                                   _ entry: (inout ByteReader) throws -> T) throws -> [T] {
        var r = ByteReader(data)
        let count = Int(try r.u8())
        guard count <= limit else { throw DecodeError.tooManyEntries(count) }
        try data.requireLength(1 + stride * count)
        return try (0..<count).map { _ in try entry(&r) }
    }

    private static func ascii(_ data: Data) throws -> String {
        guard !data.isEmpty else { throw DecodeError.invalidLength(0) }
        guard data.allSatisfy({ $0 >= 0x20 && $0 < 0x7F }) else { throw DecodeError.invalidText }
        return String(decoding: data, as: UTF8.self)
    }

    /// Zero-padded names. The firmware accepts any bytes in a label, so invalid
    /// UTF-8 is replaced rather than failing the whole table.
    private static func zeroPadded(_ bytes: [UInt8]) -> String {
        String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
    }
}
