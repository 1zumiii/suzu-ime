import Foundation

/// 绘境“场景结构”里的一行
struct StructureItem: Identifiable, Equatable {
    var target: CanvasTarget
    var name: String
    var symbol: String
    var isGroup = false
    var isDivider = false     // 场景部件里标出候选框在哪一层的那一行：不能选，也不能拖
    var shown: Bool?          // nil 表示不能单独隐藏
    var detail = ""
    var id: CanvasTarget { target }
    /// 可以上下拖动来改前后。灯光没有前后
    var canDrag: Bool { target.part.map { $0.kind != .light } ?? false }
}

/// 图层面板左栏的一组：候选框、场景、装饰。右栏列它的子元素
struct StructureGroup: Identifiable, Equatable {
    var head: StructureItem
    var items: [StructureItem] = []
    var id: CanvasTarget { head.target }
    func contains(_ target: CanvasTarget) -> Bool { id == target || items.contains { $0.target == target && !$0.isDivider } }
}

/// 图层右键菜单里的一项，图层列表和画布共用
struct LayerAction: Identifiable {
    var title: String
    var symbol: String
    var destructive = false
    var enabled = true
    var section = false       // 前面加一条分隔线
    var key = ""              // 画布菜单上标出的快捷键
    let run: @MainActor () -> Void
    var id: String { title }
}

/// 动画页里的一条轨道
struct MotionTrack: Identifiable, Equatable {
    enum Source: Hashable { case part(ScenePartID), outline(SceneSlot), background }
    var id: Source
    var name: String
    var subtitle: String
    var symbol: String
    var target: CanvasTarget
    var range: ClosedRange<Double>
    var step: Double
    var unit: String
    var speed: Double
    var canEdit: Bool
    var canReverse: Bool { range.lowerBound < 0 }
}

/// 场景结构和动画两页的内容
extension SceneStudio {
    // MARK: 场景结构

    var structure: [StructureItem] {
        let a = store.appearance
        var out: [StructureItem] = [
            .init(target: .overall, name: String(localized: "候选框"), symbol: "macwindow", isGroup: true),
            .init(target: .panel, name: String(localized: "背景"), symbol: "rectangle"),
            .init(target: ([.base, .frame].contains(selected) ? borderShown : borderInUse) == .image ? .frame : .base, name: String(localized: "边框"), symbol: "square.dashed"),
            .init(target: .item, name: String(localized: "候选词"), symbol: "character.textbox", isGroup: true),
            .init(target: itemActive ? .highlight : .card, name: String(localized: "底板"), symbol: "rectangle.fill"),
            .init(target: itemActive ? .highlightText : .text, name: String(localized: "候选文字"), symbol: "character"),
            .init(target: .label, name: String(localized: "序号"), symbol: "list.number"),
            .init(target: .comment, name: String(localized: "注释"), symbol: "text.bubble", shown: a.showCommentText),
            .init(target: .marker, name: String(localized: "AI 标记"), symbol: "diamond", shown: a.showModelBadge),
            .init(target: .pages, name: String(localized: "翻页"), symbol: "chevron.left.chevron.right", isGroup: true, shown: a.showPagination),
            .init(target: .pagerPlate, name: String(localized: "底板"), symbol: "rectangle.fill"),
            .init(target: .pager, name: String(localized: "箭头"), symbol: "chevron.right"),
            .init(target: .scene, name: String(localized: "场景"), symbol: "light.max", isGroup: true, detail: sceneTitle),
        ]
        if sceneActive, let scene {
            // 灯光在上，其余从前到后
            out += (scene.parts.filter { $0.kind == .light } + scene.layers.compactMap { $0 }).map { p in
                let name = scene.name(of: p)
                return .init(target: .part(p), name: name, symbol: Self.symbol(p.kind), shown: !scene.isHidden(p),
                             detail: name.hasPrefix(p.kind.title) ? "" : p.kind.title)
            }
        }
        func state(_ set: Bool) -> String { set ? String(localized: "已设置") : String(localized: "未设置") }
        out += [
            .init(target: .decor, name: String(localized: "装饰"), symbol: "sparkles", isGroup: true, shown: a.decorationsEnabled),
            .init(target: .background, name: String(localized: "背景图片"), symbol: "photo", detail: state(!a.backgroundImage.isEmpty)),
            .init(target: .widget, name: String(localized: "挂件"), symbol: "pawprint", detail: state(!a.widgetSource.isEmpty)),
        ]
        return out
    }

