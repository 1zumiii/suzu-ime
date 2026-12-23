import Foundation

/// 改场景时存到哪里。内置的和别人的场景只读，改动存成草稿：每个场景最多一份，立即生效、重启还在，切走再回来仍是改过的样子；
/// 可以恢复默认，或者另存成自己的。自己保存的场景直接改。规则与 Windows 的 AppearanceViewModel.SceneDrafts 相同
extension SceneStudio {
    /// 改过的只读场景，可以恢复默认。原来的场景已经不在时没有默认可以恢复
    var canRestore: Bool { sceneActive && scene?.owner == .draft && entry?.draftID != nil }

    /// 改当前场景。只读的先起一份草稿并换上；没有场景时从当前的候选框起。配色等其他设置不变
    func edit(_ change: (inout SceneDocument) -> Void) {
        if startable {
            if let blank = SceneDocument.blank(store.appearance) { start(blank.draft, change) }
            return
        }
        guard editable, var doc = scene else { return }
        guard doc.owner != .original else { return adopt(doc.draft, change) }
        change(&doc)
        guard doc.text != scene?.text else { return }
        scene = doc
        unsaved[doc.id] = doc.text
        noteEdit()
        store.scheduleAppearanceSave()
    }

    /// 换上刚起的草稿或刚存出来的场景
    private func adopt(_ next: SceneDocument, resetColors: Bool = false, _ change: (inout SceneDocument) -> Void) {
        if next.owner == .draft { keepOldDraft(next.id) } else { created.insert(next.id) }
        dropped.remove(next.id)
        var doc = next
        change(&doc)
        unsaved[doc.id] = doc.text
        scene = doc
        sceneFailed = false
        store.updateAppearance {
            $0.sceneTheme = doc.id
            if resetColors { $0.sceneCustomColors = false }
        }
        rebuildThemes()
    }

    /// 从原样重新改起，而这个场景已经有一份草稿（例如应用外观包后又回到原样）：旧的存成自己的场景，不直接盖掉
    private func keepOldDraft(_ id: String) {
        guard draftExists(id), let old = read(id) else { return }
        let kept = old.saved(as: SceneDocument.uniqueName(old.name, taken: entries.map(\.name)))
        unsaved[kept.id] = kept.text
        settled.drafted = false
        store.notice(String(localized: "之前的修改已另存为“\(kept.name)”，在“场景”图层的“以前做的场景”里"), .success)
    }

    func draftExists(_ id: String) -> Bool {
        !dropped.contains(id) && (unsaved[id] != nil || FileManager.default.fileExists(atPath: scenesDir.appendingPathComponent(id + ".json").path))
    }

    /// 这个场景（或它的来源）的草稿存在哪个编号下
    func draftID(for id: String) -> String {
        SceneIdentity(id.isEmpty ? SceneDocument.blankID : SceneIdentity(id).baseID).draftID
    }

    func drop(_ id: String) {
        guard draftExists(id) else { return }
        dropped.insert(id)
        unsaved[id] = nil
    }

    /// 新建一份空白场景：只有原版候选框，颜色跟随当前配色，样子和普通样式一样
    func newScene() {
        guard canChange, let blank = SceneDocument.blank(store.appearance) else { return }
        start(blank.saved(as: SceneDocument.uniqueName(blank.name, taken: entries.map(\.name)))) { _ in }
        select(.scene)
    }

    private func start(_ blank: SceneDocument, _ change: (inout SceneDocument) -> Void) {
        let a = store.appearance
        adopt(blank, resetColors: true, change)
        if a.decorationsEnabled, !a.backgroundImage.isEmpty {
            store.notice(String(localized: "已新建场景。背景图片在场景里不显示，撤销即可回到原来的样子"), .success)
        }
    }

    /// 丢掉对当前场景的修改，回到原样。可以撤销
    func restoreScene() {
        guard canRestore, canChange, let doc = scene, let back = entry?.id else { return }
        drop(doc.id)
        store.updateAppearance {
            $0.sceneTheme = back
            $0.sceneCustomColors = false
        }
        syncScene()
        rebuildThemes()
    }

    /// “另存为”的默认名称
    var suggestedName: String { SceneDocument.uniqueName(sceneName, taken: entries.map(\.name)) }

    /// 把当前场景存成自己的一份并换上。改过的只读场景随之恢复原样。可以撤销
    func saveScene(as raw: String) {
        let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard editable, (1...40).contains(name.count), let doc = scene else { return }
        let own = doc.saved(as: SceneDocument.uniqueName(name, taken: entries.map(\.name)))
        if canRestore { drop(doc.id) }
        adopt(own) { _ in }
    }

    var sceneName: String { scene?.name ?? "" }
    func renameScene(_ raw: String) {
        let name = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard isOwn, (1...40).contains(name.count), name != sceneName else { return }
        edit { $0.name = name }
        rebuildThemes()
    }

