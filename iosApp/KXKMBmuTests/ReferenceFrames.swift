import Foundation
@testable import KXKMBmu

/// The firmware's reference frames, the contract of the decoder.
struct FrameFile: Decodable {
    struct Case: Decodable {
        let name: String
        let characteristics: [Frame]
    }
    struct Frame: Decodable {
        let uuid: String
        let bytes: String
        let fields: [String: Field]
    }
    enum Field: Decodable, Equatable, CustomStringConvertible {
        case int(Int)
        case text(String)
        init(from decoder: Decoder) throws {
            let container = try decoder.singleValueContainer()
            if let value = try? container.decode(Int.self) { self = .int(value) }
            else { self = .text(try container.decode(String.self)) }
        }
        var description: String {
            switch self {
            case .int(let value): "\(value)"
            case .text(let value): "\"\(value)\""
            }
        }
    }
    let cases: [Case]

    private final class BundleToken {}

    static let url: URL = Bundle(for: BundleToken.self).url(forResource: "ble_frames_v1", withExtension: "json")!
    static let data: Data = try! Data(contentsOf: url)
    static let shared: FrameFile = try! JSONDecoder().decode(FrameFile.self, from: data)
    static let caseNames: [String] = shared.cases.map(\.name)

    static func frame(_ caseName: String, _ uuid: String) -> Data {
        let frame = shared.cases.first { $0.name == caseName }!.characteristics.first { $0.uuid == uuid }!
        return Data(hex: frame.bytes)
    }
}

extension Data {
    init(hex: String) {
        var bytes: [UInt8] = []
        var index = hex.startIndex
        while index < hex.endIndex {
            let next = hex.index(index, offsetBy: 2)
            bytes.append(UInt8(hex[index..<next], radix: 16)!)
            index = next
        }
        self.init(bytes)
    }

    var hexString: String { map { String(format: "%02X", $0) }.joined() }
}

extension FrameFile.Frame {
    /// The file does not give the service: UUIDs 0x0020-0x002F exist both in the
    /// Battery and System services. The expected fields tell them apart.
    var characteristic: BMUCharacteristic? {
        if uuid.hasPrefix("68C1") { return BMUCharacteristic(service: .smartShunt, uuidString: uuid) }
        if fields["voltage_mv"] != nil { return BMUCharacteristic(service: .battery, uuidString: uuid) }
        for service in [BMUService.system, .control, .park, .battery] {
            if let match = BMUCharacteristic(service: service, uuidString: uuid) { return match }
        }
        return nil
    }
}