    var structureGroups: [StructureGroup] {
        var groups: [StructureGroup] = structure.reduce(into: []) { out, item in
            if item.isGroup { out.append(.init(head: item)) } else { out[out.count - 1].items.append(item) }
        }
        if let i = groups.firstIndex(where: { $0.id == .scene }), let first = groups[i].items.firstIndex(where: \.canDrag),
           let box = scene?.layers.firstIndex(of: nil) {
            groups[i].items.insert(.init(target: .overall, name: String(localized: "候选框"), symbol: "macwindow", isDivider: true), at: first + box)
        }
        return groups
    }

    /// 在图层列表里把 items 的第 from 行拖到第 to 行之前：照新位置改前后。拖到灯光上面就是最前
    func dropLayer(_ items: [StructureItem], from: Int, to: Int) {
        guard editable, items.indices.contains(from), (0...items.count).contains(to), let p = items[from].target.part, items[from].canDrag else { return }
        let row = items[..<to].enumerated().filter { $0.offset != from && ($0.element.canDrag || $0.element.isDivider) }.count
        guard scene?.layers.firstIndex(of: p) != row else { return }
        edit { $0.place(p, row: row) }
    }

    func canMoveLayer(_ p: ScenePartID, _ to: LayerMove) -> Bool {
        editable && scene?.atEnd(p, front: to == .front || to == .forward) == false
    }

    func moveLayer(_ p: ScenePartID, _ to: LayerMove) {
        if canMoveLayer(p, to) { edit { $0.arrange(p, to) } }
    }

    /// 对一个图层能做的事；没有时不弹菜单
    func layerActions(_ target: CanvasTarget) -> [LayerAction] {
        guard canChange, let item = structure.first(where: { $0.target == target }) else { return [] }
        var out: [LayerAction] = []
        if let shown = item.shown {
            out.append(.init(title: shown ? String(localized: "隐藏") : String(localized: "显示"), symbol: shown ? "eye.slash" : "eye") { [self] in
                setShown(target, !shown)
            })
        }
        if let p = target.part {
            if item.canDrag {
                func move(_ title: String, _ symbol: String, _ to: LayerMove) {
                    out.append(.init(title: title, symbol: symbol, enabled: canMoveLayer(p, to), section: to == .front) { [self] in moveLayer(p, to) })
                }
                move(String(localized: "置于顶层"), "arrow.up.to.line", .front)
                move(String(localized: "上移一层"), "arrow.up", .forward)
                move(String(localized: "下移一层"), "arrow.down", .backward)
                move(String(localized: "置于底层"), "arrow.down.to.line", .back)
            }
            out.append(.init(title: String(localized: "复制"), symbol: "plus.square.on.square", section: item.canDrag, key: "d") { [self] in select(target); duplicatePart() })
            out.append(.init(title: String(localized: "删除"), symbol: "trash", destructive: true, section: true, key: "\u{8}") { [self] in select(target); deletePart() })
        }
        return out
    }

    static func symbol(_ k: ScenePartKind) -> String {
        switch k { case .light: "lightbulb"; case .model: "cube"; case .ring: "circle.dashed"; case .halo: "sun.haze"; case .sprite: "photo"; case .particles: "sparkles" }
    }

    func setShown(_ target: CanvasTarget, _ shown: Bool) {
        switch target {
        case .comment: store.updateAppearance { $0.showCommentText = shown }
        case .marker: store.updateAppearance { $0.showModelBadge = shown }
        case .pages: store.updateAppearance { $0.showPagination = shown }
        case .decor: store.setDecorationsEnabled(shown)
        case .part(let p): setShown(p, shown)
        default: break
        }
    }

