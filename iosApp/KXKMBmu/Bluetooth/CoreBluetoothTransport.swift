@preconcurrency import CoreBluetooth

/// The radio. No sequencing here: see `BMUSession`. Delegate callbacks arrive on
/// the main queue, which is why the conformances are `@preconcurrency`.
@MainActor
final class CoreBluetoothTransport: NSObject, BMUTransport {
    var eventHandler: ((TransportEvent) -> Void)?

    private var central: CBCentralManager?
    private var peripheral: CBPeripheral?
    private var characteristics: [BMUCharacteristic: CBCharacteristic] = [:]
    private var servicesToDiscover: Set<CBUUID> = []
    private var peripherals: [UUID: CBPeripheral] = [:]
    /// Disconnections we asked for, not to be reported.
    private var cancelled: Set<UUID> = []
    private var scanRequested = false

    private static let services: [BMUService] = [.battery, .system, .control, .park]

    /// Created on first use: this is what triggers the permission prompt.
    private func manager() -> CBCentralManager {
        if let central { return central }
        let new = CBCentralManager(delegate: self, queue: .main)
        central = new
        return new
    }

    func startScan() {
        scanRequested = true
        let central = manager()
        guard central.state == .poweredOn else { return }
        // The Battery service UUID is in the scan response: docs/ble-protocol.md, "Discovery".
        central.scanForPeripherals(withServices: [CBUUID(string: BMUService.battery.uuidString)],
                                   options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
    }

    func stopScan() {
        scanRequested = false
        if central?.state == .poweredOn { central?.stopScan() }
    }

    func connect(_ id: UUID) {
        let central = manager()
        guard central.state == .poweredOn else { return }
        guard let target = peripherals[id] ?? central.retrievePeripherals(withIdentifiers: [id]).first else {
            eventHandler?(.connectFailed(.other("unknown peripheral")))
            return
        }
        peripherals[id] = target
        peripheral = target
        characteristics = [:]
        target.delegate = self
        central.connect(target)
    }

    func disconnect() {
        guard let peripheral, let central else { return }
        if peripheral.state != .disconnected, central.state == .poweredOn {
            cancelled.insert(peripheral.identifier)
            central.cancelPeripheralConnection(peripheral)
        }
        self.peripheral = nil
        characteristics = [:]
    }

    func read(_ characteristic: BMUCharacteristic) {
        guard let target = characteristics[characteristic] else { return }
        peripheral?.readValue(for: target)
    }

    func write(_ write: BMUWrite) {
        guard let target = characteristics[write.characteristic] else {
            eventHandler?(.writeCompleted(write.characteristic, .other("characteristic not found")))
            return
        }
        peripheral?.writeValue(write.data, for: target, type: .withResponse)
    }

    func subscribe(_ characteristic: BMUCharacteristic) {
        guard let target = characteristics[characteristic] else { return }
        peripheral?.setNotifyValue(true, for: target)
    }

    private static func transportError(_ error: Error?) -> TransportError? {
        guard let error else { return nil }
        if let att = error as? CBATTError {
            switch att.code {
            case .insufficientAuthentication: return .insufficientAuthentication
            case .insufficientEncryption, .insufficientEncryptionKeySize: return .insufficientEncryption
            default: return .att(att.code.rawValue)
            }
        }
        if let cb = error as? CBError {
            switch cb.code {
            case .peerRemovedPairingInformation: return .peerRemovedPairing
            case .encryptionTimedOut: return .encryptionTimedOut
            case .connectionTimeout: return .timeout
            default: return .other(cb.localizedDescription)
            }
        }
        return .other(error.localizedDescription)
    }

    private func characteristic(of source: CBCharacteristic) -> BMUCharacteristic? {
        guard let serviceID = source.service?.uuid,
              let service = Self.services.first(where: { CBUUID(string: $0.uuidString) == serviceID })
        else { return nil }
        return BMUCharacteristic(service: service, uuidString: source.uuid.uuidString)
    }

    private func isCurrent(_ other: CBPeripheral) -> Bool { other.identifier == peripheral?.identifier }
}

extension CoreBluetoothTransport: @preconcurrency CBCentralManagerDelegate {
    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let availability: BluetoothAvailability = switch central.state {
        case .poweredOn: .ready
        case .poweredOff: .poweredOff
        case .unauthorized: .unauthorized
        case .unsupported: .unsupported
        default: .unknown
        }
        eventHandler?(.availability(availability))
        if availability == .ready, scanRequested { startScan() }
    }

    func centralManager(_ central: CBCentralManager, didDiscover found: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        let name = (advertisementData[CBAdvertisementDataLocalNameKey] as? String) ?? found.name ?? ""
        guard name.hasPrefix(BMUUUID.namePrefix) || name.hasPrefix(BMUUUID.shortNamePrefix) else { return }
        peripherals[found.identifier] = found
        eventHandler?(.discovered(DiscoveredBMU(id: found.identifier, name: name, rssi: RSSI.intValue, lastSeen: Date())))
    }

    func centralManager(_ central: CBCentralManager, didConnect connected: CBPeripheral) {
        guard isCurrent(connected) else { return }
        cancelled.remove(connected.identifier)
        eventHandler?(.connected(connected.identifier))
        connected.discoverServices(Self.services.map { CBUUID(string: $0.uuidString) })
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect failed: CBPeripheral, error: Error?) {
        guard isCurrent(failed) else { return }
        eventHandler?(.connectFailed(Self.transportError(error)))
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral gone: CBPeripheral, error: Error?) {
        if cancelled.remove(gone.identifier) != nil { return }
        guard isCurrent(gone) else { return }
        characteristics = [:]
        eventHandler?(.disconnected(Self.transportError(error)))
    }
}

extension CoreBluetoothTransport: @preconcurrency CBPeripheralDelegate {
    func peripheral(_ source: CBPeripheral, didDiscoverServices error: Error?) {
        guard isCurrent(source) else { return }
        let services = source.services ?? []
        guard error == nil, !services.isEmpty else {
            eventHandler?(.connectFailed(Self.transportError(error)))
            return
        }
        servicesToDiscover = Set(services.map(\.uuid))
        for service in services { source.discoverCharacteristics(nil, for: service) }
    }

    func peripheral(_ source: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard isCurrent(source), servicesToDiscover.remove(service.uuid) != nil else { return }
        for found in service.characteristics ?? [] {
            if let known = characteristic(of: found) { characteristics[known] = found }
        }
        if servicesToDiscover.isEmpty { eventHandler?(.ready(Array(characteristics.keys))) }
    }

    func peripheral(_ source: CBPeripheral, didUpdateValueFor updated: CBCharacteristic, error: Error?) {
        guard isCurrent(source), let known = characteristic(of: updated) else { return }
        if let failure = Self.transportError(error) {
            eventHandler?(.readFailed(known, failure))
        } else {
            eventHandler?(.value(known, updated.value ?? Data()))
        }
    }

    func peripheral(_ source: CBPeripheral, didWriteValueFor written: CBCharacteristic, error: Error?) {
        guard isCurrent(source), let known = characteristic(of: written) else { return }
        eventHandler?(.writeCompleted(known, Self.transportError(error)))
    }

    func peripheral(_ source: CBPeripheral, didModifyServices invalidatedServices: [CBService]) {
        guard isCurrent(source) else { return }
        characteristics = [:]
        source.discoverServices(Self.services.map { CBUUID(string: $0.uuidString) })
    }
}
