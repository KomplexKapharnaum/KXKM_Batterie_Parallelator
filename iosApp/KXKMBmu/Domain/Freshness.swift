import Foundation

/// A value with the date it was last received.
struct Stamped<Value> {
    var value: Value
    var receivedAt: Date

    func age(at now: Date) -> TimeInterval { now.timeIntervalSince(receivedAt) }
    func isStale(at now: Date, after limit: TimeInterval) -> Bool { age(at: now) > limit }
}

extension Stamped: Equatable where Value: Equatable {}
extension Stamped: Sendable where Value: Sendable {}

/// Re-read cadences of the framing document; data is stale after three misses.
enum RefreshClass: Sendable {
    case live, slow

    var period: TimeInterval { self == .live ? 2 : 10 }
    var staleAfter: TimeInterval { period * 3 }
}
