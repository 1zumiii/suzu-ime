@preconcurrency import CoreBluetooth
import Foundation
import os

private let bleLog = Logger(subsystem: "izumiii.suzu.inputmethod", category: "sync-ble")

/// 设备同步的蓝牙连接。本机广播服务，等 Windows、安卓或别的 Mac 连进来（外设），同时去连别的 Mac（[SyncMacFinder]）。
/// 每接上一台就在核心里开一条 [SyncLink]，之后只搬运包，分片、流控、加密都在核心里。
///
/// - [start] 与 [stop] 随同步页的开合调用。特征不要求加密，系统不会弹配对窗口。
/// - 外设没有断开对方的接口：停止时先由核心发关闭包请对方断开，等不到就撤掉服务。
/// - 除 [radio] 外，状态都只在 [queue] 上读写。核心回调 send 时会同步等 [queue]，所以不能在 [queue] 上等核心结束。
final class SyncBluetooth: NSObject, CBPeripheralManagerDelegate, @unchecked Sendable {
    /// 给同步页显示
    enum Radio: String { case off, starting, on, denied, disabled, unsupported }

    nonisolated(unsafe) static let serviceID = CBUUID(string: "7062DE7D-EDB9-4225-A2E3-C54371B9714C")
    nonisolated(unsafe) static let inputID = CBUUID(string: "3EA2051B-9A9B-47B3-A120-DC1ED327CCB1")
    nonisolated(unsafe) static let outputID = CBUUID(string: "FC49797B-D17A-431C-AA87-F11A28C2C029")
    /// 广播的名称，只用来让别的 Mac 认出这是 Mac
    static let macName = "SuzuMac"
    private static let stopGrace = 1.5     // 停止后等对方断开的秒数

    private let queue = DispatchQueue(label: "izumiii.suzu.sync.ble")
    private let radioLock = NSLock()
    private var radioValue = Radio.off

    private var core: CoreHandle?
    private var sync: OpaquePointer?
    private var manager: CBPeripheralManager?
    private var output: CBMutableCharacteristic?
    private lazy var finder = SyncMacFinder(queue: queue)
    private var links: [UUID: SyncLink] = [:]
    private var subscribed: Set<UUID> = []
    private var stopping = false

    var radio: Radio { radioLock.withLock { radioValue } }

    func start(core: CoreHandle, sync: OpaquePointer) {
        queue.async { [self] in
            self.core = core
            self.sync = sync
            open()
        }
    }

    func stop() { queue.async { [self] in leave() } }

    /// 核心就要销毁：返回后不会再在它上面开新的 link
    func detach() { queue.sync { leave() } }

    private func open() {
        guard manager == nil, !stopping, let core, let sync else { return }
        guard core.library.api.pointee.suzu_sync_link_open != nil else { set(.unsupported); return }
        set(.starting)
        manager = CBPeripheralManager(delegate: self, queue: queue)
        finder.start(core: core, sync: sync)
    }

    private func leave() {
        core = nil
        sync = nil
        guard let m = manager, !stopping else { return }
        stopping = true
        finder.stop(grace: Self.stopGrace)
        if m.state == .poweredOn { m.stopAdvertising() }
        links.values.forEach { $0.close(down: false) }
        guard !subscribed.isEmpty else { finishStop(); return }
        queue.asyncAfter(deadline: .now() + Self.stopGrace) { [self] in
            if stopping, manager === m { finishStop() }
        }
    }

    private func finishStop() {
        if let m = manager {
            if m.state == .poweredOn { m.removeAllServices() }
            m.delegate = nil
        }
        dropAll()
        manager = nil
        output = nil
        stopping = false
        set(.off)
        open()   // 停止途中又打开了同步页
    }

    private func dropAll() {
        links.values.forEach { $0.close(down: true) }
        links.removeAll()
        subscribed.removeAll()
    }

