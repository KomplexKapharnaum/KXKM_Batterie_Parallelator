import Foundation
import Testing
@testable import KXKMBmu

@Suite @MainActor struct CommandTests {
    @Test func nothingIsWrittenBeforeConfirmation() throws {
        let h = try Harness()
        let probeOnly = h.sim.writes.count
        _ = try h.session.request(.switchOff(channel: 0))
        #expect(h.sim.writes.count == probeOnly)
        #expect(h.session.tracker.records.isEmpty)
    }

    @Test func offIsVerifiedOnlyByALaterReading() throws {
        let h = try Harness()
        h.sim.onWrite = { [unowned h] _ in
            h.set(0, state: 1, flags: 0x41, current: 0, cut: 9)
            h.publish(0, 0, 0)
        }
        let id = try h.send(.switchOff(channel: 0))
        #expect(h.sim.writes.last?.data.hexString == "0000")
        #expect(h.phase(id) == .verifying)
        h.advance(1.5)
        #expect(h.phase(id) == .verifying, "a reading made less than 2 s after the result proves nothing")
        h.advance(3)
        #expect(h.outcome(id) == .verified)
    }

    @Test func offWithCurrentStillFlowingIsNotConfirmed() throws {
        let h = try Harness()
        h.sim.onWrite = { [unowned h] _ in
            h.set(0, state: 1, flags: 0x41, current: 800)
            h.publish(0, 0, 0)
        }
        let id = try h.send(.switchOff(channel: 0))
        h.advance(5)
        #expect(h.outcome(id) == .cutNotConfirmed)
        #expect(h.session.state.status(of: 0).kind == .cutUnconfirmed)
    }

    @Test func onAcceptedIsVerified() throws {
        let h = try Harness()
        h.set(1, state: 1, current: 0)
        h.sim.onWrite = { [unowned h] _ in
            h.publish(0, 1, 0)
            h.set(1, state: 2)
        }
        let id = try h.send(.switchOn(channel: 1))
        h.advance(3)
        #expect(h.outcome(id) == .verified)
    }

    @Test func onPendingThenAccepted() throws {
        let h = try Harness()
        h.set(1, state: 1, current: 0)
        h.answer(0, 1, 4)
        let id = try h.send(.switchOn(channel: 1))
        #expect(h.phase(id) == .pending)
        h.set(1, state: 1, flags: 0x60, current: 0)
        h.advance(8)
        #expect(h.phase(id) == .pending)
        #expect(h.session.state.status(of: 1).kind == .onPending)
        h.set(1, state: 0)
        h.publish(0, 1, 0)
        h.sim.pump()
        h.advance(3)
        #expect(h.outcome(id) == .verified)
    }

    @Test func pendingResultWithLostNotificationIsPolled() throws {
        let h = try Harness()
        h.set(1, state: 1, current: 0)
        h.answer(0, 1, 4)
        let id = try h.send(.switchOn(channel: 1))
        h.sim.values[.commandStatus] = h.status(0, 1, 0)
        h.set(1, state: 0, notify: false)
        h.advance(4)
        #expect(h.outcome(id) == .verified)
    }

    /// Every cause a BLE command can produce, with the reference frames of the
    /// firmware. Cause 12 is produced by no BLE command.
    nonisolated static let refusals: [(String, RefusalCause, ResultCode)] = [
        ("refused_error", .channelInError, .locked),
        ("refused_locked", .channelLocked, .locked),
        ("refused_fleet_overload", .fleetOverload, .locked),
        ("refused_store_lost", .latchStoreLost, .failed),
        ("refused_topology", .topologyInvalid, .failed),
        ("refused_voltage_range", .voltageOutOfRange, .failed),
        ("refused_bus_gap", .busGap, .failed),
        ("refused_reconnect_delay", .reconnectDelay, .failed),
        ("refused_set_aside", .setAside, .locked),
        ("refused_hold", .hotplugHold, .failed),
        ("refused_rint_busy", .rintRunning, .failed),
        ("refused_unknown", .unspecified, .failed),
        ("refused_current_range", .currentOutOfRange, .failed),
        ("refused_rate_limit", .onRateLimit, .failed),
    ]

