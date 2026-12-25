import Foundation

struct KnownBMU: Codable, Equatable, Sendable {
    let id: UUID
    var name: String
}

/// BMUs this phone has paired with, most recent first.
@MainActor
protocol KnownBMUStore: AnyObject {
    var known: [KnownBMU] { get set }
}

@MainActor
final class MemoryBMUStore: KnownBMUStore {
    var known: [KnownBMU] = []
}

@MainActor
final class DefaultsBMUStore: KnownBMUStore {
    private static let key = "knownBMUs"
    var known: [KnownBMU] {
        get {
            UserDefaults.standard.data(forKey: Self.key)
                .flatMap { try? JSONDecoder().decode([KnownBMU].self, from: $0) } ?? []
        }
        set { UserDefaults.standard.set(try? JSONEncoder().encode(newValue), forKey: Self.key) }
    }
}
