import AppKit
import SwiftUI

/// 属性栏的布局自检：把每个面板的折叠组全部展开，查有没有几个控件挤在同一行。约定见 StudioRows.swift
@MainActor enum InspectorLayoutCheck {
    /// 一行最高多少。滑块行约 58，带说明的开关约 60，配色预设两排按钮约 66
    static let tallest: CGFloat = 80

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
        var targets: [CanvasTarget] = [.overall, .panel, .base, .item, .highlight, .text, .highlightText, .label, .comment, .marker, .pages, .pager, .frame, .scene]
        targets += vm.structure.map(\.target).filter { $0.part != nil }
        for kind in ScenePartKind.allCases {
            try SceneSelfCheck.check(targets.contains { $0.part?.kind == kind }, "没有查到\(kind)的面板")
        }
        var crowded: [String] = []
        func look(_ t: CanvasTarget, _ name: String) throws {
            vm.select(t)
            turnOn(vm)
            let (rows, image) = try measure(m.store, vm, t, draws: images != nil)
            if let images, let png = image?.representation(using: .png, properties: [:]) { try png.write(to: images.appendingPathComponent(name + ".png")) }
            guard !rows.isEmpty else { throw SceneSelfCheck.Failure(detail: "\(name) 没有量到设置项", line: #line) }
            for r in rows where r.height > tallest || r.fields > 1 { crowded.append("\(name) 有一行高 \(Int(r.height))，数字框 \(r.fields) 个") }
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
        try SceneSelfCheck.check(crowded.isEmpty, "控件挤在一起：" + crowded.joined(separator: "、"))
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
            let host = NSHostingView(rootView: StateMachineView(studio: vm))
            let win = NSWindow(contentRect: NSRect(x: -9000, y: -9000, width: width, height: 320), styleMask: [.borderless], backing: .buffered, defer: false)
            win.isReleasedWhenClosed = false
            win.alphaValue = 0
            win.appearance = NSAppearance(named: .darkAqua)
            win.contentView = host
            defer { win.close() }
            let end = Date().addingTimeInterval(0.3)
            while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
            host.layoutSubtreeIfNeeded()
            // 有控件伸到右边界外就是放不下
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

    /// 表单的每一行都有一个与卡片同宽的焦点框，由它得到行高，再数里面有几个数字框
    private static func measure(_ store: SettingsStore, _ vm: SceneStudio, _ t: CanvasTarget, draws: Bool) throws -> ([(height: CGFloat, fields: Int)], NSBitmapImageRep?) {
        let size = NSSize(width: 300, height: 3400)
        let win = NSWindow(contentRect: NSRect(origin: NSPoint(x: -9000, y: -9000), size: size), styleMask: [.borderless], backing: .buffered, defer: false)
        win.isReleasedWhenClosed = false
        win.alphaValue = 0
        win.appearance = NSAppearance(named: ProcessInfo.processInfo.environment["SUZU_LAYOUT_LIGHT"] == nil ? .darkAqua : .aqua)
        let host = NSHostingView(rootView: AppearanceForm(store: store, studio: vm, options: AppearanceOptions(store.appearance), selected: t))
        win.contentView = host
        win.setContentSize(size)
        defer { win.close() }
        let end = Date().addingTimeInterval(0.3)
        while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
        host.layoutSubtreeIfNeeded()
        var frames: [NSRect] = [], fields: [NSRect] = []
        func walk(_ v: NSView) {
            let f = v.convert(v.bounds, to: nil)
            if String(describing: type(of: v)).contains("FocusRing"), f.width >= size.width - 42 { frames.append(f) }
            if let t = v as? NSTextField, t.isEditable { fields.append(f) }
            v.subviews.forEach(walk)
        }
        walk(host)
        let rows = frames.map { f in (height: f.height, fields: fields.filter { f.contains(NSPoint(x: $0.midX, y: $0.midY)) }.count) }
        guard draws else { return (rows, nil) }
        guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { throw SceneSelfCheck.Failure(detail: "画不出属性栏", line: #line) }
        host.cacheDisplay(in: host.bounds, to: rep)
        return (rows, rep)
    }
}
