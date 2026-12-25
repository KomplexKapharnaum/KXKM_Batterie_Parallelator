import Foundation
import Testing
@testable import KXKMBmu

private typealias F = FrameFile.Field

private func flag(_ value: Bool) -> F { .int(value ? 1 : 0) }
private func n<T: BinaryInteger>(_ value: T) -> F { .int(Int(value)) }

/// Turns a decoded value into the field names of the reference file.
private func fields(of value: BMUValue) -> [String: F] {
    var out: [String: F] = [:]
    switch value {
    case .battery(_, let b):
        out = ["voltage_mv": n(b.voltageMv), "current_ma": n(b.currentMa), "state": n(b.state.raw),
               "ah_discharge_mah": n(b.ahDischargeMah), "ah_charge_mah": n(b.ahChargeMah),
               "nb_switch": n(b.switchCountRaw)]
    case .rint(let list):
        for (i, r) in list.enumerated() {
            out["ch\(i).r_ohmic_mohm_x10"] = n(r.rOhmicTenthMilliohm)
            out["ch\(i).r_total_mohm_x10"] = n(r.rTotalTenthMilliohm)
            out["ch\(i).v_load_mv"] = n(r.vLoadMv)
            out["ch\(i).v_ocv_mv"] = n(r.vOcvMv)
            out["ch\(i).i_load_ma"] = n(r.iLoadMa)
            out["ch\(i).valid"] = flag(r.isValid)
        }
    case .soh(let list):
        for (i, s) in list.enumerated() {
            out["ch\(i).soh_pct"] = n(s.percentRaw)
            out["ch\(i).r_ohmic_mohm_x10"] = n(s.rOhmicTenthMilliohm)
            out["ch\(i).r_total_mohm_x10"] = n(s.rTotalTenthMilliohm)
            out["ch\(i).rint_valid"] = flag(s.rintValid)
            out["ch\(i).soh_confidence"] = n(s.confidence)
        }
    case .balancer(let list):
        out["nb"] = n(list.count)
        for (i, b) in list.enumerated() {
            out["ch\(i).flags"] = n(b.flags)
            out["ch\(i).duty_pct"] = n(b.dutyPercent)
        }
    case .firmwareVersion(let v): out = ["version": .text(v)]
    case .freeHeap(let v): out = ["free_heap": n(v)]
    case .uptime(let v): out = ["uptime_s": n(v)]
    case .ipNeutral(let v): out = ["ip_neutral": .text(v)]
    case .topology(let t):
        out = ["nb_ina": n(t.channelCount), "nb_tca": n(t.boardCount), "valid": flag(t.isValid)]
    case .solar(let s):
        out = ["battery_voltage_mv": n(s.batteryVoltageMv), "battery_current_ma": n(s.batteryCurrentMa),
               "panel_voltage_mv": n(s.panelVoltageMv), "panel_power_w": n(s.panelPowerW),
               "charge_state": n(s.chargeState.raw), "error_code": n(s.errorCode),
               "yield_today_wh": n(s.yieldTodayWh), "valid": flag(s.isValid)]
    case .victron(let list):
        out["nb"] = n(list.count)
        for (i, d) in list.enumerated() {
            out["dev\(i).record_type"] = n(d.recordType)
            out["dev\(i).mac"] = .text(Data(d.address).hexString)
            out["dev\(i).decrypted"] = flag(d.isDecrypted)
            out["dev\(i).data"] = .text(Data(d.data).hexString)
            out["dev\(i).rssi"] = n(d.rssi)
        }
    case .commandStatus(let s):
        out = ["last_cmd": n(s.command.raw), "battery_idx": n(s.channelByte), "result": n(s.result.raw)]
    case .wifiNeutral(let bytes), .mqttNeutral(let bytes):
        out = ["neutral": .text(Data(bytes).hexString)]
    case .labels(let labels):
        out["nb"] = n(labels.count)
        for (i, label) in labels.enumerated() { out["ch\(i).label"] = .text(label) }
    case .deviceName(let name): out = ["device_name": .text(name)]
    case .parkSummary(let s):
        out = ["version": .int(1), "flags": n(s.flags.rawValue), "lost_boards": n(s.lostBoards),
               "overload_worst": n(s.overloadWorstRaw), "chemistry": n(s.chemistry.raw),
               "low_cut_mv": n(s.lowCutMv), "high_cut_mv": n(s.highCutMv), "return_mv": n(s.returnMv),
               "reversible_ma": n(s.reversibleCurrentMa), "error_ma": n(s.errorCurrentMa),
               "nb_channels": n(s.channelCount), "channels_crc16": n(s.channelsCRC)]
    case .parkChannels(let channels):
        out = ["version": .int(1), "nb_channels": n(channels.count)]
        for (i, c) in channels.enumerated() {
            out["ch\(i).state"] = n(c.state.raw)
            out["ch\(i).flags"] = n(c.flags.rawValue)
            out["ch\(i).cut_cause"] = n(c.cutCause.raw)
            out["ch\(i).error_cause"] = n(c.errorCause.raw)
            out["ch\(i).reconnects"] = n(c.reconnects)
        }
    case .parkSession(let s):
        out = ["version": .int(1), "refusal_count": n(s.refusalCounter), "refusal_cmd": n(s.refusalCommandRaw),
               "refusal_channel": n(s.refusalChannelRaw), "refusal_cause": n(s.refusalCause.raw),
               "window_open": flag(s.isWindowOpen), "window_remaining_s": n(s.windowRemainingSeconds),
               "code_failures": n(s.codeFailures), "bonds": n(s.bonds), "bond_capacity": n(s.bondCapacity)]
    case .smartShunt(let v):
        switch v {
        case .voltageCentiV(let x): out = ["voltage_cv": n(x)]
        case .current(let x): out = ["current": n(x)]
        case .socCentiPercent(let x): out = ["soc_x100": n(x)]
        case .consumedDeciAh(let x): out = ["consumed_dah": n(x)]
        case .timeToGo(let x): out = ["time_to_go": n(x)]
        case .temperatureCentiK(let x): out = ["temperature_ck": n(x)]
        case .alarms(let x): out = ["alarm": n(x)]
        case .model(let x): out = ["model": .text(x)]
        case .serial(let x): out = ["serial": .text(x)]
        }
    }
    return out
}

