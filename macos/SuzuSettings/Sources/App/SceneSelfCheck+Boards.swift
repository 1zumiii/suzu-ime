import AppKit
import SwiftUI

extension SceneSelfCheck {
    private typealias Material = SceneStudio.MaterialField

    /// 增删底板、点阵、描边中间色，以及折叠分组的现状
    static func boardsAndTexture(_ root: URL) throws {
        let m = try Machine(root) { $0.borderWidth = 1.5; $0.shadowMode = PanelShadowMode.none.rawValue }, vm = m.studio
        try equal(["1.5 pt", "无", "无", "无"], [vm.borderSummary, vm.shadowSummary, vm.highlightShadowSummary, vm.highlightBorderSummary])
        // 分别设置从现在的粗细起；左侧短竖条只画左边。改回来以后文件里不留多余的键
        vm.stroke(.panel).segment(true)
        try check(vm.borderSummary == "边角独立" && vm.stroke(.panel).width(.topLeft) == 1.5, "独立设置边角")
        vm.stroke(.highlight).leftBar()
        try equal([3, 0, 0, 60], [vm.stroke(.highlight).width(.left), vm.stroke(.highlight).width(.top), vm.stroke(.highlight).width(.topLeft),
                                  vm.stroke(.highlight).span(.left)])
        m.save()
        try check(m.onDisk.stroke(.highlight) == m.store.appearance.stroke(.highlight), "描边没有存下来")
        vm.stroke(.panel).segment(false)
        vm.stroke(.highlight).segment(false)
        // 预设：“完整”不改原来的粗细，“底边线”“四角”只留各自的几段
        vm.stroke(.panel).whole()
        try check(!vm.stroke(.panel).parts.segmented && m.store.appearance.borderWidth == 1.5, "完整边框改了粗细")
        let old = try Machine(root) { ($0.borderPerSide, $0.borderTop, $0.borderRight, $0.borderBottom, $0.borderLeft) = (true, 1, 2, 3, 0) }
        old.studio.stroke(.panel).whole()
        try check(!old.store.appearance.borderPerSide && old.store.appearance.borderWidth == 3, "旧的只分四边没收成整圈")
        try numericField(vm)
        vm.stroke(.highlight).bottomLine()
        try equal([2, 0, 0, 100], [vm.stroke(.highlight).width(.bottom), vm.stroke(.highlight).width(.left), vm.stroke(.highlight).width(.bottomLeft),
                                   vm.stroke(.highlight).span(.bottom)])
        vm.stroke(.highlight).cornersOnly()
        try equal([2, 0, 70], [vm.stroke(.highlight).width(.topLeft), vm.stroke(.highlight).width(.top), vm.stroke(.highlight).span(.top)])
        vm.stroke(.highlight).segment(false)
        try check(NumericField.format(3.75, step: 0.25) == "3.75" && NumericField.format(3.5, step: 0.25) == "3.5"
                  && NumericField.format(3.5, step: 0.5) == "3.5", "数值没按步长显示")
        m.store.updateAppearance { $0.highlightStrokeWidth = 0 }
        m.save()
        try check(m.onDisk.borderWidth == 1.5 && !String(decoding: try Data(contentsOf: AppearanceSettings.fileURL(in: m.dir)), as: UTF8.self)
            .contains("Segmented"), "改回统一粗细")
        vm.select(.panel)
        try check(!vm.boardsEditable, "还没有场景，不能增删底板")
        vm.newScene()
        vm.select(.panel)
        try equal([.panel], vm.panelSlotsHere)
        try check(vm.boxEffects.contains("outline") && !vm.boxEffects.contains("texture") && vm.outlineSummary == "1.5 pt", "空白场景接过来的效果")
        m.save()

        // 选“独立卡片”就有卡片；打开卡片也会换成这个排版
        vm.layoutTemplate = SceneStudio.cardGrid
        try check(vm.hasBoard(.item), "独立卡片没有卡片")
        vm.settle()
        vm.undo()
        try check(!vm.hasBoard(.item) && vm.layoutTemplate.isEmpty, "一步撤销")
        vm.setBoard(.item, true)
        try check(vm.hasBoard(.item) && vm.structure.contains { $0.target == .card }, "候选词有了底板")
        vm.slot = .item
        try check(vm.layoutTemplate == SceneStudio.cardGrid && vm.slot == .item && vm.value(.opacity as Material) == 16 && vm.hasOwnColor, "新加的卡片")
        vm.setMaterialColor("#112233FF")
        try equal("#112233", vm.materialColor)

        // 去掉整块底板后，剩下的几块不能还是半透明的
        vm.setBoard(.header, true)
        vm.setBoard(.panel, false)
        try equal([1, 1], [vm.scene!.materialNumber(.item, "opacity"), vm.scene!.materialNumber(.header, "opacity")])
        try equal([.item, .header], vm.panelSlotsHere)
        vm.slot = .item
        try check(!vm.hasOwnColor, "没有整块底板时，卡片用配色里的底板颜色")
        vm.setBoard(.panel, true)
        try equal([.panel, .item, .header], vm.panelSlotsHere)

        vm.slot = .panel
        vm.texture = "dot"
        vm.set(.dotSpacing, 20)
        try equal([20, 15], [vm.value(.dotSpacing), vm.value(.dotStrength)])
        vm.gradientEnabled = true
        try check(vm.boxEffects.contains("gradient") && vm.boxEffects.contains("texture"), "加上渐变和圆点")
        vm.setGradientColor("#FF8800")
        vm.set(.glow, 100)
        try equal("#FF8800", vm.gradient?.color)
        vm.setGradientColor("#A855F7")
        try check(vm.gradient?.color == "#A855F7" && vm.scene!.text.contains("\"color\": \"#A855F7\""), "发光的材质改的是光的颜色")
        vm.setBoxEffect("glow", false)
        try equal("#A855F7", vm.gradient?.color)
        vm.texture = "none"
        vm.gradientEnabled = false
        try check(!vm.scene!.text.contains("dots") && !vm.scene!.text.contains("gradient"), "关掉纹理")

        vm.set(.outlineWidth, 2)                 // 底板去掉又加回来，描边要重新加
        try check(!vm.outlineCanFlow, "只有一种颜色")
        for _ in 0..<3 { vm.addOutlineMiddle() }
        try check(vm.outlineMiddle.count == 2 && !vm.canAddOutlineMiddle, "中间色最多两个")
        vm.setOutlineMiddle(at: 1, "#FF0000")
        vm.set(.outlineAngle, 45)
        try check(vm.outlineCanFlow && vm.outlineMiddle == ["#FFFFFF", "#FF0000"] && vm.value(.outlineAngle) == 45, "两端相同、中间不同也能流动")
        vm.removeOutlineMiddle()
        vm.removeOutlineMiddle()
        try check(vm.outlineMiddle.isEmpty && !vm.outlineCanFlow, "移除色标")
        m.save()
        try equal(1, m.own.count)
    }

