import AppKit
import SwiftUI

/// 大纲里的部件分组：落点怎么算、拖进拖出的结果、撤销和存取
extension SceneSelfCheck {
    @MainActor static func groups(_ root: URL) throws {
        let parts = (0..<8).map { ##"{"name":"叶\##($0)","color":"#ffffff","z":\##(35 - $0 * 10)}"## }.joined(separator: ",")
        let text = ##"{"version":1,"name":"林","materials":{"a":{"base":"#203040"}},"slots":{"panel":{"material":"a"},"selected":{"material":"a"}},"lights":[{"name":"灯","position":[0.5,0,60]}],"halos":["## + parts + "]}"
        let m = try Machine(root, scene: ("my-wood-000001", text)), vm = m.studio
        func leaf(_ i: Int) -> ScenePartID { .init(kind: .halo, index: i) }
        let lamp = ScenePartID(kind: .light, index: 0)
        func shown() -> String {
            vm.outlineRows.map { (r: SceneOutlineRow) -> String in
                let inside = r.group.isEmpty ? "" : "-"
                switch r.kind {
                case .group: return "[\(r.group)]"
                case .box: return inside + "|"
                case .part: return inside + (r.part.flatMap { p in vm.structure.first { $0.target == .part(p) }?.name } ?? "?")
                }
            }.joined(separator: " ")
        }
        let plain = "灯 叶0 叶1 叶2 叶3 | 叶4 叶5 叶6 叶7"
        try equal(plain, shown())

        // 新建：名字不重复，归类不动前后
        try equal("分组", vm.newGroup([leaf(1), leaf(5), lamp]))
        try equal("叶0 [分组] -灯 -叶1 -叶5 叶2 叶3 | 叶4 叶6 叶7", shown())
        try equal("分组 2", vm.newGroup())
        try equal("蕨", vm.renameGroup("分组", to: " 蕨 "))
        try equal("蕨 2", vm.renameGroup("分组 2", to: "蕨"))
        try equal("蕨", vm.renameGroup("蕨", to: "  "))
        try check(vm.openPartGroups == ["蕨", "蕨 2"], "改名后仍展开")
        vm.removeGroup("蕨 2", parts: false)
        m.save()
        try check(m.saved().groups == ["蕨"] && m.saved().minAppVersion == "4.2.0", "存下分组")

        // 拖放：放进标题、组里两行之间、拖出来
        vm.drop([leaf(7)], .into("蕨"))
        try equal("叶0 [蕨] -灯 -叶1 -叶5 -叶7 叶2 叶3 | 叶4 叶6", shown())
        vm.drop([leaf(0)], .beside("part:\(leaf(5).kind.rawValue):5", above: true))
        try equal("[蕨] -灯 -叶1 -叶0 -叶5 -叶7 叶2 叶3 | 叶4 叶6", shown())
        vm.drop([leaf(1), leaf(0)], .bottom)
        try equal("叶2 叶3 | 叶4 [蕨] -灯 -叶5 -叶7 叶6 叶1 叶0", shown())
        let before = vm.scene?.text
        vm.drop([leaf(5)], .into("蕨"))
        vm.drop([leaf(5)], .beside("part:\(leaf(7).kind.rawValue):7", above: true))
        try check(vm.scene?.text == before, "放回原处不算改动")
        vm.drop([lamp], .top)
        try equal("灯 叶2 叶3 | 叶4 [蕨] -叶5 -叶7 叶6 叶1 叶0", shown())
        vm.select(.part(leaf(7)))
        vm.removeGroup("蕨", parts: true)
        try check(vm.selected == .scene && vm.partGroups.isEmpty, "连部件一起删")
        try equal("灯 叶2 叶3 | 叶4 叶6 叶1 叶0", shown())
        vm.undo()
        try equal("灯 叶2 叶3 | 叶4 [蕨] -叶5 -叶7 叶6 叶1 叶0", shown())
        vm.removeGroup("蕨", parts: false)
        try equal("灯 叶2 叶3 | 叶4 叶5 叶6 叶7 叶1 叶0", shown())
        while vm.canUndo { vm.undo() }
        try equal(plain, shown())

        // 落点：标题行是放进去，别的行分上下
        let box = CGRect(x: 0, y: 100, width: 200, height: 20)
        let rows: [(row: SceneOutlineRow, frame: CGRect)] = [(.init(kind: .group, group: "a"), box), (.init(kind: .part, group: "", part: leaf(0)), box.offsetBy(dx: 0, dy: 22))]
        func at(_ y: CGFloat) -> OutlineDrop? { OutlineDrop.at(y, rows: rows) }
        try check(at(90) == .top && at(102) == .into("a") && at(121) == .into("a"), "标题行")
        try check(at(125) == .beside(rows[1].row.id, above: true) && at(138) == .beside(rows[1].row.id, above: false) && at(150) == .bottom, "部件行")

        try laidOut(m, leaf: leaf, shown: shown, plain: plain)
    }

    /// 离屏窗口里的真列表：按排出来的行位置算落点。合成的鼠标事件进不了 SwiftUI，手势本身不在这里查
    @MainActor private static func laidOut(_ m: Machine, leaf: (Int) -> ScenePartID, shown: () -> String, plain: String) throws {
        let vm = m.studio, size = NSSize(width: 270, height: 620)
        func id(_ i: Int) -> String { "part:\(leaf(i).kind.rawValue):\(i)" }
        func show(_ name: String, drag: OutlineDragState? = nil) throws -> OutlineFrames {
            let frames = OutlineFrames()
            let win = NSWindow(contentRect: NSRect(origin: NSPoint(x: -9000, y: -9000), size: size), styleMask: [.borderless], backing: .buffered, defer: false)
            win.isReleasedWhenClosed = false
            win.alphaValue = 0
            win.appearance = NSAppearance(named: .darkAqua)
            let host = NSHostingView(rootView: StudioOutliner(store: m.store, studio: vm, drag: drag, frames: frames).frame(width: size.width, height: size.height))
            win.contentView = host
            defer { win.close() }
            let end = Date().addingTimeInterval(0.3)
            while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.01)) }
            host.layoutSubtreeIfNeeded()
            if let dir = ProcessInfo.processInfo.environment["SUZU_CHECK_IMAGES"], let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) {
                host.cacheDisplay(in: host.bounds, to: rep)
                try rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: dir).appendingPathComponent(name + ".png"))
            }
            return frames
        }
        func drop(_ i: Int, _ to: String, _ at: CGFloat, _ frames: OutlineFrames, _ name: String) throws {
            let rows = vm.outlineRows.compactMap { r in frames.rows[r.id].map { (row: r, frame: $0) } }
            guard let f = frames.rows[to], let spot = OutlineDrop.at(f.minY + f.height * at, rows: rows) else { throw Failure(detail: "大纲里没有 \(to)", line: #line) }
            _ = try show(name, drag: .init(parts: [leaf(i)], title: "叶\(i)", symbol: "sun.haze", at: CGPoint(x: f.minX + 90, y: f.minY + f.height * at), drop: spot))
            vm.drop([leaf(i)], spot)
        }
        vm.newGroup([leaf(1), leaf(2)])
        let first = try show("groups-open")
        let tops = vm.outlineRows.compactMap { first.rows[$0.id]?.minY }
        try check(tops.count == vm.outlineRows.count && tops == tops.sorted(), "每一行都有位置，从上往下")
        try drop(6, "group:分组", 0.5, first, "groups-into")
        try equal("灯 叶0 [分组] -叶1 -叶2 -叶6 叶3 | 叶4 叶5 叶7", shown())
        try drop(2, id(4), 0.9, try show("groups-more"), "groups-line")
        try equal("灯 叶0 [分组] -叶1 -叶6 叶3 | 叶4 叶2 叶5 叶7", shown())
        vm.openPartGroups = []
        try check(try show("groups-closed").rows[id(6)] == nil, "收起来的行不画")
        while vm.canUndo { vm.undo() }
        try equal(plain, shown())
    }
}
