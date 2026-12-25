import Foundation
import Testing
@testable import KXKMBmu

/// Expected bytes written out from docs/ble-protocol.md, "Control service" and 0x0038.
@Suite struct EncoderTests {
    static let cases: [(BMUCommand, BMUService, UInt16, String)] = [
        (.switchOn(channel: 2), .control, 0x0030, "0201"),
        (.switchOff(channel: 2), .control, 0x0030, "0200"),
        (.switchOff(channel: 31), .control, 0x0030, "1F00"),
        (.unlock(channel: 3), .control, 0x0031, "0300"),
        (.unlockAll, .control, 0x0031, "FF01"),
        (.confirmBoardRemoved(channel: 4), .control, 0x0031, "0402"),
        (.resetLatchStore, .control, 0x0031, "FF03"),
        (.chargeFleet, .control, 0x0031, "FF04"),
        (.measureRint(channel: 5), .battery, 0x0038, "05"),
        (.rename(channel: 2, label: "Scene G"), .control, 0x0036, "025363656E652047"),
    ]

    @Test(arguments: 0..<EncoderTests.cases.count)
    func bytes(_ index: Int) throws {
        let (command, service, short, hex) = Self.cases[index]
        let write = try command.encoded()
        #expect(write.characteristic.service == service)
        #expect(write.characteristic.uuidString == BMUUUID.bmu(short))
        #expect(write.data.hexString == hex)
    }

    @Test(arguments: [BMUCommand.switchOn(channel: 32), .switchOff(channel: -1), .unlock(channel: 32),
                      .confirmBoardRemoved(channel: 40), .measureRint(channel: 255), .rename(channel: 32, label: "a")])
    func channelOutOfRange(_ command: BMUCommand) {
        #expect(throws: EncodeError.self) { try command.encoded() }
    }

    @Test(arguments: ["", "123456789", "Scène", "a\u{0}b", "   "])
    func labelOutOfRule(_ label: String) {
        #expect(throws: EncodeError.invalidLabel) { try BMUCommand.rename(channel: 0, label: label).encoded() }
    }
}
