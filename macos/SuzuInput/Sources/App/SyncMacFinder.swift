@preconcurrency import CoreBluetooth
import Foundation
import os

private let finderLog = Logger(subsystem: "izumiii.suzu.inputmethod", category: "sync-ble")

/// 两台 Mac 之间的同步：扫描并连接别的 Mac（中心）。由 [SyncBluetooth] 持有，状态都只在它的队列上读写。
///
/// 手机和 Windows 会主动来连本机，这里只连广播里带 [SyncBluetooth.macName] 的，免得两边各连一条。
/// 两台 Mac 会互相连，多出的那条由核心关掉（原因是重复），一分钟内不再连它。
final class SyncMacFinder: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate, @unchecked Sendable {
    private final class Target: @unchecked Sendable {
        let peripheral: CBPeripheral
        var input: CBCharacteristic?
        var link: SyncLink?
        var opened = false
        var early: [Data] = []   // 对方一收到订阅就可能发包，比本机的订阅回调先到

        init(_ p: CBPeripheral) { peripheral = p }
    }

    private static let setupTimeout = 15.0
    private static let retryDelay = 3.0
    private static let refusedDelay = 60.0
    private static let sendRetry = 0.02

    private let queue: DispatchQueue
    private var manager: CBCentralManager?
    private var core: CoreHandle?
    private var sync: OpaquePointer?
    private var targets: [UUID: Target] = [:]
    private var retryAt: [UUID: Date] = [:]
    private var active: Bool { core != nil && sync != nil }

    init(queue: DispatchQueue) { self.queue = queue }

    func start(core: CoreHandle, sync: OpaquePointer) {
        self.core = core
        self.sync = sync
        if manager == nil {
            manager = CBCentralManager(delegate: self, queue: queue, options: [CBCentralManagerOptionShowPowerAlertKey: false])
        } else {
            scan()
        }
    }

    /// 先由核心发关闭包，满 grace 秒还没断就由本机断开
    func stop(grace: Double) {
        core = nil
        sync = nil
        guard let m = manager else { return }
        if m.state == .poweredOn { m.stopScan() }
        let leaving = Array(targets.values)
        for t in leaving {
            if let link = t.link { link.close(down: false) } else { disconnect(t) }
        }
        queue.asyncAfter(deadline: .now() + grace) { [self] in
            leaving.forEach(disconnect)
            guard !active, manager === m else { return }   // 等待期间又打开了同步页
            Array(targets.values).forEach(drop)
            m.delegate = nil
            manager = nil
        }
    }

    private func scan() {
        guard active, let m = manager, m.state == .poweredOn else { return }
        // 允许重复上报：名称在扫描应答里，可能比第一次上报晚到；断开后重连也靠它
        m.scanForPeripherals(withServices: [SyncBluetooth.serviceID], options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
    }

    private func current(_ p: CBPeripheral) -> Target? {
        guard let t = targets[p.identifier], t.peripheral === p else { return nil }
        return t
    }

    private func disconnect(_ t: Target) {
        guard targets[t.peripheral.identifier] === t else { return }
        if let m = manager, m.state == .poweredOn { m.cancelPeripheralConnection(t.peripheral) } else { drop(t) }
    }

    private func drop(_ t: Target) {
        let id = t.peripheral.identifier
        guard targets[id] === t else { return }
        targets[id] = nil
        retryAt[id] = max(retryAt[id] ?? .distantPast, Date() + Self.retryDelay)
        t.link?.close(down: true)
    }

    // MARK: - 核心的回调（核心的线程）

    private func transmit(_ t: Target, _ data: Data) -> Int32 {
        queue.sync {
            guard targets[t.peripheral.identifier] === t, let input = t.input, t.peripheral.state == .connected else { return -1 }
            guard t.peripheral.canSendWriteWithoutResponse else {
                // 刚连上时它可能是 false 却等不到就绪回调，自己再试
                queue.asyncAfter(deadline: .now() + Self.sendRetry) { t.link?.ready() }
                return 0
            }
            t.peripheral.writeValue(data, for: input, type: .withoutResponse)
            return 1
        }
    }

    private func ended(_ t: Target, _ link: SyncLink, reason: Int32) {
        finderLog.info("mac link closed, reason \(reason)")
        queue.async { [self] in
            let refused = reason == SyncLink.closeDuplicate || reason == SyncLink.closeVersion
            retryAt[t.peripheral.identifier] = Date() + (refused ? Self.refusedDelay : Self.retryDelay)
            t.link = nil
            link.free()
            disconnect(t)   // 约定由中心断开
        }
    }

    // MARK: - CBCentralManagerDelegate

    func centralManagerDidUpdateState(_ m: CBCentralManager) {
        if m.state == .poweredOn { scan() } else { Array(targets.values).forEach(drop) }
    }

    func centralManager(_ m: CBCentralManager, didDiscover p: CBPeripheral, advertisementData: [String: Any], rssi: NSNumber) {
        guard active, advertisementData[CBAdvertisementDataLocalNameKey] as? String == SyncBluetooth.macName,
              targets[p.identifier] == nil, targets.values.allSatisfy(\.opened),   // 一次只连一台
              Date() >= retryAt[p.identifier] ?? .distantPast else { return }
        let t = Target(p)
        targets[p.identifier] = t
        p.delegate = self
        m.connect(p)
        queue.asyncAfter(deadline: .now() + Self.setupTimeout) { [self] in
            if !t.opened { disconnect(t) }
        }
    }

    func centralManager(_ m: CBCentralManager, didConnect p: CBPeripheral) {
        guard active, current(p) != nil else { m.cancelPeripheralConnection(p); return }
        p.discoverServices([SyncBluetooth.serviceID])
    }

    func centralManager(_ m: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        if let t = current(p) { drop(t) }
    }

    func centralManager(_ m: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        if let t = current(p) { drop(t) }
    }

    // MARK: - CBPeripheralDelegate

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard let t = current(p) else { return }
        guard let s = p.services?.first(where: { $0.uuid == SyncBluetooth.serviceID }) else { disconnect(t); return }
        p.discoverCharacteristics([SyncBluetooth.inputID, SyncBluetooth.outputID], for: s)
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard let t = current(p) else { return }
        t.input = service.characteristics?.first { $0.uuid == SyncBluetooth.inputID }
        guard t.input != nil, let output = service.characteristics?.first(where: { $0.uuid == SyncBluetooth.outputID }) else {
            disconnect(t)
            return
        }
        p.setNotifyValue(true, for: output)
    }

    func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        guard let t = current(p), !t.opened else { return }
        guard error == nil, c.isNotifying, let core, let sync else { disconnect(t); return }
        let link = SyncLink(core: core, send: { [self] _, data in transmit(t, data) },
                            closed: { [self] link, reason in ended(t, link, reason: reason) })
        t.link = link   // 先登记，核心一开就可能要发包
        t.opened = true
        guard link.open(sync, central: true, maxPacket: p.maximumWriteValueLength(for: .withoutResponse)) else {
            t.link = nil
            disconnect(t)
            return
        }
        t.early.forEach(link.receive)
        t.early = []
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        guard let t = current(p), let v = c.value else { return }
        if t.opened { t.link?.receive(v) } else { t.early.append(v) }
    }

    func peripheralIsReady(toSendWriteWithoutResponse p: CBPeripheral) { current(p)?.link?.ready() }

    // 对方离开同步页时撤掉了服务
    func peripheral(_ p: CBPeripheral, didModifyServices invalidated: [CBService]) {
        if let t = current(p), invalidated.contains(where: { $0.uuid == SyncBluetooth.serviceID }) { disconnect(t) }
    }
}
