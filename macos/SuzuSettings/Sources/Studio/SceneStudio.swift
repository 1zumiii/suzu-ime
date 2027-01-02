import AppKit

/// 方寸绘境的编辑状态：选中的元素、正在编辑的场景、撤销和重做。规则与 Windows 的 AppearanceViewModel 相同。
/// 自己保存的场景直接改；内置的和别人的只读，改动存成一份草稿，见 SceneStudio+Drafts
@MainActor
@Observable
final class SceneStudio {
    @ObservationIgnored unowned let store: SettingsStore

    init(store: SettingsStore) {
        self.store = store
        settled = Look(settings: store.appearance, scene: "", drafted: false)
        syncScene(reload: true)
        rebuildThemes()
        settled = currentLook
        SceneModels.prune(in: scenesDir, unsaved: [])
    }

    var scenesDir: URL { SceneFiles.directory(in: store.userDataDir) }
    var sceneID: String { store.appearance.sceneTheme }
    var canChange: Bool { !store.skinBusy && !store.themeBusy }

    // 动画页用，见 SceneStudio+Motion
    @ObservationIgnored var savedSpeed = 100.0
    /// 预览画布当前高亮的示例候选序号，点“演一遍换选”时轮换
    var previewHighlighted = 0
    func previewNextCandidate() { previewHighlighted = (previewHighlighted + 1) % 5 }
    /// 场景文件里的转速没有上限。滑块范围要先容得下现在的值，拖慢之后也不缩回去，免得滑块在手里跳
    @ObservationIgnored var reach: [MotionTrack.Source: ClosedRange<Double>] = [:]

    // MARK: 可用的场景

    /// 资源库和下拉框里的一项。改过的只读场景仍是一项，draftID 是那份修改的编号
    struct Entry: Identifiable, Equatable {
        var id: String           // “无”是空串
        var name: String
        var draftID: String?
        var canDelete = false
        var info: SceneThemeInfo?    // 选中这一项时用的场景

        var title: String { draftID == nil ? name : String(localized: "\(name) · 已修改") }
        /// 选中这一项时用哪个场景：有修改就用修改过的
        var target: String { draftID ?? id }
        func uses(_ scene: String) -> Bool { scene == id || scene == draftID }
    }

    /// 第一项是“无”
    private(set) var entries = [Entry(id: "", name: String(localized: "无"))]
    var entry: Entry? { entries.first { $0.uses(sceneID) } }

    /// 磁盘上的场景加上还没写进文件的
    func rebuildThemes() {
        var list = SceneThemeInfo.list(userDataDir: store.userDataDir).filter { !dropped.contains($0.id) && unsaved[$0.id] == nil }
        list += unsaved.map { SceneThemeInfo(id: $0.key, text: $0.value) }
        var drafts: [String: SceneThemeInfo] = [:], next = [Entry(id: "", name: String(localized: "无"))]
        let known = SceneThemeInfo.sorted(list).map { ($0, SceneIdentity($0.id)) }
        for (info, identity) in known where identity.owner == .draft { drafts[identity.baseID] = info }
        if let d = drafts.removeValue(forKey: SceneDocument.blankID) {
            next[0].draftID = d.id
            next[0].info = d
        }
        for (info, identity) in known where identity.owner != .draft {
            let d = drafts.removeValue(forKey: info.id)
            next.append(Entry(id: info.id, name: info.name, draftID: d?.id, canDelete: identity.owner == .own, info: d ?? info))
        }
        // 原来的场景已经不在了
        next += SceneThemeInfo.sorted(Array(drafts.values)).map { Entry(id: $0.id, name: $0.name, canDelete: true, info: $0) }
        // 当前主题的文件不在了也保留一项，免得悄悄改掉用户的选择
        if !next.contains(where: { $0.uses(sceneID) }) { next.append(Entry(id: sceneID, name: sceneID, info: SceneThemeInfo(id: sceneID, name: sceneID))) }
        if next != entries { entries = next }
    }

    var sceneTitle: String {
        entry?.title ?? sceneID
    }

    /// 选了场景但文件缺失或内容有误，候选框按普通样式显示。由画布的结果得知
    var sceneFailed = false
    var showsHDR = false      // 画布所在的屏幕正以扩展范围显示
    @ObservationIgnored var playAction: ((Int32) -> Void)?     // 画布给的，见 StudioCanvasView.play

    var heldState: StateHold?     // 见 stateHold

    /// 正按场景显示。此时描边和阴影由场景决定，对应的设置不显示
    var sceneActive: Bool { !sceneID.isEmpty && !sceneFailed }

    /// 当前场景的颜色等信息，含还没保存的改动
    private var info: SceneThemeInfo? {
        guard let scene else { return entry?.info }
        let text = scene.text
        if infoCache.text != text { infoCache = (text, SceneThemeInfo(id: scene.id, text: text)) }
        return infoCache.info
    }
    @ObservationIgnored private var infoCache = (text: "", info: SceneThemeInfo(id: "", name: ""))
    var sceneMoves: Bool { sceneActive && info?.moves == true }
    var followsUserColors: Bool { sceneActive && scene?.followsUserColors == true }
    var ownsColors: Bool { sceneActive && !followsUserColors }
    /// 用户改过场景的颜色，可以恢复
    var recolored: Bool { ownsColors && store.appearance.sceneCustomColors }

    /// 除了正在用的，还有自己做过的场景
    var hasOtherScenes: Bool { entries.contains { $0.canDelete && !$0.uses(sceneID) } }

    /// 去掉场景效果，回到普通样式；场景文件还在。可以撤销
    func removeScene() { selectScene("") }