    @MainActor
    @Observable
    fileprivate final class FieldValue {
        var value = 1.0
        var commits: [Double] = []
    }
    private struct FieldHost: View {
        let model: FieldValue
        var body: some View {
            NumericField(title: "边框宽度", value: model.value, range: 0...8, step: 0.25) { model.value = $0; model.commits.append($0) }
        }
    }
    private final class FieldWindow: NSWindow {
        override var isKeyWindow: Bool { true }
        override var canBecomeKey: Bool { true }
        override func constrainFrameRect(_ r: NSRect, to screen: NSScreen?) -> NSRect { r }
    }

    /// 数字框：输到一半换边、换元素时先写到原来的位置；光标还在框里时值被别处改了，离开时不写回旧数字
    private static func numericField(_ vm: SceneStudio) throws {
        func pump() { let end = Date().addingTimeInterval(0.25); while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) } }
        func find(_ v: NSView) -> NSTextField? { (v as? NSTextField).flatMap { $0.isEditable ? $0 : nil } ?? v.subviews.lazy.compactMap(find).first }
        let model = FieldValue()
        let win = FieldWindow(contentRect: NSRect(x: -9000, y: -9000, width: 120, height: 40), styleMask: [.borderless], backing: .buffered, defer: false)
        win.isReleasedWhenClosed = false
        win.alphaValue = 0
        let host = NSHostingView(rootView: FieldHost(model: model))
        win.contentView = host
        win.orderBack(nil)
        defer { win.close() }
        pump()
        guard let field = find(host), win.makeFirstResponder(field) else { throw Failure(detail: "数字框没有出现", line: #line) }
        pump()
        guard let editor = field.currentEditor() as? NSTextView else { throw Failure(detail: "数字框不能输入", line: #line) }
        editor.selectAll(nil)
        editor.insertText("7", replacementRange: editor.selectedRange())
        pump()
        try check(model.commits.isEmpty, "没输完就生效了")
        vm.select(vm.selected == .panel ? .highlight : .panel)
        try equal([7], model.commits)
        NumericField.commitPending()
        model.value = 2
        pump()
        try check(field.stringValue == "2.0", "光标还在时没跟着换：\(field.stringValue)")
        win.makeFirstResponder(nil)
        pump()
        try check(model.value == 2 && model.commits == [7], "离开时写回了旧数字：\(model.commits)")
    }

    /// 五种文字用同一套属性：选中跟随平时，序号等跟随候选文字，调到 0 与移除是两回事
    static func nodes(_ root: URL) throws {
        let m = try Machine(root), vm = m.studio
        try check(NodeTable.text.count == 5 && NodeTable.text.values.allSatisfy { $0.count == 2 }, "节点表")
        guard let glow = NodeTable.modules.first(where: { $0.id == "glow" }), let offset = NodeTable.modules.first(where: { $0.id == "offset" }) else {
            throw Failure(detail: "没有发光和偏移", line: #line)
        }
        func number(_ id: String) -> Double { vm.number(vm.param(id)!) }
        vm.select(.text)
        try check(vm.effect(glow) == .none, "默认不发光")
        vm.addEffect(glow)
        try check(vm.effect(glow) == .own && m.store.appearance.textGlowColorHex != nil, "加上发光")
        vm.set(vm.param("glow_size")!, .number(6))
        vm.setItemActive(true)
        try check(vm.selected == .highlightText && vm.effect(glow) == .inherited && number("glow_size") == 6, "选中跟随平时")
        vm.select(.label)
        try check(vm.itemActive && vm.effect(glow) == .inherited, "序号跟随候选文字，状态不变")
        vm.set(vm.param("glow_strength")!, .number(0))
        try check(vm.effect(glow) == .own && number("glow_strength") == 0 && number("glow_size") == 6, "强度为 0 仍有这种效果，其余照旧跟随")
        m.save()
        let read = AppearanceSettings.load(from: m.dir)
        try check(read.nodeStyles?["highlightLabelGlowStrength"] == .number(0), "0 要存下来")
        vm.removeEffect(glow)
        try check(vm.effect(glow) == .off && TextStyles(m.store.appearance, in: m.dir).look(.label, active: true) == nil, "移除跟随来的就是关闭")
        try check(TextStyles(m.store.appearance, in: m.dir).look(.label, active: false) != nil, "只关选中的")
        vm.followEffect(glow)
        try check(vm.effect(glow) == .inherited, "恢复跟随")

        // 颜色跟随候选文字：改文字一起变，单独改就不再跟随，关掉回到原来的颜色
        vm.setItemActive(false)
        for (target, key) in [(CanvasTarget.label, \AppearanceSettings.labelColorHex), (.comment, \.commentColorHex)] {
            vm.select(target)
            let before = vm.textColor
            try check(vm.colorFollowsText == false, "默认不跟随")
            vm.setColorFollowsText(true)
            vm.setColor(\.textColorHex, "#66686A")
            m.save()
            let style = CandidateStyle(AppearanceSettings.load(from: m.dir), scene: nil).config
            let drawn = key == \.labelColorHex ? style.label_color : style.comment_color
            try check(vm.textColor == "#66686A" && drawn.r == 0x66 && drawn.g == 0x68 && drawn.b == 0x6A, "跟着候选文字变")
            vm.setColorFollowsText(false)
            try check(vm.textColor == before, "关掉回到原来的颜色")
            vm.setColorFollowsText(true)
            vm.setTextColor("#123456")
            try check(vm.colorFollowsText == false && vm.textColor == "#123456", "单独改颜色就不再跟随")
        }
        vm.setItemActive(true)
        vm.select(.marker)
        try check(vm.colorFollowsText == true, "选中的标记跟随")
        vm.setColorFollowsText(false)
        vm.setColor(\.highlightTextColorHex, "#ABCDEF")
        try check(vm.textColor != "#ABCDEF", "选中状态关掉跟随")
        vm.setColorFollowsText(true)
        try check(vm.textColor == "#ABCDEF", "选中状态恢复跟随")

        // 箭头和候选文字无关，能翻与不能翻各设各的
        vm.select(.pager)
        try check(vm.effect(glow) == .none, "箭头不跟随候选文字")
        vm.addEffect(glow)
        vm.pagerDisabled = true
        try check(vm.effect(glow) == .none, "不能翻时没有")
        vm.setTextColor("#FF0000")
        try check(vm.textColor == "#FF0000" && vm.color(\.pagerColorHex) != "#FF0000", "不能翻时的颜色")

        // 偏移一直能调，不用先加上
        vm.setItemActive(false)
        vm.select(.comment)
        try check(offset.tier == .type && vm.params(offset).count == 2 && !vm.effectsToAdd.contains { $0.id == "offset" }, "偏移不在“＋”里")
        vm.set(vm.param("offset_x")!, .number(3))
        m.save()
        try check(AppearanceSettings.load(from: m.dir).commentOffsetX == 3, "注释的偏移")

        // 去掉再加上背景，候选底板看上去不变
        do {
            let k = try Machine(root), v = k.studio
            v.newScene()
            v.select(.card)
            v.setBoard(.item, true)
            v.setMaterialColor("#112233")
            v.setBoard(.panel, false)
            try check(v.color(\.panelBackgroundHex) == "#112233", "去掉背景后候选底板的颜色")
            v.setBoard(.panel, true)
            try check(v.hasOwnColor && v.materialColor == "#112233", "加上背景后候选底板的颜色")
        }

        // 没有场景时，底板的效果也是加上才有
        for id in ["gradient", "outline", "shadow"] {
            vm.setPlainEffect(.highlight, id, false)
            try check(!vm.hasPlainEffect(.highlight, id), "\(id) 移除")
            vm.setPlainEffect(.highlight, id, true)
            try check(vm.hasPlainEffect(.highlight, id), "\(id) 加上")
        }
        m.store.updateAppearance { $0.highlightStrokeWidth = 0 }
        try check(vm.hasPlainEffect(.highlight, "outline"), "描边调到 0 仍留着")
    }
}

extension SceneSelfCheck {
    /// 画廊卡片平时是静止的一帧，鼠标停上去才动、轮流换选，移开后回到原样
    @MainActor static func hovering() throws {
        func pump(_ seconds: Double, until done: () -> Bool = { false }) {
            let end = Date(timeIntervalSinceNow: seconds)
            while !done(), Date() < end { RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.02)) }
        }
        guard !CalmMotion.holdsStill() else { return }
        let card = CandidateThumbnail.ThumbnailView()
        card.frame = NSRect(x: 0, y: 0, width: 300, height: 112)
        card.update(CandidateThumbnail(settings: AppearanceSettings(), userDataDir: FileManager.default.temporaryDirectory))
        card.play(true)
        card.play(false)
        pump(0.4)
        try check(!card.isPlaying && card.highlighted == 0, "鼠标路过时不动")
        card.play(true)
        pump(4) { card.highlighted == 1 }
        try check(card.isPlaying && card.highlighted == 1, "停在卡片上时轮流换选")
        card.play(false)
        try check(!card.isPlaying && card.highlighted == 0, "移开后回到静止")
    }
}