    @Test(arguments: 0..<CommandTests.refusals.count)
    func refusalCarriesItsCause(_ index: Int) throws {
        let (name, cause, result) = Self.refusals[index]
        let h = try Harness()
        let frames = SimulatedTransport.frames(from: FrameFile.data, case: name)
        h.sim.onWrite = { [unowned h] _ in
            h.sim.values[.parkSession] = frames[.parkSession]!
            h.sim.notify(.commandStatus, frames[.commandStatus]!)
        }
        let id = try h.send(.switchOn(channel: 2))
        #expect(h.outcome(id) == .refused(result))
        #expect(h.session.record(id)?.refusalCause == cause)
        #expect(!Catalog.refusal(cause).isEmpty)
    }

    @Test func nothingConcernedOnFleetCharge() throws {
        let h = try Harness()
        let frames = SimulatedTransport.frames(from: FrameFile.data, case: "refused_charge_nothing_concerned")
        h.sim.onWrite = { [unowned h] _ in
            h.sim.values[.parkSession] = frames[.parkSession]!
            h.sim.notify(.commandStatus, frames[.commandStatus]!)
        }
        let id = try h.send(.chargeFleet)
        #expect(h.outcome(id) == .refused(.failed))
        #expect(h.session.record(id)?.refusalCause == .nothingConcerned)
    }

    @Test func invalidRequestCause() throws {
        let h = try Harness()
        let session = SimulatedTransport.frames(from: FrameFile.data, case: "refused_invalid_request")[.parkSession]!
        h.sim.onWrite = { [unowned h] _ in
            var data = session
            data[3] = 1
            h.sim.values[.parkSession] = data
            h.publish(0, 1, 1)
        }
        let id = try h.send(.switchOn(channel: 1))
        #expect(h.outcome(id) == .refused(.invalid))
        #expect(h.session.record(id)?.refusalCause == .invalidRequest)
    }

    @Test func refusalOfAnotherLinkIsNotAttributed() throws {
        let h = try Harness()
        // The counter does not move: the stored refusal is an old one.
        h.answer(0, 1, 3)
        let id = try h.send(.switchOn(channel: 1))
        #expect(h.outcome(id) == .refused(.failed))
        #expect(h.session.record(id)?.refusalCause == nil)
    }

    @Test func statusOfAnotherChannelIsIgnoredThenTimesOut() throws {
        let h = try Harness()
        h.answer(0, 3, 0)
        let id = try h.send(.switchOn(channel: 1))
        #expect(h.outcome(id) == nil)
        h.advance(4)
        #expect(h.outcome(id) == .noResponse)
    }

    @Test func noWriteResponseTimesOut() throws {
        let h = try Harness()
        h.sim.answersWrites = false
        let id = try h.send(.switchOff(channel: 0))
        h.advance(2.5)
        #expect(h.outcome(id) == nil)
        h.advance(1)
        #expect(h.outcome(id) == .noResponse)
    }

    @Test func pendingWithoutFinalResultTimesOut() throws {
        let h = try Harness()
        h.answer(0, 1, 4)
        let id = try h.send(.switchOn(channel: 1))
        h.advance(14)
        #expect(h.phase(id) == .pending)
        h.advance(2)
        #expect(h.outcome(id) == .noResponse)
    }

    @Test func linkLostDuringCommandAndNoResend() throws {
        let h = try Harness()
        h.sim.answersWrites = false
        let id = try h.send(.switchOff(channel: 0))
        let writes = h.sim.writes.count
        h.sim.drop(.timeout)
        h.sim.pump()
        #expect(h.outcome(id) == .linkLost)
        #expect(h.session.phase == .ready, "reconnects by itself")
        #expect(h.sim.writes.count == writes + 1, "only the pairing probe is written again")
        #expect(h.sim.writes.last == PairingProbe.write)
    }

    @Test func oneCommandAtATimeButOffAlwaysPasses() throws {
        let h = try Harness()
        h.set(1, state: 1, current: 0)
        h.answer(0, 1, 4)
        let on = try h.send(.switchOn(channel: 1))
        #expect(h.session.block(for: .switchOn(channel: 2)) == .busy)
        #expect(h.session.block(for: .unlockAll) == .busy)
        #expect(h.session.block(for: .switchOff(channel: 3)) == nil)

        h.answer(0, 1, 0)
        let off = try h.send(.switchOff(channel: 1))
        #expect(h.sim.writes.last?.data.hexString == "0100")
        #expect(h.outcome(on) == .superseded)
        #expect(h.phase(off) == .verifying)
    }

