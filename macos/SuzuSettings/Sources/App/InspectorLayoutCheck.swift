import AppKit
import SwiftUI

/// 属性栏与工作台的布局自检：把每个面板的折叠组和双页签全部展开，查有没有控件挤在同一行或溢出边界
@MainActor enum InspectorLayoutCheck {
    /// 一行最高多少。滑块、选单行 24，带说明的开关约 30，配色预设两排按钮约 50
    static let tallest: CGFloat = 60

    static func main(_ path: String, images: String?) -> Int32 {
        let root = URL(fileURLWithPath: path).appendingPathComponent(UUID().uuidString)
        defer { try? FileManager.default.removeItem(at: root) }
        do {
            try run(root, images: images.map { URL(fileURLWithPath: $0) })
            print("布局自检通过")
            return 0
        } catch {
            FileHandle.standardError.write(Data("布局自检没有通过：\(error.localizedDescription)\n".utf8))
            return 1
        }
    }

    private static func run(_ root: URL, images: URL?) throws {
        let m = try SceneSelfCheck.Machine(root), vm = m.studio
        vm.newScene()
        for kind in ScenePartKind.allCases where kind != .model { vm.addPart(kind) }
        vm.addModel(file: "crystal.glb", name: "crystal")
        vm.opensAll = true
        StudioFormStyle.marksRows = true
        defer { StudioFormStyle.marksRows = false }
        var targets: [CanvasTarget] = [.overall, .panel, .base, .item, .highlight, .text, .highlightText, .label, .comment, .marker, .pages, .pager, .frame, .scene]
        targets += vm.structure.map(\.target).filter { $0.part != nil }
        for kind in ScenePartKind.allCases {
            try SceneSelfCheck.check(targets.contains { $0.part?.kind == kind }, "没有查到\(kind)的面板")
        }
        var crowded: [String] = []
        func look(_ t: CanvasTarget, _ name: String) throws {
            vm.select(t)
            turnOn(vm)
            let tabs: [InspectorTab] = vm.inspectorTabs != nil ? [.primary, .secondary] : [.primary]
            for tab in tabs {
                let tag = tabs.count > 1 ? "\(name)-\(tab == .primary ? "p1" : "p2")" : name
                let (rows, image) = try measure(m.store, vm, t, tab: tab, draws: images != nil)
                if let images, let png = image?.representation(using: .png, properties: [:]) {
                    try png.write(to: images.appendingPathComponent(tag + ".png"))
                }
                guard !rows.isEmpty else { throw SceneSelfCheck.Failure(detail: "\(tag) 没有量到设置项", line: #line) }
                for r in rows where r.height > tallest || r.fields > 3 || r.overlapped {
                    crowded.append("\(tag) 有一行高 \(Int(r.height))，数字框 \(r.fields) 个\(r.overlapped ? "（重叠）" : "")")
                }
            }
        }
        for t in targets { try look(t, t.part.map { "part-\($0.kind)" } ?? "\(t)") }
        try panel(vm, images)
        vm.select(.panel)
        vm.setBoard(.item, true)
        vm.setBoard(.base, true)
        vm.setBoard(.pager, true)
        vm.setItemActive(false)
        vm.border = .solid
        try SceneSelfCheck.check(vm.structure.contains { $0.target == .card } && vm.structure.contains { $0.target == .base }, "图层里没有底板和边框")
        for t in [CanvasTarget.card, .base, .pagerPlate] { try look(t, "\(t)") }
        // 没有场景时，背景和选中项多出渐变、描边和阴影
        vm.removeScene()
        for t in [CanvasTarget.panel, .highlight, .card] { try look(t, "plain-\(t)") }
        vm.border = .line
        try look(.base, "plain-base")
        vm.border = .none
        try look(.base, "plain-none")
        if let images {
            vm.newScene()
            for kind in ScenePartKind.allCases where kind != .model { vm.addPart(kind) }
            vm.addModel(file: "crystal.glb", name: "crystal")
            try wholeWindow(m.store, root: root, images: images)
            try titledWindow(m.store, images: images)
        }
        try SceneSelfCheck.check(crowded.isEmpty, "控件挤在一起：" + crowded.joined(separator: "、"))
    }

    /// 整窗离屏预览：验证三栏工作台与底部抽屉展开后的真实视觉效果
    private static func wholeWindow(_ store: SettingsStore, root: URL, images: URL) throws {
        let gallery = ThemeLibraryStore(userDataDir: root)
        let vm = store.studio
        let prevOpen = UserDefaults.standard.bool(forKey: "studio.drawerOpen")
        let prevTab = UserDefaults.standard.string(forKey: "studio.tab")
        defer {
            UserDefaults.standard.set(prevOpen, forKey: "studio.drawerOpen")
            if let prevTab { UserDefaults.standard.set(prevTab, forKey: "studio.tab") }
            vm.opensAll = true
        }
        vm.opensAll = false
        if let model = vm.structure.map(\.target).first(where: { $0.part?.kind == .model }) { vm.select(model) }

        for (drawerOpen, filename) in [(false, "studio-window.png"), (true, "studio-window-drawer.png")] {
            vm.sceneFailed = false
            if let sprite = vm.structure.map(\.target).first(where: { $0.part?.kind == .sprite }), drawerOpen {
                vm.select(sprite)
                vm.setStates(on: true)
            } else if let model = vm.structure.map(\.target).first(where: { $0.part?.kind == .model }) {
                vm.select(model)
            }
            UserDefaults.standard.set(drawerOpen, forKey: "studio.drawerOpen")
            UserDefaults.standard.set(StudioPanel.Tab.states.rawValue, forKey: "studio.tab")
            let size = NSSize(width: 1200, height: 760)
            let rootView = AppearanceView(store: store, gallery: gallery)
                .background(Color(nsColor: .windowBackgroundColor))
            let host = NSHostingView(rootView: rootView)
            let win = NSWindow(contentRect: NSRect(origin: NSPoint(x: -9000, y: -9000), size: size), styleMask: [.borderless], backing: .buffered, defer: false)
            win.isReleasedWhenClosed = false
            win.alphaValue = 0
            win.appearance = NSAppearance(named: ProcessInfo.processInfo.environment["SUZU_LAYOUT_LIGHT"] == nil ? .darkAqua : .aqua)
            win.contentView = host
            win.setContentSize(size)
            defer { win.close() }
            let end = Date().addingTimeInterval(0.6)
            while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
            host.layoutSubtreeIfNeeded()
            if let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) {
                host.cacheDisplay(in: host.bounds, to: rep)
                try rep.representation(using: .png, properties: [:])?.write(to: images.appendingPathComponent(filename))
            }
        }
    }

    /// 带标题栏的设置窗口：每个页面画一张，绘境那张再查红绿灯和顶栏有没有对齐
    private static func titledWindow(_ store: SettingsStore, images: URL) throws {
        let gallery = ThemeLibraryStore(userDataDir: store.userDataDir)
        for name in ["水晶", "光环"] { gallery.saveCurrent(name: name, from: store) }   // 画廊里有卡片才看得出样子
        for section in SettingsSection.allCases {
            let win = NSWindow(contentViewController: NSHostingController(rootView: SettingsRootView(store: store, start: section, quiet: true)))
            SettingsAppDelegate.dress(win)
            win.isReleasedWhenClosed = false
            win.alphaValue = 0
            win.appearance = NSAppearance(named: ProcessInfo.processInfo.environment["SUZU_LAYOUT_LIGHT"] == nil ? .darkAqua : .aqua)
            win.setContentSize(NSSize(width: 1180, height: 760))
            win.setFrameOrigin(NSPoint(x: -9000, y: -9000))
            defer { win.close() }
            let end = Date().addingTimeInterval(section == .gallery ? 3 : 0.8)
            while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
            guard let frame = win.contentView?.superview, let close = win.standardWindowButton(.closeButton),
                  let rep = frame.bitmapImageRepForCachingDisplay(in: frame.bounds) else { continue }
            if section == .appearance {
                let top = frame.bounds.height - close.convert(close.bounds, to: nil).midY
                try SceneSelfCheck.check(abs(top - StudioTitlebar.height / 2) <= 1.5, "红绿灯离窗口顶 \(top)，没有对齐绘境的顶栏")
            }
            frame.cacheDisplay(in: frame.bounds, to: rep)
            try rep.representation(using: .png, properties: [:])?.write(to: images.appendingPathComponent("page-\(section).png"))
        }
    }

    /// 画布下面的状态机面板，最窄时也要放得下一条切换条件
    private static func panel(_ vm: SceneStudio, _ images: URL?) throws {
        guard let t = vm.structure.map(\.target).first(where: { $0.part?.kind == .sprite }) else { return }
        vm.select(t)
        vm.setStates(on: true)
        vm.shownState = 1
        vm.addState()
        vm.addStateMove()
        vm.setMoveCue(2, "after")
        for width in [340.0, 560.0, 900.0] {
            let host = NSHostingView(rootView: StateMachineView(studio: vm).background(Color(nsColor: .windowBackgroundColor)))
            let win = NSWindow(contentRect: NSRect(x: -9000, y: -9000, width: width, height: 320), styleMask: [.borderless], backing: .buffered, defer: false)
            win.isReleasedWhenClosed = false
            win.alphaValue = 0
            win.appearance = NSAppearance(named: .darkAqua)
            win.contentView = host
            defer { win.close() }
            let end = Date().addingTimeInterval(0.3)
            while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
            host.layoutSubtreeIfNeeded()
            var most: CGFloat = 0
            func walk(_ v: NSView) {
                if v is NSControl { most = max(most, v.convert(v.bounds, to: nil).maxX) }
                v.subviews.forEach(walk)
            }
            walk(host)
            try SceneSelfCheck.check(most > 0 && most <= width, "状态机面板宽 \(Int(width)) 时放不下，伸到了 \(Int(most))")
            guard let images, let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { continue }
            host.cacheDisplay(in: host.bounds, to: rep)
            try rep.representation(using: .png, properties: [:])?.write(to: images.appendingPathComponent("states-\(Int(width)).png"))
        }
        vm.shownState = nil
    }

    /// 打开会带出更多设置的开关
    private static func turnOn(_ vm: SceneStudio) {
        vm.boxEffectsToAdd.forEach { vm.setBoxEffect($0, true) }
        for m in NodeTable.modules where m.tier == .extra && !vm.params(m).isEmpty { vm.addEffect(m) }
        if !vm.sceneActive { for o in [StrokeOwner.panel, .highlight] { for id in SceneStudio.plainEffects(o) { vm.setPlainEffect(o, id, true) } } }
        vm.addOns.forEach { vm.setAddOn($0, true) }
        vm.setTextFill("linear")
        for m in NodeTable.modules where m.id == "outline" && !vm.params(m).isEmpty { vm.setEffect(m, "ramp", .string("#FF0000@0,#0000FF@1")) }
        vm.fillIsRamp = true
        vm.outlineIsRamp = true
        vm.shadowIsOwn = true
        vm.texture = "square"
        vm.tremorEnabled = true
        vm.selectStyle = "glow"
        vm.selectPulseEnabled = true
        guard vm.part != nil else { return }
        vm.partLightEnabled = true
        vm.partLightPulseEnabled = true
        vm.pulseEnabled = true
        vm.motionEnabled = true
    }

    /// 表单给每一行垫了一个 StudioRowMark，由它得到行高，再数里面有几个数字框及是否互相重叠
    private static func measure(_ store: SettingsStore, _ vm: SceneStudio, _ t: CanvasTarget, tab: InspectorTab, draws: Bool) throws -> ([(height: CGFloat, fields: Int, overlapped: Bool)], NSBitmapImageRep?) {
        let size = NSSize(width: 320, height: 3400)
        let win = NSWindow(contentRect: NSRect(origin: NSPoint(x: -9000, y: -9000), size: size), styleMask: [.borderless], backing: .buffered, defer: false)
        win.isReleasedWhenClosed = false
        win.alphaValue = 0
        win.appearance = NSAppearance(named: ProcessInfo.processInfo.environment["SUZU_LAYOUT_LIGHT"] == nil ? .darkAqua : .aqua)
        let host = NSHostingView(rootView: AppearanceForm(store: store, studio: vm, options: AppearanceOptions(store.appearance), selected: t, tab: tab))
        win.contentView = host
        win.setContentSize(size)
        defer { win.close() }
        let end = Date().addingTimeInterval(0.3)
        while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
        host.layoutSubtreeIfNeeded()
        var frames: [NSRect] = [], fields: [NSRect] = []
        func walk(_ v: NSView) {
            let f = v.convert(v.bounds, to: nil)
            if v is StudioRowMark.Mark { frames.append(f) }
            if let t = v as? NSTextField, t.isEditable { fields.append(f) }
            v.subviews.forEach(walk)
        }
        walk(host)
        let rows = frames.map { f in
            let inside = fields.filter { f.contains(NSPoint(x: $0.midX, y: $0.midY)) }
            var overlapped = false
            for i in inside.indices {
                for j in (i + 1)..<inside.count where inside[i].intersects(inside[j]) { overlapped = true }
            }
            return (height: f.height, fields: inside.count, overlapped: overlapped)
        }
        guard draws else { return (rows, nil) }
        guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { throw SceneSelfCheck.Failure(detail: "画不出属性栏", line: #line) }
        host.cacheDisplay(in: host.bounds, to: rep)
        return (rows, rep)
    }
}