    func selectScene(_ id: String) {
        guard id != sceneID, canChange else { return }
        sceneFailed = false
        store.updateAppearance {
            $0.sceneCustomColors = false   // 换了场景就先用它自己的颜色
            $0.sceneTheme = id
        }
        syncScene()
        rebuildThemes()
    }

    // MARK: 颜色

    typealias ColorKey = WritableKeyPath<AppearanceSettings, String>
    nonisolated(unsafe) static let sceneColors: [(ColorKey, KeyPath<SceneThemeInfo.Colors, String?>)] = [
        (\.panelBackgroundHex, \.panel), (\.highlightBackgroundHex, \.selected), (\.textColorHex, \.text),
        (\.highlightTextColorHex, \.selectedText), (\.labelColorHex, \.label), (\.commentColorHex, \.comment),
        (\.pagerColorHex, \.label),   // 场景没有单独的箭头颜色
    ]

    /// 实际显示的颜色：场景自己的颜色优先，场景没有指定的用外观里的
    func color(_ key: ColorKey) -> String {
        if ownsColors, !store.appearance.sceneCustomColors, let k = Self.sceneColors.first(where: { $0.0 == key })?.1,
           let hex = info?.colors[keyPath: k] { return hex }
        if key == \.labelColorHex { return store.appearance.labelColorShown }
        if key == \.commentColorHex { return store.appearance.commentColorShown }
        return store.appearance[keyPath: key]
    }

    /// 第一次在场景下改颜色时，先把场景的颜色整套接过来，没改的看上去不变
    func setColor(_ key: ColorKey, _ hex: String) {
        guard SceneHex.normalize(hex) != SceneHex.normalize(color(key)) else { return }
        let sceneColor = Self.sceneColors.contains { $0.0 == key }
        let adopted = sceneColor ? sceneOwnColors : []
        store.updateAppearance { a in
            Self.adopt(adopted, in: &a)
            if key == \.labelColorHex { a.setFollowsText(.label, false) }
            if key == \.commentColorHex { a.setFollowsText(.comment, false) }
            a[keyPath: key] = hex
        }
    }

    /// 正在用场景自己的配色时，它的整套颜色
    var sceneOwnColors: [(ColorKey, String)] {
        ownsColors && !store.appearance.sceneCustomColors ? Self.sceneColors.map { ($0.0, color($0.0)) } : []
    }

    nonisolated static func adopt(_ colors: [(ColorKey, String)], in a: inout AppearanceSettings) {
        guard !colors.isEmpty else { return }
        for (k, v) in colors { a[keyPath: k] = v }
        a.sceneCustomColors = true
        a.highlightLabelColorHex = nil; a.highlightCommentColorHex = nil; a.highlightMarkerColorHex = nil
        a.nodeStyles?[disabledPagerKey] = nil
        a.setFollowsText(.label, false); a.setFollowsText(.comment, false)
    }
    nonisolated static let disabledPagerKey = "disabledPagerColorHex"

    typealias OwnColorKey = WritableKeyPath<AppearanceSettings, String?>

    /// 可以不设的颜色。用场景自己的配色时它不起作用
    func ownColor(_ key: OwnColorKey) -> String? {
        ownsColors && !store.appearance.sceneCustomColors ? nil : store.appearance[keyPath: key]
    }

    func setOwnColor(_ key: OwnColorKey, _ hex: String, shown: String) {
        guard SceneHex.normalize(hex) != SceneHex.normalize(shown) else { return }
        let adopted = sceneOwnColors
        store.updateAppearance { a in
            Self.adopt(adopted, in: &a)
            a[keyPath: key] = hex
        }
    }

    func resetColors() { store.updateAppearance { $0.sceneCustomColors = false } }

    /// 套用配色预设。颜色跟随用户的场景留着，其他场景会取消
    func applyPreset(_ preset: AppearanceSettings) {
        let a = store.appearance, keep = followsUserColors
        var next = a
        BasicStyle(preset).apply(to: &next)
        if keep {
            (next.sceneTheme, next.sceneLight, next.sceneShadow, next.sceneSpeed) = (a.sceneTheme, a.sceneLight, a.sceneShadow, a.sceneSpeed)
        }
        store.updateAppearance { $0 = next }
        syncScene()
    }

    // MARK: 正在编辑的场景

    /// 当前场景的内容；没有选场景或文件读不出来时为 nil
    var scene: SceneDocument?
    /// 改过、还没写进文件的场景：编号到内容。随外观一起保存
    @ObservationIgnored var unsaved: [String: String] = [:]
    /// 这次打开后新建、另存出来的。撤销到那之前时一并删掉，不在资源库里留下没用过的场景
    @ObservationIgnored var created: Set<String> = []
    /// 不再要的场景：下次保存时删掉文件，在那之前撤销还能找回
    @ObservationIgnored var dropped: Set<String> = []

    var editable: Bool { sceneActive && canChange && scene != nil }
    /// 没有选场景，但可以从当前的候选框起一份
    var startable: Bool { canChange && sceneID.isEmpty }
    /// 当前是自己保存的场景，可以改名
    var isOwn: Bool { sceneActive && scene?.owner == .own }

    /// 给画布用的场景内容，让还没保存的改动立即显示。没有改过的只读场景为 nil
    var draft: Data? { scene.flatMap { $0.owner != .original ? $0.data : nil } }

    /// 让 scene 跟上当前选的场景。reload 时重读文件（没保存的改动优先）
    func syncScene(reload: Bool = false) {
        guard reload || scene?.id ?? "" != sceneID else { return }
        let before = scene
        scene = sceneID.isEmpty ? nil : read(sceneID)
        // 换成别的场景，或者撤销了增删之后，同一个序号就不是原来那个部件了
        if let part = selected.part, scene?.baseID != before?.baseID || scene?.parts.count != before?.parts.count || scene?.parts.contains(part) != true {
            select(.scene)
        }
        if scene?.baseID != before?.baseID { reach = [:] }
    }

