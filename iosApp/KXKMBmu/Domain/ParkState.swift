import Foundation

/// Park-wide alerts, in the order of the screen specification, part 4.2.
enum ParkAlert: Equatable, Hashable, Sendable {
    case strayConduction(channels: [Int])
    case fleetOverload(worstChannel: Int?)
    case cutUnconfirmed(channels: [Int])
    case latchStoreLost
    case boardRemovalPending(boards: [Int])
    case topologyInconsistent
}

/// The park as the screens consume it, rebuilt from decoded values only.
struct ParkState: Equatable, Sendable {
    var isLinked = false
    /// Readings older than this come from before the current link.
    var linkedSince: Date?
    var deviceName: Stamped<String>?
    var firmwareVersion: Stamped<String>?
    var freeHeap: Stamped<UInt32>?
    var uptime: Stamped<UInt32>?
    var topology: Stamped<SystemTopology>?
    var solar: Stamped<SolarData>?
    var victron: Stamped<[VictronDevice]>?
    var labels: Stamped<[String]>?
    var rint: Stamped<[RintMeasurement]>?
    var soh: Stamped<[SOHEstimate]>?
    var telemetry: [Int: Stamped<BatteryTelemetry>] = [:]
    var summary: Stamped<ParkSummary>?
    var parkChannels: Stamped<[ParkChannel]>?
    var session: Stamped<PairingSession>?
    /// Channels whose last reading was a single "0 V, disconnected" glitch.
    private var suspectChannels: Set<Int> = []

    var channelCount: Int {
        if let topology { return min(Int(topology.value.channelCount), BMUCharacteristic.maxChannels) }
        return parkChannels?.value.count ?? 0
    }

    /// Values without a domain meaning (status, neutral, SmartShunt) are ignored.
    mutating func apply(_ value: BMUValue, at date: Date) {
        switch value {
        case .battery(let channel, let reading): apply(reading, channel: channel, at: date)
        case .deviceName(let v): deviceName = Stamped(value: v, receivedAt: date)
        case .firmwareVersion(let v): firmwareVersion = Stamped(value: v, receivedAt: date)
        case .freeHeap(let v): freeHeap = Stamped(value: v, receivedAt: date)
        case .uptime(let v): uptime = Stamped(value: v, receivedAt: date)
        case .topology(let v): topology = Stamped(value: v, receivedAt: date)
        case .solar(let v): solar = Stamped(value: v, receivedAt: date)
        case .victron(let v): victron = Stamped(value: v, receivedAt: date)
        case .labels(let v): labels = Stamped(value: v, receivedAt: date)
        case .rint(let v): rint = Stamped(value: v, receivedAt: date)
        case .soh(let v): soh = Stamped(value: v, receivedAt: date)
        case .parkSession(let v): session = Stamped(value: v, receivedAt: date)
        // The summary and the channel table are applied together, CRC checked.
        case .parkSummary, .parkChannels, .balancer, .commandStatus, .ipNeutral, .wifiNeutral,
             .mqttNeutral, .smartShunt:
            break
        }
    }

    mutating func applyPark(_ summary: ParkSummary, _ channels: [ParkChannel], at date: Date) {
        self.summary = Stamped(value: summary, receivedAt: date)
        parkChannels = Stamped(value: channels, receivedAt: date)
    }

    /// A lone internal read miss publishes 0 V and state 1: the previous reading
    /// is kept until a second one confirms it (screen specification, 4.3).
    private mutating func apply(_ reading: BatteryTelemetry, channel: Int, at date: Date) {
        let looksLikeGlitch = reading.voltageMv == 0 && reading.state == .disconnected
        if looksLikeGlitch, let previous = telemetry[channel], previous.value.voltageMv != 0,
           !suspectChannels.contains(channel) {
            suspectChannels.insert(channel)
            return
        }
        suspectChannels.remove(channel)
        telemetry[channel] = Stamped(value: reading, receivedAt: date)
    }

    func parkChannel(_ channel: Int) -> ParkChannel? {
        guard let list = parkChannels?.value, list.indices.contains(channel) else { return nil }
        return list[channel]
    }

    func status(of channel: Int) -> ChannelStatus {
        ChannelStatus.derive(telemetry: telemetry[channel]?.value, park: parkChannel(channel),
                             parkFlags: summary?.value.flags ?? [])
    }

    func label(of channel: Int) -> String? {
        guard let list = labels?.value, list.indices.contains(channel), !list[channel].isEmpty else { return nil }
        return list[channel]
    }

    /// Oldest of the two readings a channel is displayed from; nil if never read.
    func channelReadAt(_ channel: Int) -> Date? {
        guard let t = telemetry[channel]?.receivedAt, let p = parkChannels?.receivedAt,
              parkChannel(channel) != nil else { return nil }
        return min(t, p)
    }

    /// True once every channel has been read on the current link.
    var allChannelsReadOnThisLink: Bool {
        guard let linkedSince, channelCount > 0 else { return false }
        return (0..<channelCount).allSatisfy { channelReadAt($0).map { $0 >= linkedSince } ?? false }
    }

    func isStale(channel: Int, at now: Date) -> Bool {
        guard isLinked, let date = channelReadAt(channel) else { return true }
        return now.timeIntervalSince(date) > RefreshClass.live.staleAfter
    }

    /// False when the park state was never read: screens must then say that
    /// alerts are unavailable, never "no alert".
    var alertsAvailable: Bool { summary != nil && parkChannels != nil }

    var alerts: [ParkAlert] {
        var out: [ParkAlert] = []
        let indices = Array(0..<channelCount)
        let stray = indices.filter { parkChannel($0)?.flags.contains(.stray) == true }
        if !stray.isEmpty { out.append(.strayConduction(channels: stray)) }
        if let summary = summary?.value, summary.flags.contains(.fleetOverload) {
            out.append(.fleetOverload(worstChannel: summary.overloadWorstChannel))
        }
        let unconfirmed = indices.filter { status(of: $0).kind == .cutUnconfirmed }
        if !unconfirmed.isEmpty { out.append(.cutUnconfirmed(channels: unconfirmed)) }
        if summary?.value.flags.contains(.latchStoreLost) == true { out.append(.latchStoreLost) }
        if let summary = summary?.value, summary.flags.contains(.boardRemovalPending) {
            out.append(.boardRemovalPending(boards: summary.lostBoardIndices))
        }
        if topology?.value.isValid == false { out.append(.topologyInconsistent) }
        return out
    }

    var lockedChannels: [Int] { (0..<channelCount).filter { parkChannel($0)?.state == .locked } }
    var waitingChannels: [Int] {
        (0..<channelCount).filter { parkChannel($0)?.flags.contains(.waitingReturn) == true }
    }
}