    private func set(_ r: Radio) {
        radioLock.withLock { radioValue = r }
    }

    // MARK: - 核心的回调（核心的线程）

    private func transmit(_ link: SyncLink, _ data: Data, to central: CBCentral) -> Int32 {
        queue.sync {
            guard links[central.identifier] === link, let manager, let output else { return -1 }
            return manager.updateValue(data, for: output, onSubscribedCentrals: [central]) ? 1 : 0
        }
    }

    private func ended(_ link: SyncLink, _ central: CBCentral, reason: Int32) {
        bleLog.info("link closed, reason \(reason)")
        queue.async { [self] in
            if links[central.identifier] === link { links[central.identifier] = nil }
            link.free()
        }
    }

    // MARK: - CBPeripheralManagerDelegate（queue）

    func peripheralManagerDidUpdateState(_ m: CBPeripheralManager) {
        guard m === manager else { return }
        switch m.state {
        case .poweredOn:
            guard !stopping else { return }
            let input = CBMutableCharacteristic(type: Self.inputID, properties: .writeWithoutResponse, value: nil, permissions: .writeable)
            let out = CBMutableCharacteristic(type: Self.outputID, properties: .notify, value: nil, permissions: .readable)
            let service = CBMutableService(type: Self.serviceID, primary: true)
            service.characteristics = [input, out]
            output = out
            m.removeAllServices()
            m.add(service)
        case .unauthorized: set(.denied)
        case .unsupported: set(.unsupported)
        case .poweredOff: dropAll(); set(.disabled)
        default: dropAll(); set(.starting)
        }
        if stopping, m.state != .poweredOn { finishStop() }
    }

    func peripheralManager(_ m: CBPeripheralManager, didAdd service: CBService, error: Error?) {
        if let error { bleLog.error("add service: \(error.localizedDescription)"); return }
        guard m === manager, !stopping else { return }
        m.startAdvertising([CBAdvertisementDataServiceUUIDsKey: [Self.serviceID], CBAdvertisementDataLocalNameKey: Self.macName])
    }

    func peripheralManagerDidStartAdvertising(_ m: CBPeripheralManager, error: Error?) {
        if let error { bleLog.error("advertise: \(error.localizedDescription)"); return }
        if m === manager, !stopping { set(.on) }
    }

    func peripheralManager(_ m: CBPeripheralManager, central: CBCentral, didSubscribeTo characteristic: CBCharacteristic) {
        guard m === manager else { return }
        subscribed.insert(central.identifier)
        guard !stopping, let core, let sync else { return }
        links.removeValue(forKey: central.identifier)?.close(down: true)
        m.setDesiredConnectionLatency(.low, for: central)
        let link = SyncLink(core: core, send: { [self] link, data in transmit(link, data, to: central) },
                            closed: { [self] link, reason in ended(link, central, reason: reason) })
        links[central.identifier] = link   // 先登记，核心一开就可能要发包
        if !link.open(sync, central: false, maxPacket: central.maximumUpdateValueLength) {
            links[central.identifier] = nil
            bleLog.error("link open failed")
        }
    }

    func peripheralManager(_ m: CBPeripheralManager, central: CBCentral, didUnsubscribeFrom characteristic: CBCharacteristic) {
        guard m === manager else { return }
        subscribed.remove(central.identifier)
        links.removeValue(forKey: central.identifier)?.close(down: true)
        if stopping, subscribed.isEmpty { finishStop() }
    }

    func peripheralManager(_ m: CBPeripheralManager, didReceiveWrite requests: [CBATTRequest]) {
        for r in requests where r.characteristic.uuid == Self.inputID {
            if let v = r.value { links[r.central.identifier]?.receive(v) }
        }
        if let first = requests.first { m.respond(to: first, withResult: .success) }
    }

    func peripheralManagerIsReady(toUpdateSubscribers m: CBPeripheralManager) {
        links.values.forEach { $0.ready() }
    }
}