    func read(_ id: String) -> SceneDocument? {
        if let text = unsaved[id] { return SceneDocument(id: id, text: text) }
        return SceneFiles.find(id + ".json", in: SceneFiles.directories(store.userDataDir))
            .flatMap { SceneFiles.read($0, limit: SceneFiles.maxThemeBytes) }
            .flatMap { SceneDocument(id: id, text: String(decoding: $0, as: UTF8.self)) }
    }

    // MARK: 保存

    /// 先写外观引用的场景文件，再写外观：反过来的话，候选窗会短暂找不到场景。由 SettingsStore 在保存外观前调用
    func flushScenes() throws {
        for (id, text) in unsaved {
            guard let doc = SceneDocument(id: id, text: text) else { continue }
            try doc.write(in: scenesDir)
            unsaved[id] = nil
        }
    }

    /// 外观写成功后，删掉放弃的场景
    func finishSave() {
        dropped.forEach(remove)
        dropped = []
    }

    func remove(_ id: String) {
        unsaved[id] = nil
        try? FileManager.default.removeItem(at: scenesDir.appendingPathComponent(id + ".json"))
    }

    // MARK: 选中

    private(set) var selected: CanvasTarget = .overall
    /// 候选词看的是平时还是选中，翻页箭头看的是能翻还是不能翻，边框看哪一种
    var itemActive = false
    var pagerDisabled = false
    var border = BorderKind.line
    /// 加上或调过、现在调到 0 的效果，仍列在属性栏里
    var keptEffects: Set<String> = []
    @ObservationIgnored private var jsonCache: (AppearanceSettings, SceneJSON)?
    /// 外观按键取值用
    var appearanceJSON: SceneJSON {
        let now = store.appearance
        if let c = jsonCache, c.0 == now { return c.1 }
        let json = AppearanceCore.json(now) ?? .object([])
        jsonCache = (now, json)
        return json
    }
    /// 位置、大小、倾斜和跟随，与重合的部件一起改。选中别的部件时恢复为打开
    var linked = true

    func select(_ target: CanvasTarget) {
        guard target != selected else { return }
        NumericField.commitPending()   // 输到一半的数字属于原来的元素
        let before = selected
        selected = target
        switch target {
        case .highlight, .highlightText: itemActive = true
        case .card, .text: itemActive = false
        case .frame: border = .image
        case .base:   // 先看正在用的
            let now = borderInUse
            border = now == .solid || before == .frame && hasBoard(.base) ? .solid : now == .none ? .none : .line
        default: break
        }
        addedLight = nil
        if target.part != nil { linked = true }
    }

    /// 选材质、加模型时顺带放的主灯：在哪个场景里，原来的环境光。说明一直显示到选中别的元素
    var addedLight: (scene: String, ambient: Double)?
    /// 最近一次顺带放的主灯和前后的环境光，换回不需要灯的材质时据此还原
    @ObservationIgnored var autoLight: (scene: String, light: String, before: Double, after: Double)?

    /// 大纲里展开着的部件分组，和按住 ⌘、⇧ 一起选中的部件
    var openPartGroups: Set<String> = []
    var markedParts: Set<ScenePartID> = []

    // MARK: 折叠的分组

    /// 属性栏里展开着的分组，按标题记
    private(set) var openGroups: Set<String> = []
    @ObservationIgnored var opensAll = false     // 布局自检用：所有折叠组都展开
    func setOpen(_ group: String, _ open: Bool) { if open { openGroups.insert(group) } else { openGroups.remove(group) } }

    // 收起时标题右边写的现状
    var outlineSummary: String { outline == nil ? Self.none : Self.summary(scene!.stroke(slot), value(.outlineWidth)) }
    var motionSummary: String { Self.listed([(pulseEnabled, String(localized: "呼吸")), (motionEnabled, String(localized: "摆动"))]) }
    var borderSummary: String {
        let a = store.appearance
        guard a.borderPerSide, a.borderSegmented != true else { return Self.summary(a.stroke(.panel), a.borderWidth) }
        return max(a.borderTop, a.borderRight, a.borderBottom, a.borderLeft) > 0 ? String(localized: "四边独立") : Self.none
    }
    var highlightBorderSummary: String { Self.summary(store.appearance.stroke(.highlight), store.appearance.highlightStrokeWidth) }
    private static func summary(_ p: StrokeParts, _ width: Double) -> String {
        !p.segmented ? points(width) : p.widest > 0 ? String(localized: "边角独立") : none
    }
    var shadowSummary: String {
        switch PanelShadowMode(rawValue: store.appearance.shadowMode) ?? .system {
        case .system: String(localized: "系统默认")
        case .custom: String(localized: "自定义")
        case .none: Self.none
        }
    }
    var highlightShadowSummary: String { store.appearance.highlightShadow ? String(localized: "已启用") : Self.none }

    private static let none = String(localized: "无")
    private static func points(_ v: Double) -> String { v > 0 ? "\(v.formatted(.number.precision(.fractionLength(0...2)))) pt" : none }
    private static func listed(_ items: [(on: Bool, name: String)]) -> String {
        let on = items.filter(\.on).map(\.name)
        return on.isEmpty ? none : on.joined(separator: "、")
    }

    // MARK: 撤销和重做

    /// 某一时刻的外观，连同自己改出来的场景的内容；用的是没改过的只读场景时 scene 为空。
    /// drafted：当时这个场景（或它的来源）有没有草稿
    struct Look: Equatable { var settings: AppearanceSettings; var scene: String; var drafted: Bool }
    private var currentLook: Look {
        Look(settings: store.appearance, scene: scene.flatMap { $0.owner != .original ? $0.text : nil } ?? "", drafted: draftExists(draftID(for: sceneID)))
    }

