import AppKit

/// 方寸绘境的编辑状态：选中的元素、正在编辑的场景、撤销和重做。规则与 Windows 的 AppearanceViewModel 相同。
/// 内置场景和别人的场景第一次改动时自动另存一份自己的，之后都改这一份
@MainActor
@Observable
final class SceneStudio {
    @ObservationIgnored unowned let store: SettingsStore

    init(store: SettingsStore) {
        self.store = store
        settled = Look(settings: store.appearance, scene: "")
        themes = SceneThemeInfo.list(userDataDir: store.userDataDir)
        syncScene(reload: true)
        settled = currentLook
        SceneModels.prune(in: scenesDir, unsaved: [])
    }

    private var scenesDir: URL { SceneFiles.directory(in: store.userDataDir) }
    private var sceneID: String { store.appearance.sceneTheme }
    var canChange: Bool { !store.skinBusy && !store.themeBusy }

    // 动画页用，见 SceneStudio+Motion
    @ObservationIgnored var savedSpeed = 100.0
    /// 场景文件里的转速没有上限。滑块范围要先容得下现在的值，拖慢之后也不缩回去，免得滑块在手里跳
    @ObservationIgnored var reach: [MotionTrack.Source: ClosedRange<Double>] = [:]

    // MARK: 可用的场景

    /// 磁盘上的场景加上还没写进文件的
    private(set) var themes: [SceneThemeInfo] = []

    private func rebuildThemes() {
        var list = SceneThemeInfo.list(userDataDir: store.userDataDir).filter { !dropped.contains($0.id) && unsaved[$0.id] == nil }
        list += unsaved.map { SceneThemeInfo(id: $0.key, text: $0.value) }
        // 当前主题的文件不在了也保留一项，免得悄悄改掉用户的选择
        if !sceneID.isEmpty, !list.contains(where: { $0.id == sceneID }) { list.append(SceneThemeInfo(id: sceneID, name: sceneID)) }
        list = SceneThemeInfo.sorted(list)
        if list != themes { themes = list }
    }

    var sceneTitle: String {
        sceneID.isEmpty ? String(localized: "无") : scene?.name ?? themes.first { $0.id == sceneID }?.name ?? sceneID
    }

    /// 选了场景但文件缺失或内容有误，候选框按普通样式显示。由画布的结果得知
    var sceneFailed = false

    /// 正按场景显示。此时描边和阴影由场景决定，对应的设置不显示
    var sceneActive: Bool { !sceneID.isEmpty && !sceneFailed }

