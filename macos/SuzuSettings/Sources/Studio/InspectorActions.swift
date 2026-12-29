import SwiftUI

/// 属性栏右上角的两个按钮：重置当前元素、添加效果。都只管选中的元素
struct InspectorActions: View {
    @ObservedObject var store: SettingsStore
    let studio: SceneStudio

    var body: some View {
        let target = studio.selected, effects = studio.effectsToAdd
        let fresh = Self.reset(store.appearance, target, sceneOff: !studio.sceneActive)
        HStack(spacing: 4) {
            Button { store.updateAppearance { $0 = fresh }; studio.keptEffects = [] } label: { icon(String(localized: "重置当前元素"), "arrow.counterclockwise") }
                .disabled(fresh == store.appearance)
                .help("重置当前元素")
            Menu {
                ForEach(effects, id: \.id) { e in
                    let title = SceneStudio.effectTitle(e.id, text: studio.textNode != nil)
                    Button(title) {
                        studio.setOpen("-" + title, false)
                        e.add()
                    }
                }
            } label: { icon(String(localized: "添加效果"), "plus") }
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(effects.isEmpty)
                .help("添加效果")
        }
        .buttonStyle(.borderless)
        .menuStyle(.button)
    }

    private func icon(_ title: String, _ symbol: String) -> some View {
        Label(title, systemImage: symbol).labelStyle(.iconOnly).frame(width: 26, height: 26).contentShape(Rectangle())
    }

    /// 背景颜色没有默认值可回，保留。使用场景时描边和阴影由场景决定，不动
    static func reset(_ a: AppearanceSettings, _ target: CanvasTarget, sceneOff: Bool) -> AppearanceSettings {
        var s = a
        for k in target.ownNumbers { s[keyPath: k] = nil }
        for k in target.ownStrings { s[keyPath: k] = nil }
        let node: String? = switch target {
        case .text, .highlightText: "text"
        case .label: "label"
        case .comment: "comment"
        case .marker: "marker"
        case .pager: "arrow"
        default: nil
        }
        for p in node.flatMap({ NodeTable.text[$0] })?.values.flatMap(\.values) ?? [] where p.nested { s.nodeStyles?[p.key] = nil }
        if let text = node.flatMap(TextNode.init) { s.setFollowsText(text, false) }
        let d = AppearanceSettings()
        if target == .panel { s.cornerRadius = d.cornerRadius }
        if target == .panel || target == .highlight {
            for c in ["TopLeft", "TopRight", "BottomRight", "BottomLeft"] { s.nodeStyles?[(target == .panel ? "corner" : "highlightCorner") + c] = nil }
        }
        guard sceneOff else { return s }
        if target == .panel {
            s.glassSheen = nil
            s.shadowMode = d.shadowMode; s.shadowColorHex = d.shadowColorHex; s.shadowRadius = d.shadowRadius; s.shadowSpread = d.shadowSpread
            s.shadowOffsetX = d.shadowOffsetX; s.shadowOffsetY = d.shadowOffsetY
        } else if target == .base {
            s.borderColorHex = d.borderColorHex; s.borderPerSide = false
            for k in [\AppearanceSettings.borderWidth, \.borderTop, \.borderRight, \.borderBottom, \.borderLeft] { s[keyPath: k] = 0 }
            s.borderSegmented = nil; s.borderRoundCaps = nil
            for k in [\AppearanceSettings.borderCornerTopLeft, \.borderCornerTopRight, \.borderCornerBottomRight, \.borderCornerBottomLeft,
                      \.borderSpanTop, \.borderSpanRight, \.borderSpanBottom, \.borderSpanLeft] { s[keyPath: k] = nil }
        } else if target == .highlight {
            s.highlightBorderColorHex = nil; s.highlightBorderSegmented = nil; s.highlightBorderRoundCaps = nil
            for k in [\AppearanceSettings.highlightBorderWidth, \.highlightBorderTop, \.highlightBorderRight, \.highlightBorderBottom, \.highlightBorderLeft,
                      \.highlightBorderCornerTopLeft, \.highlightBorderCornerTopRight, \.highlightBorderCornerBottomRight, \.highlightBorderCornerBottomLeft,
                      \.highlightBorderSpanTop, \.highlightBorderSpanRight, \.highlightBorderSpanBottom, \.highlightBorderSpanLeft] { s[keyPath: k] = nil }
            s.highlightShadow = d.highlightShadow; s.highlightShadowColorHex = d.highlightShadowColorHex
            s.highlightShadowRadius = d.highlightShadowRadius; s.highlightShadowSpread = d.highlightShadowSpread
            s.highlightShadowOffsetX = d.highlightShadowOffsetX; s.highlightShadowOffsetY = d.highlightShadowOffsetY
        }
        return s
    }
}

extension SceneStudio {
    /// 没有场景时底板可以有的效果。背景的描边归在“边框”里
    static func plainEffects(_ owner: StrokeOwner) -> [String] { owner == .panel ? ["gradient", "sheen", "shadow"] : ["gradient", "outline", "shadow"] }

    /// 选中的元素还能加哪些效果
    var effectsToAdd: [(id: String, add: () -> Void)] {
        if textNode != nil {
            return NodeTable.modules.filter { $0.tier == .extra && !params($0).isEmpty && effect($0) == .none }.map { m in (m.id, { self.addEffect(m) }) }
        }
        let more = addOns.filter { !hasAddOn($0) }
        if !more.isEmpty { return addOnsEditable ? more.map { e in (e.id, { self.setAddOn(e, true) }) } : [] }
        guard [.panel, .card, .highlight, .base, .pagerPlate].contains(selected), !(selected == .base && borderShown != .solid), !(selected == .highlight && !highlightShown) else { return [] }
        if sceneActive {
            guard hasMaterial, materialEditable else { return [] }
            return boxEffectsToAdd.filter { !(selected == .panel && $0 == "outline") }.map { id in (id, { self.setBoxEffect(id, true) }) }
        }
        guard selected == .panel || selected == .highlight else { return [] }
        let owner: StrokeOwner = selected == .panel ? .panel : .highlight
        return Self.plainEffects(owner).filter { !hasPlainEffect(owner, $0) }.map { id in (id, { self.setPlainEffect(owner, id, true) }) }
    }
}