    /// 删掉自己保存的一个场景。正在用时换回它的来源
    func deleteScene(_ id: String? = nil) {
        let id = id ?? sceneID
        guard canChange, entries.first(where: { $0.uses(id) })?.canDelete == true else { return }
        if id == sceneID {
            let base = SceneIdentity(id).baseID, from = base == SceneDocument.blankID ? "" : base
            store.updateAppearance { $0.sceneTheme = entries.first { $0.id == from }?.target ?? "" }
            unsaved[id] = nil
            guard store.saveAppearanceImmediately() else { return }
        }
        remove(id)
        syncScene()
        resetHistory()   // 撤销记录里可能还引用着删掉的场景
        SceneModels.prune(in: scenesDir, unsaved: Array(unsaved.values))
        rebuildThemes()
    }

    // MARK: 主灯

    /// 没有灯又需要灯时放一盏，返回放在哪；ambient 是放之前的环境光
    static func lightUp(_ s: inout SceneDocument, _ ambient: inout Double?) -> ScenePartID? {
        let before = s.ambientIntensity
        guard let added = s.addMainLight() else { return nil }
        ambient = before
        return added
    }

    private static let firstLight = ScenePartID(kind: .light, index: 0)

    /// 顺带放的主灯不再需要时去掉，环境光调回原来的。灯或环境光自己调过、又加了别的灯或模型、别处还有要灯的材质时不动
    func dropAutoLight(_ s: inout SceneDocument) {
        guard let l = autoLight, l.scene == s.id, l.after == s.ambientIntensity, l.light == s.partText(Self.firstLight),
              s.parts.filter({ $0.kind == .light }).count == 1, !s.parts.contains(where: { $0.kind == .model }) else { return }
        for slot in [SceneSlot.panel, .item, .header, .selected] where s.hasSlot(slot) {
            if s.materialNumber(slot, "thickness") > 0 || s.materialNumber(slot, "roughness") < 1 { return }
        }
        s.delete(Self.firstLight)
        s.ambientIntensity = l.before
        autoLight = nil
    }

    func noteLight(_ ambient: Double?) {
        if let ambient, let s = scene { autoLight = (s.id, s.partText(Self.firstLight), ambient, s.ambientIntensity) }
        addedLight = ambient.flatMap { a in scene.map { ($0.id, a) } }
    }

    /// 刚才顺带加了主灯，要说一声。没加过，或者又动过灯时为 nil
    var lightNotice: String? {
        guard let l = addedLight, let s = scene, s.id == l.scene, s.parts.filter({ $0.kind == .light }).count == 1 else { return nil }
        func percent(_ v: Double) -> Int { Int((v * 100).rounded()) }
        return l.ambient == s.ambientIntensity ? String(localized: "已添加主灯。")
            : String(localized: "已添加主灯，环境光从 \(percent(l.ambient))% 调到 \(percent(s.ambientIntensity))%。")
    }

    func addMainLight() {
        guard editable, scene?.unlit == true else { return }
        var ambient: Double?
        edit { _ = Self.lightUp(&$0, &ambient) }
        noteLight(ambient)
    }

    /// 去掉刚才顺带放的主灯，环境光调回原来的
    func removeAddedLight() {
        guard lightNotice != nil, let l = addedLight else { return }
        edit {
            $0.delete(Self.firstLight)
            if $0.ambientIntensity != l.ambient { $0.ambientIntensity = l.ambient }
        }
        addedLight = nil
    }

    // MARK: 描边的边和角

    /// 普通样式的候选框或选中框
    func stroke(_ owner: StrokeOwner) -> StrokeModel {
        let store = self.store
        return StrokeModel(
            read: { store.appearance.stroke(owner) },
            segment: { on in store.updateAppearance { AppearanceCore.setBorder(owner, on ? .segments : .whole, in: &$0) } },
            set: { places, v in store.updateAppearance { a in for (g, i) in places { AppearanceCore.setBorder(owner, g, i, v, in: &a) } } },
            round: { on in
                store.updateAppearance { if owner == .panel { $0.borderRoundCaps = on } else { $0.highlightBorderRoundCaps = on } }
            },
            leftBar: { store.updateAppearance { AppearanceCore.setBorder(owner, .leftBar, in: &$0) } })
    }

    /// 场景里正在改的部位
    var sceneStroke: StrokeModel {
        let s = slot
        return StrokeModel(
            read: { [unowned self] in hasMaterial ? scene!.stroke(s) : StrokeParts() },
            segment: { [unowned self] on in edit { $0.setSegmented(s, on) } },
            set: { [unowned self] places, v in edit { d in for (g, i) in places { d.setSegment(s, g, i, v) } } },
            round: { [unowned self] on in edit { $0.setRoundCaps(s, on) } },
            leftBar: { [unowned self] in edit { $0.setLeftBar(s) } })
    }
}