private let park003C = BMUUUID.bmu(0x003C)
private let park003D = BMUUUID.bmu(0x003D)

@Suite struct ReferenceFrameTests {
    @Test func fileIsTheExpectedContract() {
        #expect(FrameFile.caseNames.count >= 33)
        #expect(Set(FrameFile.caseNames).count == FrameFile.caseNames.count)
    }

    @Test(arguments: FrameFile.caseNames)
    func decodesEveryFieldOfCase(_ name: String) throws {
        let testCase = try #require(FrameFile.shared.cases.first { $0.name == name })
        #expect(!testCase.characteristics.isEmpty)
        var summary: Data?
        var channels: Data?
        for frame in testCase.characteristics {
            let characteristic = try #require(frame.characteristic, "no decoder for \(frame.uuid)")
            let data = Data(hex: frame.bytes)
            let decoded = fields(of: try BMUDecoder.decode(characteristic, data))
            let differences = Set(decoded.keys).union(frame.fields.keys)
                .filter { decoded[$0] != frame.fields[$0] }.sorted()
                .map { "\($0): decoded \(decoded[$0]?.description ?? "-"), expected \(frame.fields[$0]?.description ?? "-")" }
            #expect(differences.isEmpty, "\(name) \(frame.uuid): \(differences.prefix(5))")
            if frame.uuid == park003C { summary = data }
            if frame.uuid == park003D { channels = data }
        }
        if let summary, let channels {
            _ = try BMUDecoder.verifyPark(summary: summary, channels: channels)
        }
    }
}

@Suite struct BadFrameTests {
    static let fixedSize: [(BMUCharacteristic, Int)] = [
        (.battery(channel: 0), 18), (.freeHeap, 4), (.uptime, 4), (.topology, 3), (.solar, 15),
        (.commandStatus, 3), (.wifiStatus, 50), (.mqttConfig, 48), (.deviceName, 32),
        (.parkSummary, 18), (.parkSession, 11), (.smartShunt(0x11), 2), (.smartShunt(0x14), 4),
    ]

    private func valid(_ characteristic: BMUCharacteristic) -> Data {
        FrameFile.frame("healthy_4", characteristic.uuidString)
    }

    @Test(arguments: 0..<BadFrameTests.fixedSize.count)
    func truncatedAndOversizedFixedFrames(_ index: Int) throws {
        let (characteristic, size) = Self.fixedSize[index]
        var data = FrameFile.shared.cases[1].characteristics
            .first { $0.characteristic == characteristic }.map { Data(hex: $0.bytes) } ?? Data()
        #expect(data.count == size)
        #expect(throws: DecodeError.invalidLength(size - 1)) { try BMUDecoder.decode(characteristic, data.dropLast()) }
        data.append(0)
        #expect(throws: DecodeError.invalidLength(size + 1)) { try BMUDecoder.decode(characteristic, data) }
    }

