import Foundation

/// Why a frame could not be decoded. A decoder never substitutes a default value.
enum DecodeError: Error, Equatable, Sendable {
    case invalidLength(Int)
    case unsupportedVersion(UInt8)
    case tooManyEntries(Int)
    case invalidBoolean(UInt8)
    case invalidText
    case crcMismatch(expected: UInt16, actual: UInt16)
    /// Write-only characteristic: there is nothing to decode.
    case notReadable
}

/// Little-endian, bounds-checked reader. docs/ble-protocol.md: "All integers are
/// little-endian, structures are packed."
struct ByteReader {
    private let bytes: [UInt8]
    private(set) var offset = 0

    init(_ data: Data) { bytes = [UInt8](data) }

    var remaining: Int { bytes.count - offset }

    mutating func take(_ count: Int) throws -> [UInt8] {
        guard count <= remaining else { throw DecodeError.invalidLength(bytes.count) }
        defer { offset += count }
        return Array(bytes[offset..<offset + count])
    }

    mutating func integer<T: FixedWidthInteger>(_ type: T.Type = T.self) throws -> T {
        let raw = try take(MemoryLayout<T>.size)
        var value: UInt64 = 0
        for (index, byte) in raw.enumerated() { value |= UInt64(byte) << (8 * index) }
        return T(truncatingIfNeeded: value)
    }

    mutating func u8() throws -> UInt8 { try integer() }
    mutating func u16() throws -> UInt16 { try integer() }
    mutating func u32() throws -> UInt32 { try integer() }
    mutating func i8() throws -> Int8 { try integer() }
    mutating func i16() throws -> Int16 { try integer() }
    mutating func i32() throws -> Int32 { try integer() }

    mutating func boolean() throws -> Bool {
        let value = try u8()
        guard value <= 1 else { throw DecodeError.invalidBoolean(value) }
        return value == 1
    }
}

extension Data {
    /// Exact-length check used by every fixed-size frame.
    func requireLength(_ length: Int) throws {
        guard count == length else { throw DecodeError.invalidLength(count) }
    }
}
