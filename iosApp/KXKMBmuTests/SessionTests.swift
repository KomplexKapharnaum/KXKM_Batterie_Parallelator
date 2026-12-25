import Foundation
import Testing
@testable import KXKMBmu

@Suite @MainActor struct SessionTests {
    @Test func connectsSubscribesProbesThenReadsEverything() throws {
        let h = try Harness()
        #expect(h.session.phase == .ready)
        #expect(h.sim.writes == [PairingProbe.write])
        #expect(h.sim.subscriptions.isSuperset(of: [.commandStatus, .parkSummary, .parkChannels, .battery(channel: 3)]))
        #expect(h.session.state.channelCount == 4)
        #expect(h.session.state.deviceName?.value == "k-led1")
        #expect((0..<4).allSatisfy { h.session.state.status(of: $0).kind == .connected })
        #expect(h.session.state.alerts.isEmpty)
        #expect(!h.sim.reads.contains(.battery(channel: 4)), "no read at or above the channel count")
        #expect(h.store.known.map(\.id) == [Harness.target.id])
    }

    @Test func missedNotificationIsCaughtByTheReread() throws {
        let h = try Harness()
        h.set(2, state: 4, current: 0, cut: 11, notify: false)
        #expect(h.session.state.status(of: 2).kind == .connected)
        h.advance(2.5)
        #expect(h.session.state.status(of: 2).kind == .locked)
    }

    @Test func truncatedNotificationTriggersARead() throws {
        let h = try Harness()
        h.channels[1] = Ch(state: 4)
        let park = Frames.park(h.channels)
        h.sim.values[.parkChannels] = park.channels
        h.sim.values[.parkSummary] = park.summary
        h.sim.emit(.value(.parkChannels, park.channels.prefix(20 - 1)))
        h.sim.pump()
        #expect(h.session.state.parkChannel(1)?.state == .locked)
    }

    @Test func parkPairWithAWrongCRCIsNeverApplied() throws {
        let h = try Harness()
        h.channels[1] = Ch(state: 4)
        h.sim.values[.parkChannels] = Frames.park(h.channels).channels  // summary left behind
        let reads = h.sim.reads.count
        h.sim.notify(.parkChannels, h.sim.values[.parkChannels]!)
        h.sim.pump()
        #expect(h.session.state.parkChannel(1)?.state == .connected)
        #expect(h.sim.reads.count - reads <= 4, "re-reads are bounded")
    }

    @Test func dataGetsStaleWhenReadsStop() throws {
        let h = try Harness()
        #expect(!h.session.state.isStale(channel: 0, at: h.now))
        h.sim.muted = [.battery(channel: 0), .parkChannels, .parkSummary]
        h.advance(5)
        #expect(!h.session.state.isStale(channel: 0, at: h.now))
        h.advance(2)
        #expect(h.session.state.isStale(channel: 0, at: h.now))
        #expect(h.session.state.isStale(channel: 1, at: h.now), "the park table is shared by all channels")
    }

    @Test func singleZeroVoltReadingKeepsThePreviousOne() throws {
        let h = try Harness()
        let glitch = Frames.battery(voltage: 0, current: 0, state: 1)
        h.sim.notify(.battery(channel: 0), glitch)
        h.sim.pump()
        #expect(h.session.state.telemetry[0]?.value.voltageMv == 26700)
        h.sim.notify(.battery(channel: 0), glitch)
        h.sim.pump()
        #expect(h.session.state.telemetry[0]?.value.voltageMv == 0)
    }

    @Test func pairingRefused() throws {
        let h = try Harness(connect: false)
        h.sim.pairingError = .insufficientAuthentication
        h.session.connect(to: Harness.target)
        h.sim.pump()
        #expect(h.session.phase == .failed(.pairingFailed))
        #expect(!h.session.state.isLinked)
        #expect(h.session.state.telemetry.isEmpty, "no read-only mode")
        #expect(h.store.known.isEmpty)
    }

    @Test func knownBMUThatForgotThePhone() throws {
        let h = try Harness(connect: false)
        h.store.known = [Harness.target]
        h.sim.pairingError = .insufficientEncryption
        h.session.connect(to: Harness.target)
        h.sim.pump()
        #expect(h.session.phase == .failed(.bondForgotten))
    }

    @Test func pairingTimesOut() throws {
        let h = try Harness(connect: false)
        h.session.connect(to: Harness.target)
        // The probe is never answered.
        h.session.handle(.connected(Harness.target.id))
        h.session.handle(.ready([.switchControl]))
        h.clock.now += 41
        h.session.tick()
        #expect(h.session.phase == .failed(.pairingTimeout))
    }

    @Test func discoveryThatNeverEndsGivesUp() throws {
        let h = try Harness(connect: false)
        h.session.connect(to: Harness.target)
        h.session.handle(.connected(Harness.target.id))
        h.clock.now += 41
        h.session.tick()
        #expect(h.session.phase == .failed(.connectionFailed))
    }

    @Test func linkClosedByTheBMUWhilePairing() throws {
        let h = try Harness(connect: false)
        h.session.connect(to: Harness.target)
        h.session.handle(.connected(Harness.target.id))
        h.session.handle(.ready([.switchControl]))
        h.session.handle(.disconnected(.other("closed")))
        #expect(h.session.phase == .failed(.linkClosedWhilePairing))
    }

    @Test func noCommandWithoutALinkOrWithAnOldFirmware() throws {
        let h = try Harness()
        h.session.disconnect()
        #expect(h.session.block(for: .switchOff(channel: 0)) == .noLink)

        let old = try Harness(connect: false)
        old.sim.values[.firmwareVersion] = Data("1.9.0".utf8)
        old.session.connect(to: Harness.target)
        old.sim.pump()
        #expect(old.session.block(for: .switchOn(channel: 0)) == .unsupportedFirmware)
    }
}