    private var undoStack: [Look] = []
    private var redoStack: [Look] = []
    /// 最近一次停手时的外观。连续改动（拖一次滑块）只算一步，撤销回到这里
    @ObservationIgnored var settled: Look
    @ObservationIgnored private var editing = false
    @ObservationIgnored private var settleItem: DispatchWorkItem?
    private static let maxHistory = 100

    var canUndo: Bool { (!undoStack.isEmpty || store.canUndoTheme) && canChange }
    var canRedo: Bool { !redoStack.isEmpty && canChange }

    /// 自己的改动都撤完了，再撤销就回到套用主题之前
    func undo() {
        settle()
        if undoStack.isEmpty, canChange, store.canUndoTheme { store.restorePreviousAppearance() } else { step(\.undoStack, \.redoStack) }
    }
    func redo() { step(\.redoStack, \.undoStack) }

    private func step(_ from: ReferenceWritableKeyPath<SceneStudio, [Look]>, _ to: ReferenceWritableKeyPath<SceneStudio, [Look]>) {
        guard canChange else { return }
        settle()
        guard let target = self[keyPath: from].popLast() else { return }
        let now = currentLook, nowID = now.settings.sceneTheme, nextID = target.settings.sceneTheme
        self[keyPath: to].append(now)
        // 退到新建、另存之前：那份场景没人用了，保存时删掉；重做时再写回来
        if created.contains(nowID), nextID != nowID, !undoStack.contains(where: { $0.settings.sceneTheme == nowID }) {
            dropped.insert(nowID)
            unsaved[nowID] = nil
        }
        if !target.drafted { drop(draftID(for: nextID)) }
        if !target.scene.isEmpty {
            dropped.remove(nextID)
            unsaved[nextID] = target.scene
        }
        store.restoreAppearance(target.settings)
        sceneFailed = false
        syncScene(reload: true)
        rebuildThemes()
        settled = currentLook
    }