    @Test func offOfAnotherChannelLeavesThePendingOn() throws {
        let h = try Harness()
        h.set(1, state: 1, current: 0)
        h.answer(0, 1, 4)
        let on = try h.send(.switchOn(channel: 1))
        h.answer(0, 3, 0)
        let off = try h.send(.switchOff(channel: 3))
        #expect(h.phase(on) == .pending)
        #expect(h.phase(off) == .verifying)
    }

    @Test func twoClosingCommandsAreOneSecondApart() throws {
        let h = try Harness()
        h.answer(0, 1, 3)
        try h.send(.switchOn(channel: 1))
        #expect(h.session.block(for: .switchOn(channel: 2)) == .tooSoon)
        #expect(h.session.block(for: .switchOff(channel: 2)) == nil)
        h.advance(1)
        #expect(h.session.block(for: .switchOn(channel: 2)) == nil)
    }

    @Test func stateChangedWhileTheDialogWasOpen() throws {
        let h = try Harness()
        let pending = try h.session.request(.switchOn(channel: 1))
        h.set(1, state: 4)
        #expect(throws: CommandBlock.stateChanged) { try h.session.confirm(pending) }
        #expect(h.sim.writes.count == 1)
    }

    @Test func staleDataBlocksAllButOff() throws {
        let h = try Harness()
        h.sim.muted = [.battery(channel: 1), .parkChannels, .parkSummary]
        h.clock.now += 7
        #expect(h.session.block(for: .switchOn(channel: 1)) == .staleData)
        #expect(h.session.block(for: .switchOff(channel: 1)) == nil)
    }

    @Test func fleetChargeReportsTheNumberOfChannels() throws {
        let h = try Harness()
        let status = SimulatedTransport.frames(from: FrameFile.data, case: "charge_fleet_accepted")[.commandStatus]!
        h.sim.onWrite = { [unowned h] _ in h.sim.notify(.commandStatus, status) }
        let id = try h.send(.chargeFleet)
        #expect(h.sim.writes.last?.data.hexString == "FF04")
        #expect(h.outcome(id) == .acceptedForChannels(3))
    }

    @Test func unlockIsVerifiedByTheLockDisappearing() throws {
        let h = try Harness()
        h.set(2, state: 4, current: 0, cut: 11)
        h.answer(1, 2, 0)
        let id = try h.send(.unlock(channel: 2))
        #expect(h.phase(id) == .verifying)
        h.set(2, state: 1, current: 0)
        h.advance(3)
        #expect(h.outcome(id) == .verified)
    }

    @Test func renameIsSavedOnlyIfReadBack() throws {
        let h = try Harness()
        h.answer(4, 0, 0)
        let id = try h.send(.rename(channel: 0, label: "Scene G"))
        h.advance(17)
        #expect(h.outcome(id) == .notSaved)

        var labels = Data([4])
        for name in ["Scene D", "B2", "B3", "B4"] {
            labels.append(Data(name.utf8) + Data(count: 9 - name.utf8.count))
        }
        h.sim.onWrite = { [unowned h] _ in
            h.sim.values[.labels] = labels
            h.publish(4, 0, 0)
        }
        let second = try h.send(.rename(channel: 0, label: "Scene D"))
        h.advance(3)
        #expect(h.outcome(second) == .verified)
    }

    @Test func rintRequestWaitsForANewResult() throws {
        let h = try Harness()
        let id = try h.send(.measureRint(channel: 0))
        #expect(h.phase(id) == .verifying)
        var rint = h.sim.values[.rintResults]!
        rint[0] = 0xA0
        h.sim.values[.rintResults] = rint
        h.advance(3)
        #expect(h.outcome(id) == .measured)
    }

    @Test func rintTooSoonIsAWriteError() throws {
        let h = try Harness()
        h.sim.answersWrites = false
        let id = try h.send(.measureRint(channel: 0))
        h.sim.complete(.rintTrigger, error: .att(0x0E))
        h.sim.pump()
        #expect(h.outcome(id) == .writeFailed(.att(0x0E)))
    }
}
