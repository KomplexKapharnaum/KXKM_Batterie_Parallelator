import Foundation

/// Current above which a channel said to be open is not (framing document C2/C3,
/// firmware BMU_STRAY_* threshold).
let openCurrentLimitMa: Int32 = 500

/// What the app says about a channel. One per channel, by the priority order of
/// the screen specification, part 4.3.
enum ChannelKind: CaseIterable, Sendable {
    case reading, cutUnconfirmed, error, locked, stray, setAside, sensorSilent, unknownState
    case noMeasurement, operatorStop, onPending, connected, reconnecting, waitingRecharge
    case returnSuspended, cut
}

struct ChannelStatus: Equatable, Sendable {
    var kind: ChannelKind
    /// Kept as a second word next to ERROR, LOCKED or an unconfirmed cut.
    var isStray = false
    var isSetAside = false
    var cutCause: CutCause = .none
    var errorCause: CutCause = .none
    var rawState: UInt8 = 0
    var voltageMv: Int32?
    var currentMa: Int32?
    var reconnects: UInt8 = 0

    /// Needs both the telemetry and the park entry: without the park flags
    /// neither a stray conduction nor an unconfirmed opening can be excluded.
    static func derive(telemetry: BatteryTelemetry?, park: ParkChannel?, parkFlags: ParkFlags) -> ChannelStatus {
        guard let telemetry, let park else { return ChannelStatus(kind: .reading) }
        let flags = park.flags
        var status = ChannelStatus(kind: .reading)
        status.isStray = flags.contains(.stray)
        status.isSetAside = flags.contains(.setAside)
        status.cutCause = park.cutCause
        status.errorCause = park.errorCause
        status.rawState = park.state.raw
        status.voltageMv = telemetry.measuredVoltageMv
        status.currentMa = telemetry.measuredCurrentMa
        status.reconnects = park.reconnects
        status.kind = kind(telemetry: telemetry, park: park, parkFlags: parkFlags)
        return status
    }

    private static func kind(telemetry: BatteryTelemetry, park: ParkChannel, parkFlags: ParkFlags) -> ChannelKind {
        let flags = park.flags
        let openStates: [ChannelState] = [.disconnected, .error, .locked]
        // State and current of the same frame: no false doubt between two reads.
        let saidOpen = openStates.contains(telemetry.state)
        // abs on the magnitude: Int32.min must not trap.
        let carriesCurrent = (telemetry.measuredCurrentMa?.magnitude ?? 0) >= openCurrentLimitMa.magnitude
        if flags.contains(.openingNotConfirmed) || (saidOpen && !flags.contains(.stray) && carriesCurrent) {
            return .cutUnconfirmed
        }
        // 0x0010 and 0x003D arrive separately: "cut" or "connected" is only said
        // when both agree, otherwise wait for the next reading.
        if openStates.contains(telemetry.state) != openStates.contains(park.state) { return .reading }
        if park.state == .error { return .error }
        if park.state == .locked { return .locked }
        if flags.contains(.stray) { return .stray }
        if flags.contains(.setAside) { return .setAside }
        if flags.contains(.held) { return .sensorSilent }
        if case .unknown = park.state { return .unknownState }
        if telemetry.measuredVoltageMv == nil { return .noMeasurement }
        switch park.state {
        case .connected: return .connected
        case .reconnecting: return .reconnecting
        default: break
        }
        if flags.contains(.operatorStop) { return .operatorStop }
        if flags.contains(.onPending) { return .onPending }
        if flags.contains(.waitingReturn) { return .waitingRecharge }
        if parkFlags.contains(.autoCloseSuspended) { return .returnSuspended }
        return .cut
    }
}

/// What a re-read proves after a command.
enum ChannelProof {
    /// Framing document C2: every condition, or the cut is not confirmed.
    static func isOpen(_ telemetry: BatteryTelemetry, _ park: ParkChannel) -> Bool {
        let openStates: [ChannelState] = [.disconnected, .error, .locked]
        return openStates.contains(telemetry.state) && openStates.contains(park.state)
            && telemetry.measuredVoltageMv != nil
            && telemetry.currentMa.magnitude < openCurrentLimitMa.magnitude
            && !park.flags.contains(.stray) && !park.flags.contains(.openingNotConfirmed)
    }

    static func isClosed(_ telemetry: BatteryTelemetry, _ park: ParkChannel) -> Bool {
        let closedStates: [ChannelState] = [.connected, .reconnecting]
        return closedStates.contains(telemetry.state) && closedStates.contains(park.state)
            && !park.flags.contains(.openingNotConfirmed)
    }
}