    /// 用户改了外观：一连串改动的第一下记下改之前的样子
    func noteEdit() {
        settleItem?.cancel()
        let item = DispatchWorkItem { [weak self] in self?.settle() }
        settleItem = item
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: item)
        guard !editing else { return }
        editing = true
        undoStack.append(settled)
        if undoStack.count > Self.maxHistory { undoStack.removeFirst() }
        redoStack = []
    }

    /// 停手了，这一步到此为止。改来改去又回到原样的不算一步
    func settle() {
        settleItem?.cancel()
        guard editing else { return }
        editing = false
        let now = currentLook
        if now == settled { undoStack.removeLast() }
        settled = now
    }

    /// 外观被整个换掉或换了图片之后调用：重新读取外观、导入或恢复外观包、应用画廊外观。
    /// 这些操作会删掉旧图片，退回去会引用不存在的文件，所以清空历史
    func appearanceReplaced() {
        syncScene(reload: true)
        rebuildThemes()
        resetHistory()
    }

    func resetHistory() {
        settleItem?.cancel()
        editing = false
        undoStack = []
        redoStack = []
        settled = currentLook
    }

    // MARK: 部件

    var part: ScenePartID? { selected.part.flatMap { scene?.parts.contains($0) == true ? $0 : nil } }
    func partColor(_ p: ScenePartID) -> String { SceneHex.opaque(scene?.string(p, "color", "#FFFFFF") ?? "") ?? "#FFFFFF" }
    func isSparse(_ p: ScenePartID) -> Bool { scene?.isSparse(p) == true }
    var linkedParts: [ScenePartID] { part.flatMap { scene?.linked($0) } ?? [] }
    var linkSummary: String {
        String(localized: "同步调整位置、大小和旋转：") + linkedParts.compactMap { scene?.name(of: $0) }.joined(separator: "、")
    }

    func editParts(_ p: ScenePartID, shared: Bool = true, _ change: (inout SceneDocument, ScenePartID) -> Void) {
        edit { s in
            for q in [p] + (shared && linked ? s.linked(p) : []) { change(&s, q) }
        }
    }

    /// 拖动部件，参数见 SceneDocument.move
    func movePart(_ p: ScenePartID, to at: CGPoint, in size: CGSize, snap: Double = 3) {
        edit { movePart(p, in: &$0, to: at, size, snap: snap) }
    }
    /// 同上，只改 s，不动正在编辑的场景
    func movePart(_ p: ScenePartID, in s: inout SceneDocument, to at: CGPoint, _ size: CGSize, snap: Double) {
        s.move([p] + (linked ? s.linked(p) : []), x: at.x, y: at.y, w: size.width, h: size.height, snap: snap)
    }

    /// 部件上能调的数值，都按界面上的单位读写
    enum PartField: CaseIterable {
        case depth, strength, height, lightWidth, lightHeight, size, tilt, yaw, roll, turn, scaleX, scaleY, diameter, line, arc, opacity, front, back
        case ringCount, ringTicks, ringGlow, ringStart
        case shadow, bloom, ringDepth, gem, react, partLightStrength, partLightHeight, partLightPulseAmount, partLightPulsePeriod, partLightPulsePhase
        case pulseAmount, pulsePeriod, pulsePhase, motionX, motionY, motionPeriod, motionPhaseX, motionPhaseY, motionZ, motionPhaseZ
    }

    func value(_ f: PartField) -> Double {
        guard let p = part, let s = scene else { return 0 }
        let model = p.kind == .model, light = p.kind == .light
        switch f {
        case .depth: return s.depth(p).rounded()
        case .strength: return (s.number(p, "intensity", 1) * 100).rounded()
        case .height: return s.number(p, "position", 60, index: 2).rounded()
        case .lightWidth: return light ? s.number(p, "size", 0, index: 0).rounded() : 0
        case .lightHeight: return light ? s.number(p, "size", 0, index: 1).rounded() : 0
        case .size: return model ? s.number(p, "size", 24).rounded() : 24
        case .tilt: return (model ? s.number(p, "rotation", 0, index: 0) : s.number(p, "tilt", 0)).rounded()
        case .yaw: return s.number(p, "rotation", 0, index: 1).rounded()
        case .roll: return s.number(p, "rotation", 0, index: 2).rounded()
        case .turn: return (model ? s.number(p, "spin", 0, index: 1) : s.number(p, "speed", 0)).rounded()
        case .scaleX: return light || model ? 100 : (s.number(p, "size", 1, index: 0) * 100).rounded()
        case .scaleY: return light || model ? 100 : (s.number(p, "size", 1, index: 1) * 100).rounded()
        case .diameter: return s.number(p, "diameter", 60).rounded()
        case .line: return s.number(p, "width", 1)
        case .arc: return s.number(p, "arc", 360).rounded()
        case .opacity: return (s.number(p, "opacity", 1) * 100).rounded()
        case .front: return (s.number(p, "opacity", 1, index: 1) * 100).rounded()
        case .back: return (s.number(p, "opacity", 1, index: 0) * 100).rounded()
        case .ringCount: return s.number(p, "count", 1).rounded()
        case .ringTicks: return s.number(p, "ticks", 0)
        case .ringGlow: return s.number(p, "glow", 0)
        case .ringStart: return s.number(p, "start", 0).rounded()
        case .shadow: return (s.number(p, "shadow", 0) * 100).rounded()
        case .bloom: return (s.number(p, "bloom", 0) * 100).rounded()
        case .ringDepth: return (s.number(p, "depth", 0) * 100).rounded()
        case .gem: return (s.number(p, "gem", 0) * 100).rounded()
        case .react: return model ? s.number(p, "react", 0).rounded() : 0
        case .partLightStrength: return (s.partLightNumber(p, "intensity", 1) * 100).rounded()
        case .partLightHeight: return s.partLightNumber(p, "height", 14).rounded()
        case .partLightPulseAmount: return (s.partLightPulseNumber(p, "amount", 0.35) * 100).rounded()
        case .partLightPulsePeriod: return (s.partLightPulseNumber(p, "period", 3.0) * 10).rounded() / 10
        case .partLightPulsePhase: return s.partLightPulseNumber(p, "phase", 0).rounded()
        case .pulseAmount: return (s.pulseNumber(p, "amount", 0.35) * 100).rounded()
        case .pulsePeriod: return (s.pulseNumber(p, "period", 3.0) * 10).rounded() / 10
        case .pulsePhase: return s.pulseNumber(p, "phase", 0).rounded()
        case .motionX: return (s.motionAmplitude(p, index: 0) * (light ? 1000 : 10)).rounded() / 10
        case .motionY: return (s.motionAmplitude(p, index: 1) * (light ? 1000 : 10)).rounded() / 10
        case .motionPhaseX: return s.motionPhase(p, index: 0).rounded()
        case .motionPhaseY: return s.motionPhase(p, index: 1).rounded()
        case .motionZ: return light ? 0 : s.motionDepth(p, "z").rounded()
        case .motionPhaseZ: return light ? 0 : s.motionDepth(p, "phase_z").rounded()
        case .motionPeriod: return (s.motionPeriod(p) * 10).rounded() / 10
        }
    }

    /// 控件回传同样的值时什么也不做，免得只是看一眼就另存了一份
    func set(_ f: PartField, _ v: Double) {
        guard let p = part, v.isFinite, v != value(f) else { return }
        let model = p.kind == .model, light = p.kind == .light, ratio = (v * 100).rounded() / 10000
        switch f {
        case .depth where light: break
        case .depth:   // 一起联动的部件挪同样的距离，相互的前后不变
            let by = v - (scene?.depth(p) ?? 0)
            editParts(p) { $0.setDepth($1, $0.depth($1) + by) }
        case .strength: editParts(p, shared: false) { $0.set($1, "intensity", ratio) }
        case .height: editParts(p, shared: false) { $0.set($1, "position", index: 2, v, defaults: [0.5, 0, 60]) }
        case .lightWidth: if light { editParts(p, shared: false) { $0.set($1, "size", index: 0, v, defaults: [0, 0]) } }
        case .lightHeight: if light { editParts(p, shared: false) { $0.set($1, "size", index: 1, v, defaults: [0, 0]) } }
        case .size: if model { editParts(p, shared: false) { $0.set($1, "size", v) } }
        case .tilt where model: editParts(p, shared: false) { $0.set($1, "rotation", index: 0, v, defaults: [0, 0, 0]) }
        case .tilt: editParts(p) { $0.set($1, "tilt", v) }
        case .yaw: editParts(p, shared: false) { $0.set($1, "rotation", index: 1, v, defaults: [0, 0, 0]) }
        case .roll: editParts(p, shared: false) { $0.set($1, "rotation", index: 2, v, defaults: [0, 0, 0]) }
        case .turn: setSpeed(.part(p), v)
        case .scaleX: if !light, !model { editParts(p) { $0.set($1, "size", index: 0, ratio, defaults: [1, 1]) } }
        case .scaleY: if !light, !model { editParts(p) { $0.set($1, "size", index: 1, ratio, defaults: [1, 1]) } }
        case .diameter: if fixedSize { editParts(p, shared: false) { $0.set($1, "diameter", v) } }
        case .line: editParts(p, shared: false) { $0.set($1, "width", v) }
        case .arc: editParts(p, shared: false) { $0.set($1, "arc", v) }
        case .opacity: editParts(p, shared: false) { $0.set($1, "opacity", ratio) }
        case .front: editParts(p, shared: false) { $0.set($1, "opacity", index: 1, ratio, defaults: [1, 1]) }
        case .back: editParts(p, shared: false) { $0.set($1, "opacity", index: 0, ratio, defaults: [1, 1]) }
        case .ringCount: editParts(p, shared: false) { $0.set($1, "count", max(1, v.rounded())) }
        case .ringTicks: editParts(p, shared: false) { v > 0 ? $0.set($1, "ticks", v) : $0.remove($1, "ticks") }
        case .ringGlow: editParts(p, shared: false) { v > 0 ? $0.set($1, "glow", v) : $0.remove($1, "glow") }
        case .ringStart: editParts(p, shared: false) { $0.set($1, "start", v) }
        case .shadow: if model || light || p.kind == .ring { editParts(p, shared: false) { v > 0 ? $0.set($1, "shadow", ratio.clamped(to: 0...1)) : $0.remove($1, "shadow") } }
        case .bloom: if model || p.kind == .ring || p.kind == .sprite || p.kind == .particles { editParts(p, shared: false) { v > 0 ? $0.set($1, "bloom", ratio.clamped(to: 0...8)) : $0.remove($1, "bloom") } }
        case .ringDepth: if p.kind == .ring { editParts(p, shared: false) { v > 0 ? $0.set($1, "depth", ratio.clamped(to: 0...1)) : $0.remove($1, "depth") } }
        case .gem: if model { editParts(p, shared: false) { v > 0 ? $0.set($1, "gem", ratio.clamped(to: 0...1)) : $0.remove($1, "gem") } }
        case .react: if model { editParts(p, shared: false) { v != 0 ? $0.set($1, "react", v.clamped(to: -360...360)) : $0.remove($1, "react") } }
        case .partLightStrength: if partLightEnabled { editParts(p, shared: false) { $0.setPartLight($1, "intensity", ratio.clamped(to: 0...20)) } }
        case .partLightHeight: if partLightEnabled { editParts(p, shared: false) { $0.setPartLight($1, "height", v.clamped(to: 1...200)) } }
        case .partLightPulseAmount: if partLightPulseEnabled { editParts(p, shared: false) { $0.setPartLightPulse($1, "amount", ratio.clamped(to: 0...1)) } }
        case .partLightPulsePeriod: if partLightPulseEnabled { editParts(p, shared: false) { $0.setPartLightPulse($1, "period", v.clamped(to: 0.5...600)) } }
        case .partLightPulsePhase: if partLightPulseEnabled { editParts(p, shared: false) { $0.setPartLightPulse($1, "phase", v) } }
        case .pulseAmount: editParts(p, shared: false) { $0.setPulse($1, "amount", ratio.clamped(to: 0...1)) }
        case .pulsePeriod: editParts(p, shared: false) { $0.setPulse($1, "period", v.clamped(to: 0.5...600)) }
        case .motionX: editParts(p, shared: false) { $0.setMotionAmplitude($1, index: 0, light ? ratio : v) }
        case .motionY: editParts(p, shared: false) { $0.setMotionAmplitude($1, index: 1, light ? ratio : v) }
        case .motionPeriod: editParts(p, shared: false) { $0.setMotionPeriod($1, v) }
        case .pulsePhase: if pulseEnabled { editParts(p, shared: false) { $0.setPulse($1, "phase", v) } }
        case .motionPhaseX: editParts(p, shared: false) { $0.setMotionPhase($1, index: 0, v) }
        case .motionPhaseY: editParts(p, shared: false) { $0.setMotionPhase($1, index: 1, v) }
        case .motionZ: if !light { editParts(p, shared: false) { $0.setMotionDepth($1, "z", v) } }
        case .motionPhaseZ: if !light { editParts(p, shared: false) { $0.setMotionDepth($1, "phase_z", v) } }
        }
    }

    func centerPart(axis: Int) {
        guard let p = part else { return }
        editParts(p) { $0.centerPart($1, axis: axis) }
    }

    var pulseEnabled: Bool {
        get { part.map { scene?.hasPulse($0) == true } ?? false }
        set { if let p = part, newValue != pulseEnabled { edit { $0.setPulseEnabled(p, newValue) } } }
    }

    var motionEnabled: Bool {
        get { part.map { scene?.hasMotion($0) == true } ?? false }
        set { if let p = part, newValue != motionEnabled { edit { $0.setMotionEnabled(p, newValue) } } }
    }

    // MARK: 场景全局（排版模板、环境光、泛光）

    var layoutTemplate: String {
        get { scene?.layoutTemplate ?? "" }
        set {
            guard editable, newValue != layoutTemplate else { return }
            edit {
                $0.layoutTemplate = newValue
                if newValue == Self.cardGrid { $0.setSlot(.item, on: true) }   // 没有卡片时这个排版看不出来
            }
        }
    }
    static let cardGrid = "card_grid"

    var ambientColor: String { scene?.ambientColor ?? "#FFFFFF" }
    func setAmbientColor(_ hex: String) {
        guard editable, let c = SceneHex.opaque(hex), c != ambientColor else { return }
        edit { $0.ambientColor = c }
    }

    var ambientIntensity: Double {
        get { ((scene?.ambientIntensity ?? 0) * 100).rounded() }
        set {
            let v = (newValue.clamped(to: 0...200) * 100).rounded() / 10000
            if editable, newValue != ambientIntensity { edit { $0.ambientIntensity = v } }
        }
    }

    var glare: Double {
        get { ((scene?.glare ?? 0) * 100).rounded() }
        set {
            let v = (newValue.clamped(to: 0...100) * 100).rounded() / 10000
            if editable, newValue != glare { edit { $0.glare = v } }
        }
    }

    // MARK: 推理标识的颜色

    /// 没有单独设时同注释
    var markerColor: String {
        let comment = SceneHex.opaque(color(\.commentColorHex)) ?? "#999999"
        return markerFollowsComment ? comment : scene?.textColor("marker") ?? comment
    }

    /// 改过场景的注释颜色后，推理标识跟着注释走（与 CandidateStyle 相同）
    private var markerFollowsComment: Bool {
        guard recolored, let own = scene?.textColor("comment") else { return false }
        return own != SceneHex.normalize(color(\.commentColorHex))
    }

    func setMarkerColor(_ hex: String) {
        guard editable, let c = SceneHex.opaque(hex), c != markerColor else { return }
        let comment = SceneHex.normalize(color(\.commentColorHex))
        let pin = markerFollowsComment ? comment.flatMap { $0.count == 7 ? $0 : nil } : nil
        edit {
            $0.setTextColor("marker", c)
            if let pin { $0.setTextColor("comment", pin) }   // 场景的注释颜色和现在的一致，标识才用得上自己的颜色
        }
    }

    /// 光晕是固定大小，不随候选框变
    var fixedSize: Bool {
        get { part.map { $0.kind == .halo && scene?.has($0, "diameter") == true } ?? false }
        set {
            guard let p = part, p.kind == .halo, newValue != fixedSize else { return }
            edit { if newValue { $0.set(p, "diameter", 60) } else { $0.remove(p, "diameter") } }
        }
    }
    /// 画成刻度的光环没有弧长
    var hasArc: Bool { part.map { $0.kind == .ring && scene?.number($0, "ticks", 0) == 0 } ?? false }

    var partName: String {
        get { part.flatMap { scene?.name(of: $0) } ?? "" }
        set {
            let name = String(newValue.trimmingCharacters(in: .whitespacesAndNewlines).prefix(40))
            guard let p = part, name != partName else { return }
            edit { if name.isEmpty { $0.remove(p, "name") } else { $0.set(p, "name", name) } }
        }
    }

    func setPartColor(_ hex: String) {
        guard let p = part, let c = SceneHex.opaque(hex), c != partColor(p) else { return }
        edit { $0.set(p, "color", c) }
    }

    func isShown(_ p: ScenePartID) -> Bool { scene?.isHidden(p) != true }
    func setShown(_ p: ScenePartID, _ shown: Bool) {
        guard shown != isShown(p) else { return }
        edit { $0.set(p, "hidden", flag: !shown) }
    }

    /// 光环沿转动方向的后面逐渐变淡，像流星
    var trail: Bool {
        get { part.map { scene?.flag($0, "trail") == true } ?? false }
        set { if let p = part, newValue != trail { edit { $0.set(p, "trail", flag: newValue) } } }
    }
    /// 跟随选中的候选，而不是整个候选框
    var followsSelected: Bool {
        get { part.map { scene?.string($0, "anchor", "panel") == "selected" } ?? false }
        set { if let p = part, newValue != followsSelected { editParts(p) { $0.set($1, "anchor", newValue ? "selected" : "panel") } } }
    }

    // MARK: 增删

    /// 新增一个灯光、光环或光晕，放在看得见的默认位置并选中它
    func addPart(_ kind: ScenePartKind) {
        var ambient: Double?
        add(kind) { s in
            // 空白场景的第一盏灯：连环境光一起配好，否则浅色底板上看不出变化
            if kind == .light, s.followsUserColors, let first = Self.lightUp(&s, &ambient) { return first }
            return s.add(kind)
        }
        noteLight(ambient)
    }

    func addParticles(_ preset: ParticlePreset) { add(.particles) { $0.addParticles(preset, name: preset.title) } }

    /// 新增一个模型。file 是场景目录或应用包里的 .glb 文件名
    func addModel(file: String, name: String, look: SceneModels.Glass = .init()) {
        var ambient: Double?
        add(.model) { s in
            _ = Self.lightUp(&s, &ambient)
            return s.addModel(file: file, name: name, look: look)
        }
        noteLight(ambient)
    }

    /// 导入一个 .glb 并放进场景。check 由引擎检查内容，返回 nil 表示可用，否则是原因
    func importModel(_ url: URL, check: @escaping @Sendable (Data) -> String? = SceneModels.check) async {
        guard canAdd(.model) else { return }
        let dir = scenesDir
        store.skinBusy = true
        let result = await Task.detached(priority: .userInitiated) { () -> Result<String, ImportFailure> in
            var url = url
            url.removeAllCachedResourceValues()   // 同一个文件改过再导入时，不能用上次记下的大小
            guard let size = try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize, size <= SceneFiles.maxModelBytes else {
                return .failure(ImportFailure(reason: String(localized: "文件大小超出 8 MB 限制。")))
            }
            do {
                let data = try Data(contentsOf: url)
                if let why = check(data) { return .failure(ImportFailure(reason: SceneModels.explain(why))) }
                return .success(try SceneModels.save(data, in: dir))
            } catch {
                return .failure(ImportFailure(reason: error.localizedDescription))
            }
        }.value
        store.skinBusy = false
        switch result {
        case .success(let file):
            addModel(file: file, name: String(url.deletingPathExtension().lastPathComponent.trimmingCharacters(in: .whitespaces).prefix(40)),
                     look: SceneModels.glass(file: file, userDataDir: store.userDataDir))
        case .failure(let e):
            store.notice(String(localized: "模型导入失败：\(e.reason)"), .error)
        }
    }

    private struct ImportFailure: Error { let reason: String }

    func duplicatePart() {
        guard let p = part else { return }
        add(p.kind) { $0.duplicatePart(p) }
    }

    func deletePart() {
        guard let p = part, editable else { return }
        select(.scene)   // 后面的部件序号会前移，先放开选择
        keptEffects = []
        edit { $0.delete(p) }
    }

    private func add(_ kind: ScenePartKind, _ make: (inout SceneDocument) -> ScenePartID?) {
        guard canAdd(kind) else { return }
        var added: ScenePartID?
        edit { added = make(&$0) }
        if let added { select(.part(added)) }
    }

    private func canAdd(_ kind: ScenePartKind) -> Bool {
        if startable { return true }   // 从当前的候选框起一份空白场景
        guard editable, let scene else {
            if canChange { store.notice(String(localized: "无法打开当前场景。请在主题库中切换主题后再添加部件。"), .error) }
            return false
        }
        if scene.parts.filter({ $0.kind == kind }).count < kind.limit { return true }
        store.notice(String(localized: "\(kind.title)数量已达上限（\(kind.limit) 个，含隐藏项）。请删除一个后再添加。"), .error)
        return false
    }

    // MARK: 材质

    struct MaterialPreset: Equatable {
        var name: String
        var roughness, thickness, grain: Double
        var metal = 0.0, glow = 0.0
        var opacity = 1.0   // 小于 1 的才改不透明度
    }
    static let materials = [
        MaterialPreset(name: String(localized: "哑光"), roughness: 1, thickness: 0, grain: 0),
        MaterialPreset(name: String(localized: "磨砂玻璃"), roughness: 0.42, thickness: 5, grain: 0.35),
        MaterialPreset(name: String(localized: "玻璃"), roughness: 0.12, thickness: 6, grain: 0, opacity: 0.7),
        MaterialPreset(name: String(localized: "纸"), roughness: 0.95, thickness: 1.5, grain: 0.8),
        MaterialPreset(name: String(localized: "金属"), roughness: 0.25, thickness: 4, grain: 0.1, metal: 1),
        MaterialPreset(name: String(localized: "自发光"), roughness: 0.35, thickness: 9, grain: 0, glow: 1.1),
    ]

    private static let panelSlots: [SceneSlot] = [.panel, .item, .header, .base, .pager]
    /// 选中“底板”时在改哪一块；当前场景没有这一块时用第一块有的
    private var panelSlot = SceneSlot.panel

    /// 候选卡片主题的底板不止一块，要先选改哪一块
    var panelSlotsHere: [SceneSlot] { sceneActive ? Self.panelSlots.filter { scene?.hasSlot($0) == true } : [] }

    /// 归在“背景”下面改的几块。候选卡片和底座在图层列表里各有一行
    var backSlots: [SceneSlot] { panelSlotsHere.filter { $0 == .panel || $0 == .header } }

    static func title(_ s: SceneSlot) -> String {
        switch s {
        case .panel: String(localized: "整体背景")
        case .item: String(localized: "候选卡片")
        case .header: String(localized: "拼音串背景")
        case .base: String(localized: "边框")
        case .pager: String(localized: "翻页底板")
        case .selected: String(localized: "选中项")
        }
    }

    var slot: SceneSlot {
        get {
            if selected == .highlight { return .selected }
            if selected == .card { return .item }
            if selected == .base { return borderShown == .solid ? .base : .panel }
            if selected == .pagerPlate { return .pager }
            return backSlots.contains(panelSlot) ? panelSlot : backSlots.first ?? .panel
        }
        set {
            guard panelSlotsHere.contains(newValue) else { return }
            if newValue == .panel || newValue == .header { panelSlot = newValue }
            if newValue == .base { border = .solid }
            select(newValue == .item ? .card : newValue == .base ? .base : newValue == .pager ? .pagerPlate : .panel)
        }
    }

    /// 可以增删底板
    var boardsEditable: Bool { [.panel, .card, .base, .pagerPlate].contains(selected) && editable }

    /// 每个候选一张卡片，只在“独立卡片”排版里有，打开时一并换过去
    func hasBoard(_ s: SceneSlot) -> Bool { scene?.hasSlot(s) == true && (s != .item || layoutTemplate == Self.cardGrid) }
    func setBoard(_ s: SceneSlot, _ on: Bool) {
        guard boardsEditable, on != hasBoard(s) else { return }
        if on, s == .panel || s == .header { panelSlot = s }
        // 有没有背景，决定候选底板用自己的颜色还是背景颜色。开关背景时候选底板看上去不变
        let shown = SceneHex.opaque(color(\.panelBackgroundHex)), follows = followsUserColors
        if s == .panel, !on, follows, scene?.hasSlot(.item) == true, let own = scene?.mainColor(.item) { setColor(\.panelBackgroundHex, own) }
        edit {
            if s == .panel, on, follows, let shown { for t in [SceneSlot.item, .header] where $0.hasSlot(t) { $0.setMainColor(t, shown) } }
            $0.setSlot(s, on: on)
            if on, s == .item { $0.layoutTemplate = Self.cardGrid }
        }
    }

    var onSurface: Bool { [.panel, .card, .base, .pagerPlate, .highlight].contains(selected) }
    /// 当前场景里有这个部位，材质的各项可以细调
    var hasMaterial: Bool { onSurface && sceneActive && scene?.hasSlot(slot) == true }
    /// 可以换材质：场景里有这个部位，或者还没有场景、可以现起一份
    var materialShown: Bool { hasMaterial || (onSurface && sceneID.isEmpty) }
    var materialEditable: Bool { editable || startable }
}
