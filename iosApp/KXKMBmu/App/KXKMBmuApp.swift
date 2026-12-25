import SwiftUI

@main
struct KXKMBmuApp: App {
    @State private var session = KXKMBmuApp.makeSession()

    var body: some Scene {
        WindowGroup {
            ProvisionalView(session: session)
                .task {
                    start()
                    while !Task.isCancelled {
                        try? await Task.sleep(for: .milliseconds(500))
                        session.tick()
                    }
                }
        }
    }

    /// The simulated BMU exists only in Debug builds on a simulator, which has no
    /// Bluetooth. A release build never shows simulated data.
    static var isSimulated: Bool {
        #if DEBUG && targetEnvironment(simulator)
        true
        #else
        false
        #endif
    }

    private static func makeSession() -> BMUSession {
        #if DEBUG && targetEnvironment(simulator)
        let log = try? AuditLog(url: URL.temporaryDirectory.appending(path: "audit-simulated.jsonl"))
        return BMUSession(transport: SimulatedTransport.bundled(), store: MemoryBMUStore(), audit: log)
        #else
        let log = try? AuditLog(url: AuditLog.defaultURL())
        return BMUSession(transport: CoreBluetoothTransport(), store: DefaultsBMUStore(), audit: log)
        #endif
    }

    private func start() {
        #if DEBUG && targetEnvironment(simulator)
        session.connect(to: KnownBMU(id: SimulatedTransport.bmuID, name: SimulatedTransport.bmuName))
        #else
        if let last = session.knownBMUs.first {
            session.connect(to: last)
        } else {
            session.startScan()
        }
        #endif
    }
}