    @Test(arguments: [BMUCharacteristic.rintResults, .soh, .balancer, .victronDevices, .labels, .parkChannels])
    func truncatedAndOversizedTables(_ characteristic: BMUCharacteristic) {
        let good = characteristic == .victronDevices
            ? FrameFile.frame("healthy_16", characteristic.uuidString) : valid(characteristic)
        #expect(throws: DecodeError.self) { try BMUDecoder.decode(characteristic, good.dropLast()) }
        #expect(throws: DecodeError.self) { try BMUDecoder.decode(characteristic, good + Data([0])) }
    }

    @Test func countByteAddedInFrontOfSOHFails() {
        #expect(throws: DecodeError.self) { try BMUDecoder.decode(.soh, Data([4]) + valid(.soh)) }
    }

    @Test(arguments: [BMUCharacteristic.parkSummary, .parkChannels, .parkSession])
    func unknownFormatVersion(_ characteristic: BMUCharacteristic) {
        var data = valid(characteristic)
        data[0] = 2
        #expect(throws: DecodeError.unsupportedVersion(2)) { try BMUDecoder.decode(characteristic, data) }
    }

    @Test func wrongCRC() {
        var channels = valid(.parkChannels)
        channels[2] = 1
        #expect(throws: DecodeError.self) { try BMUDecoder.verifyPark(summary: valid(.parkSummary), channels: channels) }
    }

    @Test func crcCheckValue() {
        // CRC-16/CCITT-FALSE check value of "123456789".
        #expect(BMUDecoder.crc16(Data("123456789".utf8)) == 0x29B1)
    }

    @Test func outOfRangeEnumerationsAreKeptAsUnknown() throws {
        var battery = valid(.battery(channel: 0))
        battery[8] = 9
        guard case .battery(_, let telemetry) = try BMUDecoder.decode(.battery(channel: 0), battery) else {
            Issue.record("not a battery"); return
        }
        #expect(telemetry.state == .unknown(9))

        var channels = valid(.parkChannels)
        channels[2] = 7
        channels[4] = 99
        guard case .parkChannels(let list) = try BMUDecoder.decode(.parkChannels, channels) else {
            Issue.record("not channels"); return
        }
        #expect(list[0].state == .unknown(7))
        #expect(list[0].cutCause == .unknown(99))

        guard case .commandStatus(let status) = try BMUDecoder.decode(.commandStatus, Data([9, 1, 8])) else {
            Issue.record("not a status"); return
        }
        #expect(status.command == .unknown(9))
        #expect(status.result == .unknown(8))

        var session = valid(.parkSession)
        session[4] = 200
        guard case .parkSession(let pairing) = try BMUDecoder.decode(.parkSession, session) else {
            Issue.record("not a session"); return
        }
        #expect(pairing.refusalCause == .unknown(200))
    }

    @Test func booleanOutOfRange() {
        var solar = valid(.solar)
        solar[14] = 2
        #expect(throws: DecodeError.invalidBoolean(2)) { try BMUDecoder.decode(.solar, solar) }
    }

    @Test func emptyFramesNeverProduceAValue() {
        let characteristics: [BMUCharacteristic] = [
            .battery(channel: 0), .balancer, .firmwareVersion, .freeHeap, .labels, .parkSummary,
            .parkChannels, .victronDevices, .commandStatus,
        ]
        for characteristic in characteristics {
            #expect(throws: DecodeError.self) { try BMUDecoder.decode(characteristic, Data()) }
        }
    }

    @Test(arguments: [BMUCharacteristic.switchControl, .actions, .rintTrigger, .thresholds, .wifiConfig])
    func writeOnlyCharacteristicsHaveNoValue(_ characteristic: BMUCharacteristic) {
        #expect(throws: DecodeError.notReadable) { try BMUDecoder.decode(characteristic, Data([0, 0])) }
    }

    @Test func notAvailableIsNotZero() throws {
        let unavailable = FrameFile.frame("unavailable", BMUCharacteristic.battery(channel: 0).uuidString)
        guard case .battery(_, let b) = try BMUDecoder.decode(.battery(channel: 0), unavailable) else {
            Issue.record("not a battery"); return
        }
        #expect(b.measuredVoltageMv == nil)
        #expect(b.measuredCurrentMa == nil)
        guard case .soh(let soh) = try BMUDecoder.decode(.soh, FrameFile.frame("unavailable", BMUCharacteristic.soh.uuidString)),
              case .rint(let rint) = try BMUDecoder.decode(.rintResults, FrameFile.frame("unavailable", BMUCharacteristic.rintResults.uuidString))
        else { Issue.record("tables"); return }
        #expect(soh[0].percent == nil)
        #expect(!rint[0].wasMeasured)
    }
}