    // MARK: 动画

    var speedPercent: Double {
        get { (store.appearance.sceneSpeed * 100).rounded() }
        set { if newValue != speedPercent { store.updateAppearance { $0.sceneSpeed = newValue / 100 } } }
    }
    var playing: Bool { speedPercent > 0 }

    /// 暂停时记住当前速度，再点恢复
    func togglePlay() {
        if playing { savedSpeed = speedPercent; speedPercent = 0 } else { speedPercent = savedSpeed }
    }


    var tracks: [MotionTrack] {
        var out: [MotionTrack] = []
        func add(_ id: MotionTrack.Source, _ name: String, _ subtitle: String, _ symbol: String, _ target: CanvasTarget, _ base: ClosedRange<Double>,
                 _ step: Double, _ unit: String, _ speed: Double, _ canEdit: Bool) {
            let old = reach[id] ?? base
            let range = min(old.lowerBound, speed)...max(old.upperBound, speed)
            reach[id] = range
            out.append(.init(id: id, name: name, subtitle: subtitle, symbol: symbol, target: target, range: range, step: step, unit: unit,
                             speed: speed, canEdit: canEdit))
        }
        if sceneActive, let scene {
            for p in scene.parts where p.kind == .model || p.kind == .ring {
                add(.part(p), scene.name(of: p), p.kind == .model ? String(localized: "模型旋转") : String(localized: "光环旋转"),
                    Self.symbol(p.kind), .part(p), -180...180, 1, "°/s", speed(.part(p)), editable)
            }
            let slots: [(SceneSlot, String, CanvasTarget)] = [
                (.selected, String(localized: "选中项描边"), .highlight), (.panel, String(localized: "背景描边"), .panel),
                (.item, String(localized: "候选卡片描边"), .card), (.header, String(localized: "拼音串背景描边"), .panel),
                (.base, String(localized: "边框描边"), .base), (.pager, String(localized: "翻页底板描边"), .pagerPlate),
            ]
            for (s, name, target) in slots {
                guard scene.outlineColors(s) != nil else { continue }
                let v = speed(.outline(s))
                if !scene.outlineIsGradient(s), v == 0 { continue }
                add(.outline(s), name, String(localized: "描边流动"), "wand.and.rays", target, -180...180, 5, "°/s", v, editable)
            }
        }
        let a = store.appearance
        if !a.backgroundImage.isEmpty, !sceneActive {
            add(.background, String(localized: "背景图片"), String(localized: "循环滚动"), "photo", .background,
                0...AppearanceSettings.backgroundScrollSpeedRange.upperBound, 1, "pt/s", speed(.background), a.decorationsEnabled && canChange)
        }
        return out
    }

    private func speed(_ source: MotionTrack.Source) -> Double {
        let a = store.appearance
        switch source {
        case .part(let p):
            return (p.kind == .model ? scene?.number(p, "spin", 0, index: 1) : scene?.number(p, "speed", 0))?.rounded() ?? 0
        case .outline(let s): return scene?.outlineNumber(s, "speed", 0) ?? 0
        case .background: return a.backgroundScroll && a.backgroundFit == SkinFit.height.rawValue ? a.backgroundScrollSpeed : 0
        }
    }

    func setSpeed(_ source: MotionTrack.Source, _ v: Double) {
        guard v.isFinite, v != speed(source) else { return }
        switch source {
        case .part(let p):
            edit { if p.kind == .model { $0.set(p, "spin", index: 1, v, defaults: [0, 0, 0]) } else { $0.set(p, "speed", v) } }
        case .outline(let s): edit { $0.setOutline(s, "speed", v) }
        case .background:
            store.updateAppearance {
                $0.backgroundScroll = v > 0
                if v > 0 {
                    $0.backgroundFit = SkinFit.height.rawValue
                    $0.backgroundScrollSpeed = v
                }
            }
        }
    }
}
