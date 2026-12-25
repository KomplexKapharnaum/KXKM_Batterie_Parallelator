import Foundation
import Testing
import UIKit
@testable import KXKMBmu

@Suite @MainActor struct DomainTests {
    private func state(_ name: String) throws -> ParkState {
        try Harness(case: name).session.state
    }

    @Test func referenceCasesGiveTheExpectedStates() throws {
        // The fixtures carry 1.5 A on latched channels: the cut is doubted first,
        // and both words are shown (screen specification 4.3).
        let error = try state("error_with_cause").status(of: 1)
        #expect(error.kind == .cutUnconfirmed)
        #expect(Catalog.label(for: error) == "Erreur, coupure non confirmée")
        #expect(error.errorCause == .overcurrent)
        #expect(Catalog.label(for: try state("locked").status(of: 2)) == "Verrouillée, coupure non confirmée")
        #expect(try state("waiting_return").status(of: 1).errorCause == CutCause.none)
        #expect(try state("on_pending").status(of: 0).kind == .cutUnconfirmed,
                "state 1 with 1.5 A: the firmware fixture current cannot prove a cut (C3)")
        #expect(try state("unavailable").status(of: 0).kind == .noMeasurement)
        #expect(try state("unavailable").status(of: 0).voltageMv == nil)
    }

    @Test func strayChannelIsNeverSaidCut() throws {
        let park = try state("stray_channel")
        #expect(park.status(of: 3).kind == .stray)
        #expect(Catalog.actions(for: park.status(of: 3)).isEmpty)
        #expect(park.alerts.first == .strayConduction(channels: [3]))
    }

    @Test func parkAlertsOfTheReferenceCases() throws {
        #expect(try state("fleet_overload").alerts.contains(.fleetOverload(worstChannel: 2)))
        #expect(try state("store_lost").alerts.contains(.latchStoreLost))
        let lost = try state("board_lost")
        #expect(lost.alerts.contains(.boardRemovalPending(boards: [1])))
        #expect(lost.alerts.contains(.topologyInconsistent))
        #expect(lost.status(of: 4).kind == .cutUnconfirmed)
    }

    /// Priority of the screen specification 4.3, on synthetic channels.
    @Test(arguments: [
        (UInt8(3), UInt8(0x02), Int32(26000), Int32(0), ChannelKind.cutUnconfirmed),
        (1, 0x00, 26000, 800, .cutUnconfirmed),
        (1, 0x00, 26000, -800, .cutUnconfirmed),
        (1, 0x00, 26000, 499, .cut),
        (3, 0x08, 26000, 800, .error),
        (4, 0x08, 26000, 800, .locked),
        (1, 0x08, 26000, 800, .stray),
        (1, 0x04, 26000, 0, .setAside),
        (1, 0x80, 26000, 0, .sensorSilent),
        (1, 0x00, 0, 0, .noMeasurement),
        (1, 0x01, 26000, 0, .operatorStop),
        (1, 0x20, 26000, 0, .onPending),
        (0, 0x01, 26000, 0, .connected),
        (2, 0x00, 26000, 0, .reconnecting),
        (1, 0x10, 25000, 0, .waitingRecharge),
        (9, 0x00, 26000, 0, .unknownState),
    ])
    func priority(state: UInt8, flags: UInt8, voltage: Int32, current: Int32, expected: ChannelKind) {
        let telemetry = BatteryTelemetry(voltageMv: voltage, currentMa: current, state: ChannelState(state),
                                         ahDischargeMah: 0, ahChargeMah: 0, switchCountRaw: 0)
        let park = ParkChannel(state: ChannelState(state), flags: ChannelFlags(rawValue: flags), cutCause: .none,
                               errorCause: .none, reconnects: 0)
        #expect(ChannelStatus.derive(telemetry: telemetry, park: park, parkFlags: []).kind == expected)
    }

    @Test func withoutTheParkEntryNothingIsAsserted() {
        let telemetry = BatteryTelemetry(voltageMv: 26000, currentMa: 0, state: .disconnected,
                                         ahDischargeMah: 0, ahChargeMah: 0, switchCountRaw: 0)
        #expect(ChannelStatus.derive(telemetry: telemetry, park: nil, parkFlags: []).kind == .reading)
    }

    @Test(arguments: [(ChannelState.connected, ChannelState.disconnected), (.disconnected, .connected),
                      (.disconnected, .reconnecting)])
    func neitherCutNorConnectedWhileTheTwoReadingsDisagree(_ telemetryState: ChannelState, _ parkState: ChannelState) {
        let telemetry = BatteryTelemetry(voltageMv: 26000, currentMa: 0, state: telemetryState,
                                         ahDischargeMah: 0, ahChargeMah: 0, switchCountRaw: 0)
        let park = ParkChannel(state: parkState, flags: .present, cutCause: .none, errorCause: .none, reconnects: 0)
        #expect(ChannelStatus.derive(telemetry: telemetry, park: park, parkFlags: []).kind == .reading)
    }

    @Test func displayedStateIsMarkedUntilReadAfterTheCommand() throws {
        let h = try Harness()
        #expect(!h.session.readingPredatesCommand(channel: 0))
        h.sim.answersWrites = false
        h.sim.muted = [.battery(channel: 0)]
        try h.send(.switchOff(channel: 0))
        h.advance(4)
        #expect(h.session.readingPredatesCommand(channel: 0))
        #expect(!h.session.readingPredatesCommand(channel: 1))
        h.sim.muted = []
        h.advance(6)
        #expect(!h.session.readingPredatesCommand(channel: 0))
    }

    @Test func catalogCoversEveryStateWithoutAcknowledge() {
        for kind in ChannelKind.allCases {
            let text = Catalog.state(kind, returnMv: 25200)
            #expect(!text.label.isEmpty && !text.explanation.isEmpty)
            #expect(UIImage(systemName: text.symbol) != nil, "unknown SF Symbol \(text.symbol)")
        }
        #expect(Catalog.state(.error).actions.isEmpty)
        #expect(Catalog.state(.waitingRecharge, returnMv: 25200).explanation.contains("25,2 V"))
        #expect(CutCause.known.allSatisfy { !Catalog.cut($0).label.isEmpty })
        #expect(CutCause.known.allSatisfy { Catalog.errorCause($0).phoneAction == nil })
        #expect(RefusalCause.known.allSatisfy { !Catalog.refusal($0).isEmpty })
    }

    @Test func unverifiedCutIsNeverWordedAsDone() throws {
        let h = try Harness()
        h.sim.answersWrites = false
        let id = try h.send(.switchOff(channel: 0))
        h.sim.drop(.timeout)
        h.sim.pump()
        let record = try #require(h.session.record(id))
        #expect(!Catalog.outcome(record).contains("Coupée"))
    }
}