    /// 当前场景的颜色等信息，含还没保存的改动
    private var info: SceneThemeInfo? {
        guard let scene else { return themes.first { $0.id == sceneID } }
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
    private static let sceneColors: [(ColorKey, KeyPath<SceneThemeInfo.Colors, String?>)] = [
        (\.panelBackgroundHex, \.panel), (\.highlightBackgroundHex, \.selected), (\.textColorHex, \.text),
        (\.highlightTextColorHex, \.selectedText), (\.labelColorHex, \.label), (\.commentColorHex, \.comment),
        (\.pagerColorHex, \.label),   // 场景没有单独的箭头颜色
    ]

    /// 实际显示的颜色：场景自己的颜色优先，场景没有指定的用外观里的
    func color(_ key: ColorKey) -> String {
        if ownsColors, !store.appearance.sceneCustomColors, let k = Self.sceneColors.first(where: { $0.0 == key })?.1,
           let hex = info?.colors[keyPath: k] { return hex }
        return store.appearance[keyPath: key]
    }

    /// 第一次在场景下改颜色时，先把场景的颜色整套接过来，没改的看上去不变
    func setColor(_ key: ColorKey, _ hex: String) {
        guard SceneHex.normalize(hex) != SceneHex.normalize(color(key)) else { return }
        let sceneColor = Self.sceneColors.contains { $0.0 == key }
        let adopted = sceneColor && ownsColors && !store.appearance.sceneCustomColors ? Self.sceneColors.map { ($0.0, color($0.0)) } : []
        store.updateAppearance { a in
            for (k, v) in adopted { a[keyPath: k] = v }
            if !adopted.isEmpty { a.sceneCustomColors = true }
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
    private(set) var scene: SceneDocument?
    /// 改过、还没写进文件的场景：编号到内容。随外观一起保存
    @ObservationIgnored private var unsaved: [String: String] = [:]
    /// 这次打开后另存出来的。撤销到另存之前时一并删掉，不在资源库里留下没用过的场景
    @ObservationIgnored private var created: Set<String> = []
    @ObservationIgnored private var dropped: Set<String> = []

    var editable: Bool { sceneActive && canChange && scene != nil }
    /// 没有选场景，但可以从当前的候选框起一份
    var startable: Bool { canChange && sceneID.isEmpty }
    var isOwn: Bool { sceneActive && scene?.isOwn == true }

    /// 给画布用的场景内容，让还没保存的改动立即显示。不是自己的场景时为 nil
    var draft: Data? { scene.flatMap { $0.isOwn ? $0.data : nil } }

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

    private func read(_ id: String) -> SceneDocument? {
        if let text = unsaved[id] { return SceneDocument(id: id, text: text) }
        return SceneFiles.find(id + ".json", in: SceneFiles.directories(store.userDataDir))
            .flatMap { SceneFiles.read($0, limit: SceneFiles.maxThemeBytes) }
            .flatMap { SceneDocument(id: id, text: String(decoding: $0, as: UTF8.self)) }
    }

    /// 改当前场景。不是自己的先另存一份并换上；配色等其他设置不变
    func edit(_ change: (inout SceneDocument) -> Void) {
        if startable { return start(change) }
        guard editable, var doc = scene else { return }
        guard doc.isOwn else { return adopt(doc.fork(taken: themes.map(\.name)), change) }
        change(&doc)
        guard doc.root != scene?.root else { return }
        doc.seal()
        scene = doc
        unsaved[doc.id] = doc.text
        noteEdit()
        store.scheduleAppearanceSave()
    }

    /// 换上一份刚另存出来的场景
    private func adopt(_ own: SceneDocument, resetColors: Bool = false, _ change: (inout SceneDocument) -> Void) {
        var doc = own
        change(&doc)
        doc.seal()
        created.insert(doc.id)
        unsaved[doc.id] = doc.text
        scene = doc
        sceneFailed = false
        store.updateAppearance {
            $0.sceneTheme = doc.id
            if resetColors { $0.sceneCustomColors = false }
        }
        rebuildThemes()
    }

    /// 新建一份空白场景：只有原版候选框，颜色跟随当前配色，样子和普通样式一样
    func newScene() {
        guard canChange else { return }
        start { _ in }
        select(.scene)
    }

    private func start(_ change: (inout SceneDocument) -> Void) {
        let a = store.appearance, b = a.borderInsets
        let look = BlankLook(border: max(b.top, b.right, b.bottom, b.left), borderColor: a.borderColorHex,
                             shadow: a.shadowMode != PanelShadowMode.none.rawValue, highlightShadow: a.highlightShadow)
        adopt(SceneDocument.blank(look, taken: themes.map(\.name)), resetColors: true, change)
        if a.decorationsEnabled, !a.backgroundImage.isEmpty {
            store.notice(String(localized: "已新建场景。背景图片在场景里不显示，撤销即可回到原来的样子"), .success)
        }
    }

    var sceneName: String { scene?.name ?? "" }
    func renameScene(_ raw: String) {
        let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard isOwn, (1...40).contains(name.count), name != sceneName else { return }
        edit { $0.name = name }
        rebuildThemes()
    }

    /// 删掉当前这份自己的场景，换回它原来的场景
    func deleteScene() {
        guard isOwn, editable, let doc = scene else { return }
        let back = themes.contains { $0.id == doc.baseID } ? doc.baseID : ""
        store.updateAppearance { $0.sceneTheme = back }
        unsaved[doc.id] = nil
        guard store.saveAppearanceImmediately() else { return }
        remove(doc.id)
        syncScene()
        resetHistory()   // 撤销记录里还引用着删掉的场景
        SceneModels.prune(in: scenesDir, unsaved: Array(unsaved.values))
        rebuildThemes()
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

    /// 外观写成功后，删掉撤销时放弃的场景
    func finishSave() {
        dropped.forEach(remove)
        dropped = []
    }

    private func remove(_ id: String) {
        unsaved[id] = nil
        try? FileManager.default.removeItem(at: scenesDir.appendingPathComponent(id + ".json"))
    }

    // MARK: 选中

    private(set) var selected: CanvasTarget = .overall
    /// 位置、大小、倾斜和跟随，与重合的部件一起改。选中别的部件时恢复为打开
    var linked = true
    /// 场景的部件列在结构里；收起时只剩“场景”一行
    var sceneExpanded = true { didSet { if !sceneExpanded, selected.part != nil { select(.scene) } } }

    func select(_ target: CanvasTarget) {
        guard target != selected else { return }
        selected = target
        if target.part != nil {
            linked = true
            if !sceneExpanded { sceneExpanded = true }   // 在画布上点到收起来的部件，把它露出来
        }
    }

    // MARK: 折叠的分组

    /// 属性栏里展开着的分组，按标题记
    private(set) var openGroups: Set<String> = []
    func setOpen(_ group: String, _ open: Bool) { if open { openGroups.insert(group) } else { openGroups.remove(group) } }

    // 收起时标题右边写的现状
    var boardsSummary: String { Self.listed(Self.panelSlots.map { (hasBoard($0), Self.title($0)) }) }
    var textureSummary: String { Self.listed([(gradientEnabled, String(localized: "渐变")), (hasDots, String(localized: "点阵"))]) }
    var outlineSummary: String { Self.points(value(.outlineWidth)) }
    var motionSummary: String { Self.listed([(pulseEnabled, String(localized: "呼吸")), (motionEnabled, String(localized: "摆动"))]) }
    var borderSummary: String {
        let a = store.appearance
        guard a.borderPerSide else { return Self.points(a.borderWidth) }
        return max(a.borderTop, a.borderRight, a.borderBottom, a.borderLeft) > 0 ? String(localized: "四边不同") : Self.none
    }
    var shadowSummary: String {
        switch PanelShadowMode(rawValue: store.appearance.shadowMode) ?? .system {
        case .system: String(localized: "系统默认")
        case .custom: String(localized: "自定义")
        case .none: Self.none
        }
    }
    var highlightShadowSummary: String { store.appearance.highlightShadow ? String(localized: "有") : Self.none }

    private static let none = String(localized: "无")
    private static func points(_ v: Double) -> String { v > 0 ? "\(v.formatted(.number.precision(.fractionLength(0...2)))) pt" : none }
    private static func listed(_ items: [(on: Bool, name: String)]) -> String {
        let on = items.filter(\.on).map(\.name)
        return on.isEmpty ? none : on.joined(separator: "、")
    }

    // MARK: 撤销和重做

    /// 某一时刻的外观，连同自己改出来的场景的内容；用的不是自己的场景时 scene 为空
    private struct Look: Equatable { var settings: AppearanceSettings; var scene: String }
    private var currentLook: Look { Look(settings: store.appearance, scene: scene.flatMap { $0.isOwn ? $0.text : nil } ?? "") }

    private var undoStack: [Look] = []
    private var redoStack: [Look] = []
    /// 最近一次停手时的外观。连续改动（拖一次滑块）只算一步，撤销回到这里
    @ObservationIgnored private var settled: Look
    @ObservationIgnored private var editing = false
    @ObservationIgnored private var settleItem: DispatchWorkItem?
    private static let maxHistory = 100

    var canUndo: Bool { !undoStack.isEmpty && canChange }
    var canRedo: Bool { !redoStack.isEmpty && canChange }

    func undo() { step(\.undoStack, \.redoStack) }
    func redo() { step(\.redoStack, \.undoStack) }

    private func step(_ from: ReferenceWritableKeyPath<SceneStudio, [Look]>, _ to: ReferenceWritableKeyPath<SceneStudio, [Look]>) {
        guard canChange else { return }
        settle()
        guard let target = self[keyPath: from].popLast() else { return }
        let now = currentLook, nowID = now.settings.sceneTheme, nextID = target.settings.sceneTheme
        self[keyPath: to].append(now)
        // 退到另存之前：那份场景没人用了，保存时删掉；重做时再写回来
        if created.contains(nowID), nextID != nowID, !undoStack.contains(where: { $0.settings.sceneTheme == nowID }) {
            dropped.insert(nowID)
            unsaved[nowID] = nil
        }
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

    private func resetHistory() {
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
        String(localized: "位置、大小和倾斜：") + linkedParts.compactMap { scene?.name(of: $0) }.joined(separator: "、")
    }

    private func editParts(_ p: ScenePartID, shared: Bool = true, _ change: (inout SceneDocument, ScenePartID) -> Void) {
        edit { s in
            for q in [p] + (shared && linked ? s.linked(p) : []) { change(&s, q) }
        }
    }

    /// 拖动部件，参数见 SceneDocument.move
    func movePart(_ p: ScenePartID, to at: CGPoint, in size: CGSize) {
        editParts(p) { $0.move($1, x: at.x, y: at.y, w: size.width, h: size.height) }
    }

    /// 部件上能调的数值，都按界面上的单位读写
    enum PartField: CaseIterable {
        case strength, height, lightWidth, lightHeight, size, tilt, yaw, roll, turn, scaleX, scaleY, diameter, line, arc, opacity, front, back
        case ringCount, ringTicks, ringGlow, ringStart
        case pulseAmount, pulsePeriod, pulsePhase, motionX, motionY, motionPeriod, motionPhaseX, motionPhaseY
    }

    func value(_ f: PartField) -> Double {
        guard let p = part, let s = scene else { return 0 }
        let model = p.kind == .model, light = p.kind == .light
        switch f {
        case .strength: return (s.number(p, "intensity", 1) * 100).rounded()
        case .height: return s.number(p, "position", 60, index: 2).rounded()
        case .lightWidth: return light ? s.number(p, "size", 0, index: 0).rounded() : 0
        case .lightHeight: return light ? s.number(p, "size", 0, index: 1).rounded() : 0
        case .size: return s.number(p, "size", 24).rounded()
        case .tilt: return (model ? s.number(p, "rotation", 0, index: 0) : s.number(p, "tilt", 0)).rounded()
        case .yaw: return s.number(p, "rotation", 0, index: 1).rounded()
        case .roll: return s.number(p, "rotation", 0, index: 2).rounded()
        case .turn: return (model ? s.number(p, "spin", 0, index: 1) : s.number(p, "speed", 0)).rounded()
        case .scaleX: return (s.number(p, "size", 1, index: 0) * 100).rounded()
        case .scaleY: return (s.number(p, "size", 1, index: 1) * 100).rounded()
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
        case .pulseAmount: return (s.pulseNumber(p, "amount", 0.35) * 100).rounded()
        case .pulsePeriod: return (s.pulseNumber(p, "period", 3.0) * 10).rounded() / 10
        case .pulsePhase: return s.pulseNumber(p, "phase", 0).rounded()
        case .motionX: return (s.motionAmplitude(p, index: 0) * (light ? 1000 : 10)).rounded() / 10
        case .motionY: return (s.motionAmplitude(p, index: 1) * (light ? 1000 : 10)).rounded() / 10
        case .motionPhaseX: return s.motionPhase(p, index: 0).rounded()
        case .motionPhaseY: return s.motionPhase(p, index: 1).rounded()
        case .motionPeriod: return (s.motionPeriod(p) * 10).rounded() / 10
        }
    }

    /// 控件回传同样的值时什么也不做，免得只是看一眼就另存了一份
    func set(_ f: PartField, _ v: Double) {
        guard let p = part, v.isFinite, v != value(f) else { return }
        let model = p.kind == .model, light = p.kind == .light, ratio = (v * 100).rounded() / 10000
        switch f {
        case .strength: editParts(p, shared: false) { $0.set($1, "intensity", ratio) }
        case .height: editParts(p, shared: false) { $0.set($1, "position", index: 2, v, defaults: [0.5, 0, 60]) }
        case .lightWidth: if light { editParts(p, shared: false) { $0.set($1, "size", index: 0, v, defaults: [0, 0]) } }
        case .lightHeight: if light { editParts(p, shared: false) { $0.set($1, "size", index: 1, v, defaults: [0, 0]) } }
        case .size: editParts(p, shared: false) { $0.set($1, "size", v) }
        case .tilt where model: editParts(p, shared: false) { $0.set($1, "rotation", index: 0, v, defaults: [0, 0, 0]) }
        case .tilt: editParts(p) { $0.set($1, "tilt", v) }
        case .yaw: editParts(p, shared: false) { $0.set($1, "rotation", index: 1, v, defaults: [0, 0, 0]) }
        case .roll: editParts(p, shared: false) { $0.set($1, "rotation", index: 2, v, defaults: [0, 0, 0]) }
        case .turn: setSpeed(.part(p), v)
        case .scaleX: editParts(p) { $0.set($1, "size", index: 0, ratio, defaults: [1, 1]) }
        case .scaleY: editParts(p) { $0.set($1, "size", index: 1, ratio, defaults: [1, 1]) }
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
        case .pulseAmount: editParts(p, shared: false) { $0.setPulse($1, "amount", ratio.clamped(to: 0...1)) }
        case .pulsePeriod: editParts(p, shared: false) { $0.setPulse($1, "period", v.clamped(to: 0.5...600)) }
        case .motionX: editParts(p, shared: false) { $0.setMotionAmplitude($1, index: 0, light ? ratio : v) }
        case .motionY: editParts(p, shared: false) { $0.setMotionAmplitude($1, index: 1, light ? ratio : v) }
        case .motionPeriod: editParts(p, shared: false) { $0.setMotionPeriod($1, v) }
        case .pulsePhase: if pulseEnabled { editParts(p, shared: false) { $0.setPulse($1, "phase", v) } }
        case .motionPhaseX: editParts(p, shared: false) { $0.setMotionPhase($1, index: 0, v) }
        case .motionPhaseY: editParts(p, shared: false) { $0.setMotionPhase($1, index: 1, v) }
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
    /// 模型在候选框的后面
    var behind: Bool {
        get { part.map { scene?.string($0, "layer", "front") == "back" } ?? false }
        set { if let p = part, newValue != behind { edit { $0.set(p, "layer", newValue ? "back" : "front") } } }
    }

    // MARK: 增删

    /// 新增一个灯光、光环或光晕，放在看得见的默认位置并选中它
    func addPart(_ kind: ScenePartKind) {
        add(kind) { s in
            // 空白场景的第一盏灯：连环境光一起配好，否则浅色底板上看不出变化
            if kind == .light, s.followsUserColors, let first = s.ensureLight() { return first }
            return s.add(kind)
        }
    }

    /// 新增一个模型。file 是场景目录或应用包里的 .glb 文件名
    func addModel(file: String, name: String) {
        add(.model) { s in
            s.ensureLight()
            return s.addModel(file: file, name: name)
        }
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
                return .failure(ImportFailure(reason: String(localized: "文件太大，最多 8 MB。")))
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
            addModel(file: file, name: String(url.deletingPathExtension().lastPathComponent.trimmingCharacters(in: .whitespaces).prefix(40)))
        case .failure(let e):
            store.notice(String(localized: "模型没有导入：\(e.reason)"), .error)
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
            if canChange { store.notice(String(localized: "这个场景打不开，请先在资源库里换一个场景，再往里添加"), .error) }
            return false
        }
        if scene.parts.filter({ $0.kind == kind }).count < kind.limit { return true }
        store.notice(String(localized: "\(kind.title)已经有 \(kind.limit) 个（隐藏的也算在内），删掉一个再添加"), .error)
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
        MaterialPreset(name: String(localized: "平光"), roughness: 1, thickness: 0, grain: 0),
        MaterialPreset(name: String(localized: "磨砂玻璃"), roughness: 0.42, thickness: 5, grain: 0.35),
        MaterialPreset(name: String(localized: "玻璃"), roughness: 0.12, thickness: 6, grain: 0, opacity: 0.7),
        MaterialPreset(name: String(localized: "纸"), roughness: 0.95, thickness: 1.5, grain: 0.8),
        MaterialPreset(name: String(localized: "金属"), roughness: 0.25, thickness: 4, grain: 0.1, metal: 1),
        MaterialPreset(name: String(localized: "发光"), roughness: 0.35, thickness: 9, grain: 0, glow: 1.1),
    ]

    private static let panelSlots: [SceneSlot] = [.panel, .item, .header]
    /// 选中“底板”时在改哪一块；当前场景没有这一块时用第一块有的
    private var panelSlot = SceneSlot.panel

    /// 候选卡片主题的底板不止一块，要先选改哪一块
    var panelSlotsHere: [SceneSlot] { sceneActive ? Self.panelSlots.filter { scene?.hasSlot($0) == true } : [] }

    static func title(_ s: SceneSlot) -> String {
        switch s {
        case .panel: String(localized: "整块底板")
        case .item: String(localized: "候选卡片")
        case .header: String(localized: "输入码底板")
        case .selected: String(localized: "选中框")
        }
    }

    var slot: SceneSlot {
        get {
            if selected == .highlight { return .selected }
            let here = panelSlotsHere
            return here.isEmpty || here.contains(panelSlot) ? panelSlot : here[0]
        }
        set { if panelSlotsHere.contains(newValue) { panelSlot = newValue } }
    }

    /// 可以增删底板
    var boardsEditable: Bool { selected == .panel && editable }

    /// 每个候选一张卡片，只在“独立卡片”排版里有，打开时一并换过去
    func hasBoard(_ s: SceneSlot) -> Bool { scene?.hasSlot(s) == true && (s != .item || layoutTemplate == Self.cardGrid) }
    func setBoard(_ s: SceneSlot, _ on: Bool) {
        guard boardsEditable, on != hasBoard(s) else { return }
        if on { panelSlot = s }
        edit {
            $0.setSlot(s, on: on)
            if on, s == .item { $0.layoutTemplate = Self.cardGrid }
        }
    }

    private var onSurface: Bool { selected == .panel || selected == .highlight }
    /// 当前场景里有这个部位，材质的各项可以细调
    var hasMaterial: Bool { onSurface && sceneActive && scene?.hasSlot(slot) == true }
    /// 可以换材质：场景里有这个部位，或者还没有场景、可以现起一份
    var materialShown: Bool { hasMaterial || (onSurface && sceneID.isEmpty) }
    var materialEditable: Bool { editable || startable }

    private func raw(_ key: String) -> Double { hasMaterial ? scene!.materialNumber(slot, key) : 0 }

    /// 当前是哪一套材质，对不上任何一套时为 nil（自定义）
    var materialIndex: Int? {
        guard hasMaterial else { return 0 }
        let glows = scene!.glow(slot) > 0
        return Self.materials.firstIndex {
            $0.roughness == raw("roughness") && $0.thickness == raw("thickness") && $0.grain == raw("grain") && $0.metal == raw("metal")
                && ($0.glow > 0) == glows
        }
    }

    func setMaterial(_ index: Int) {
        guard Self.materials.indices.contains(index), index != materialIndex, materialShown, materialEditable else { return }
        let p = Self.materials[index], s = slot
        // 从玻璃换走时恢复不透明；自己调过的不动
        let before = hasMaterial ? value(.opacity as MaterialField) : 100
        let glass = Self.materials.map(\.opacity).min()! * 100
        edit { d in
            d.setMaterial(s, "roughness", p.roughness)
            d.setMaterial(s, "thickness", p.thickness)
            d.setMaterial(s, "grain", p.grain)
            d.setMaterial(s, "metal", p.metal)
            d.setGlow(s, p.glow)
            if p.roughness < 1 || p.thickness > 0 { d.ensureLight() }
        }
        if p.opacity < 1 { set(.opacity as MaterialField, p.opacity * 100) } else if before == glass { set(.opacity as MaterialField, 100) }
    }

    enum MaterialField: CaseIterable {
        case smooth, thickness, grain, metal, glow, opacity, elevation, lift
        case outlineWidth, outlineOpacity, outlineAngle, outlineSpeed, gradientAngle, dotSpacing, dotRadius, dotStrength
    }

    func value(_ f: MaterialField) -> Double {
        if f == .opacity, let key = recoloredKey { return (SceneHex.alpha(color(key)) * 100).rounded() }
        guard hasMaterial, let d = scene else { return f == .opacity || f == .outlineOpacity ? 100 : 0 }
        let s = slot
        switch f {
        case .smooth: return ((1 - raw("roughness")) * 100).rounded()
        case .thickness: return raw("thickness")
        case .grain: return (raw("grain") * 100).rounded()
        case .metal: return (raw("metal") * 100).rounded()
        case .glow: return (d.glow(s) * 100).rounded()
        case .opacity: return (raw("opacity") * 100).rounded()
        case .elevation: return d.slotNumber(s, "elevation")
        case .lift: return canLift ? d.slotNumber(s, "lift") : 0
        case .outlineWidth: return outline == nil ? 0 : d.outlineNumber(s, "width", 1)
        case .outlineOpacity: return outline == nil ? 100 : (d.outlineNumber(s, "opacity", 1) * 100).rounded()
        case .outlineSpeed: return outline == nil ? 0 : d.outlineNumber(s, "speed", 0)
        case .outlineAngle: return outline == nil ? 0 : d.outlineNumber(s, "angle", 0).rounded()
        case .gradientAngle: return (gradient?.angle ?? 0).rounded()
        case .dotSpacing: return d.dotsNumber(s, "spacing")
        case .dotRadius: return d.dotsNumber(s, "radius")
        case .dotStrength: return (d.dotsNumber(s, "strength") * 100).rounded()
        }
    }

    func set(_ f: MaterialField, _ v: Double) {
        guard v.isFinite, v != value(f), hasMaterial, editable else { return }
        let s = slot, ratio = (v * 100).rounded() / 10000
        // 没有灯时看不出质感的变化，一并补上主灯
        func surface(_ key: String, _ x: Double) { edit { $0.setMaterial(s, key, x); $0.ensureLight() } }
        switch f {
        case .smooth: surface("roughness", ((100 - v) * 100).rounded() / 10000)
        case .thickness: surface("thickness", v)
        case .grain: surface("grain", ratio)
        case .metal: edit { $0.setMaterial(s, "metal", ratio) }
        case .glow: edit { $0.setGlow(s, ratio) }
        case .opacity:
            if let key = recoloredKey {
                let hex = SceneHex.opaque(color(key)) ?? "#FFFFFF"
                setColor(key, v >= 100 ? hex : hex + String(format: "%02X", Int((v * 2.55).rounded())))
            } else {
                edit { $0.setMaterial(s, "opacity", ratio) }
            }
        case .elevation: edit { $0.setSlot(s, "elevation", v) }
        case .lift: if canLift { edit { $0.setSlot(s, "lift", v) } }
        case .outlineWidth: edit { $0.setOutlineWidth(s, v) }
        case .outlineOpacity: edit { $0.setOutline(s, "opacity", ratio) }
        case .outlineSpeed: setSpeed(.outline(s), v)
        case .outlineAngle: edit { $0.setOutline(s, "angle", v) }
        case .gradientAngle: edit { $0.setGradientAngle(s, v) }
        case .dotSpacing: edit { $0.setDots(s, "spacing", v) }
        case .dotRadius: edit { $0.setDots(s, "radius", v) }
        case .dotStrength: edit { $0.setDots(s, "strength", ratio) }
        }
    }

    /// 候选卡片和输入码底板自己的颜色。整块底板和选中框的颜色在配色里；没有整块底板时，卡片用底板的颜色
    var hasOwnColor: Bool {
        guard hasMaterial, let scene else { return false }
        switch slot {
        case .item: return scene.hasSlot(.panel)
        case .header: return scene.hasSlot(.panel) || !recolored
        case .panel, .selected: return false
        }
    }
    var materialColor: String { hasMaterial ? scene!.mainColor(slot) : "#FFFFFF" }
    func setMaterialColor(_ hex: String) {
        guard hasOwnColor, editable, let c = SceneHex.opaque(hex), c != materialColor else { return }
        let s = slot
        edit { $0.setMainColor(s, c) }
    }

    /// 发光的颜色。颜色跟随用户配色或已改过配色时，光就是背景颜色，不单独列出
    var glowColor: String? {
        hasMaterial && !hasOwnColor && ownsColors && recoloredKey == nil ? scene?.glowColor(slot).flatMap(SceneHex.opaque) : nil
    }
    func setGlowColor(_ hex: String) {
        guard editable, let now = glowColor, let c = SceneHex.opaque(hex), c != now else { return }
        let s = slot
        edit { $0.setGlowColor(s, c) }
    }

    /// 改过场景配色的部位，引擎不画渐变
    var canGradient: Bool { hasMaterial && recoloredKey == nil }
    var gradient: (color: String, angle: Double)? { canGradient ? scene?.gradient(slot) : nil }
    var gradientEnabled: Bool {
        get { gradient != nil }
        set {
            guard canGradient, editable, newValue != gradientEnabled else { return }
            let s = slot
            let from = followsUserColors && !hasOwnColor
                ? SceneHex.opaque(color(s == .selected ? \.highlightBackgroundHex : \.panelBackgroundHex)) ?? "#FFFFFF" : materialColor
            edit { $0.setGradient(s, on: newValue, from: from) }
        }
    }
    func setGradientColor(_ hex: String) {
        guard editable, let now = gradient, let c = SceneHex.opaque(hex), c != now.color else { return }
        let s = slot
        edit { $0.setGradientColor(s, c) }
    }

    var hasDots: Bool {
        get { hasMaterial && scene!.hasDots(slot) }
        set { if hasMaterial, editable, newValue != hasDots { let s = slot; edit { $0.setDots(s, on: newValue) } } }
    }

    /// 这个部位的颜色由外观里的自定义配色盖住了场景的，不透明度也在那个颜色里
    private var recoloredKey: ColorKey? {
        guard recolored, onSurface, let scene else { return nil }
        if slot == .selected { return \.highlightBackgroundHex }
        return slot == .panel || !scene.hasSlot(.panel) ? \.panelBackgroundHex : nil
    }

    var chamfer: Bool {
        get { hasMaterial && scene!.isChamfer(slot) }
        set { if hasMaterial, editable, newValue != chamfer { let s = slot; edit { $0.setChamfer(s, newValue) } } }
    }
    var canLift: Bool { hasMaterial && slot == .selected }
    var outline: (from: String, to: String)? { hasMaterial ? scene!.outlineColors(slot) : nil }

    func setOutlineColor(end: Bool, _ hex: String) {
        guard let c = SceneHex.opaque(hex), let now = outline, editable, c != SceneHex.opaque(end ? now.to : now.from) else { return }
        let s = slot
        edit { $0.setOutlineColor(s, end: end, c) }
    }

    /// 有不同的颜色时，才能绕着边缘流动、才有方向
    var outlineCanFlow: Bool { outline != nil && (scene!.outlineIsGradient(slot) || value(.outlineSpeed) != 0) }

    /// 描边两端之间的颜色，最多加到两个
    var outlineMiddle: [String] { outline == nil ? [] : scene!.outlineMiddle(slot).map { SceneHex.opaque($0) ?? "#FFFFFF" } }
    var canAddOutlineMiddle: Bool { outline != nil && outlineMiddle.count < 2 }
    func addOutlineMiddle() { if canAddOutlineMiddle { setOutlineMiddle(outlineMiddle + ["#FFFFFF"]) } }
    func removeOutlineMiddle() { if !outlineMiddle.isEmpty { setOutlineMiddle(Array(outlineMiddle.dropLast())) } }
    func setOutlineMiddle(at index: Int, _ hex: String) {
        var next = outlineMiddle
        guard next.indices.contains(index), let c = SceneHex.opaque(hex), c != next[index] else { return }
        next[index] = c
        setOutlineMiddle(next)
    }
    private func setOutlineMiddle(_ colors: [String]) {
        guard editable else { return }
        let s = slot
        edit { $0.setOutlineMiddle(s, colors) }
    }
}
