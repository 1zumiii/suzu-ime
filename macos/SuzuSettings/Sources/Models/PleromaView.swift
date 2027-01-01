import AppKit
import SwiftUI

// MARK: - 模型库与 Syzygy 组合推理
//
// 随安装包提供 pleroma.json，模型下载到用户目录的 pleroma/。
// 模型可单独使用，也可按权重组合打分。选择由核心校验，输入法热更新。

struct PleromaPreset: Decodable, Hashable {
    let id: String
    let name: String
    let title: String
    let a: String
    let b: String
    let weight_a: Double

    var combination: PleromaCombination { .init(a: a, b: b, weightA: weight_a) }
}

struct PleromaCombination: Equatable {
    enum Slot { case base, partner }

    let a: String
    let b: String
    let weightA: Double

    func replacing(_ slot: Slot, with id: String) -> Self {
        switch slot {
        case .base: return .init(a: id, b: id == b ? a : b, weightA: weightA)
        case .partner: return .init(a: id == a ? b : a, b: id, weightA: weightA)
        }
    }

    /// 界面上显示的百分比
    static func percent(_ weight: Double) -> String { String(Int((weight * 100).rounded())) }
}

/// 选组合后的去向，设置页与首次引导共用：已就绪直接启用，缺资产且都能下载时等用户确认下载，否则不动
enum PleromaActivationPlan: Equatable {
    case ready
    case download([String])
    case unavailable
}

private struct PleromaLibrary: Decodable {
    let dir: String
    let models: [PleromaModel]
    let refiners: [PleromaModel]
    let presets: [PleromaPreset]
    let error: String?
}

private struct PleromaLoaded: Decodable {
    let mode: String
    let model: String
    let model_b: String?
    let refiner: String?
}

private struct PleromaStatus: Decodable {
    let state: String
    let planned: String?
    let loaded: PleromaLoaded?
    let error: String?
}

private struct PleromaSelection: Decodable {
    let enabled: Bool
    let id_a: String
    let id_b: String
    let weight_a: Double
    let model_a: String
    let model_b: String
    let mode: String
    let id_single: String
    let model_single: String
    let refine: Bool
    let status: PleromaStatus?
}

@MainActor
final class PleromaStore: ObservableObject {
    @Published private(set) var models: [PleromaModel] = []
    /// 精排模型（Ennoia），名录里没有时为空
    @Published private(set) var refiner: PleromaModel?
    /// 配置里是否已启用精排，且文件在本机
    @Published private(set) var refine = false
    @Published private(set) var presets: [PleromaPreset] = []
    @Published private(set) var libraryDir = ""
    @Published private(set) var enabled = false
    /// "fused"：Syzygy 组合；"single"：单独使用模型库里的一个模型（id_single 为空时用“模型”页下载的模型）
    @Published private(set) var mode = "fused"
    @Published private(set) var idA = ""
    @Published private(set) var idB = ""
    @Published private(set) var idSingle = ""
    /// 模型 A 的权重（0~1），滑块拖动时先改这里，松手再写入
    @Published var weightA = 0.5
    @Published private(set) var statusText = ""
    @Published private(set) var statusOK = false
    /// 输入法报告加载失败，原因在 statusText
    @Published private(set) var loadFailed = false
    @Published private(set) var error: String?

    private let userDataDir: URL
    private let catalogPath = Bundle.main.path(forResource: "pleroma", ofType: "json") ?? ""
    private var modelsPath: String { ModelLibrary(userDataDir: userDataDir).root.path }
    var downloads: PleromaDownloads {
        PleromaDownloads(directory: userDataDir.appendingPathComponent("pleroma", isDirectory: true))
    }
    private var loaded = false
    private var modelA = ""
    private var modelB = ""
    private var modelSingle = ""
    private var timer: Timer?
    /// 用户确认过“下载并使用”、等下载完成再启用的组合。其间写入别的选择就作废：下载的文件留下，但不再启用
    private(set) var awaitingDownload: PleromaCombination?

    init(userDataDir: URL = SettingsBridge.defaultUserDataDir) {
        self.userDataDir = userDataDir
    }

    var availableModels: [PleromaModel] { models.filter(\.available) }
    var isSyzygy: Bool { enabled && mode == "fused" }
    /// 用户选了“汇流”。Ennoia 还没下载时先按两个模型运行，下载完再启用精排
    @Published var wantsHenosis = false
    var isHenosis: Bool { isSyzygy && wantsHenosis }
    var isLibrarySingle: Bool { enabled && mode == "single" && !idSingle.isEmpty }
    var combination: PleromaCombination? {
        if !idA.isEmpty, !idB.isEmpty, idA != idB {
            return .init(a: idA, b: idB, weightA: weightA)
        }
        return (presets.first { $0.id == "general" } ?? presets.first)?.combination
    }

    var currentPreset: PleromaPreset? {
        guard let combination else { return nil }
        return presets.first {
            $0.a == combination.a && $0.b == combination.b && abs($0.weight_a - combination.weightA) < 0.005
        }
    }

    func missingModels(for combination: PleromaCombination) -> [PleromaModel] {
        [combination.a, combination.b].compactMap { id in models.first { $0.id == id && !$0.available } }
    }

    func plan(for combination: PleromaCombination) -> PleromaActivationPlan {
        let missing = missingModels(for: combination)
        if missing.isEmpty { return .ready }
        return missing.allSatisfy(\.canDownload) ? .download(missing.map(\.id)) : .unavailable
    }

    /// 选了一个组合：已就绪就直接启用，否则返回下一步，由界面决定是否确认下载
    @discardableResult
    func choose(_ combination: PleromaCombination) -> PleromaActivationPlan {
        let next = plan(for: combination)
        if next == .ready { apply(combination) }
        return next
    }

    /// 切到这个组合要下载的全部模型：选了“汇流”时连同精排模型一起
    func downloadList(for combination: PleromaCombination, henosis: Bool? = nil) -> [PleromaModel] {
        let missing = missingModels(for: combination)
        guard henosis ?? wantsHenosis, let refiner, !refiner.available else { return missing }
        return missing + [refiner]
    }

    /// 单个模型下载结束。等着用的精排模型到了就启用
    func modelDownloaded() {
        refresh()
        if isHenosis, !refine, refiner?.available == true { write(["refine": true]) }
    }

    /// 组合的下载已开始（ModelStore 只负责下载和进度）
    func expectDownload(for combination: PleromaCombination) {
        awaitingDownload = combination
    }

    /// 组合的下载结束。只有等待的仍是这个组合时才启用；改过选择则只刷新模型库，已下载的文件留下
    func downloadFinished(for combination: PleromaCombination, succeeded: Bool) {
        refresh()
        guard awaitingDownload == combination else { return }
        awaitingDownload = nil
        // 只有 Ennoia 没下完时，先启用已到位的两个模型
        if succeeded || plan(for: combination) == .ready { apply(combination) }
    }

    /// 写入了别的选择：等待下载的组合作废
    func supersedePendingDownload() {
        awaitingDownload = nil
    }

    func uses(_ id: String) -> Bool {
        (isSyzygy && (idA == id || idB == id || (refine && refiner?.id == id))) || (isLibrarySingle && idSingle == id)
    }

    func title(of id: String) -> String {
        models.first { $0.id.caseInsensitiveCompare(id) == .orderedSame }?.pickerTitle ?? id
    }

    /// 卡片上显示的短名，不带括号说明
    func shortTitle(of id: String) -> String {
        models.first { $0.id.caseInsensitiveCompare(id) == .orderedSame }?.shortTitle ?? id
    }

    func startWatching() {
        downloads.cleanup()
        refresh()
        timer?.invalidate()
        // 加载状态由输入法写入，页面打开时每秒看一次
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.refreshStatus() }
        }
    }

    func stopWatching() {
        timer?.invalidate()
        timer = nil
    }

    func refresh() {
        if let lib: PleromaLibrary = call({ suzu_pleroma_library_json_ex(userDataDir.path, catalogPath, modelsPath, &$0) }) {
            models = lib.models
            presets = lib.presets
            refiner = lib.refiners.first
            libraryDir = lib.dir
        }
        refreshStatus(full: true)
    }

    private func refreshStatus(full: Bool = false) {
        guard let sel: PleromaSelection = call({
            suzu_pleroma_read_json_ex(userDataDir.path, catalogPath, modelsPath, &$0)
        }) else { return }
        enabled = sel.enabled
        mode = sel.mode
        idA = sel.id_a
        idB = sel.id_b
        idSingle = sel.id_single
        modelA = sel.model_a
        modelB = sel.model_b
        modelSingle = sel.model_single
        if refine != sel.refine { refine = sel.refine }
        if full {
            weightA = sel.weight_a
            // 从没选过组合时默认汇流
            if sel.refine || (!loaded && sel.id_a.isEmpty) { wantsHenosis = true }
            loaded = true
        }
        updateStatusText(sel.status)
    }

    private func updateStatusText(_ s: PleromaStatus?) {
        let failed = enabled && s?.state == "failed" && s?.error != nil
        if loadFailed != failed { loadFailed = failed }
        guard enabled else {
            statusText = ""
            statusOK = false
            return
        }
        guard let s else {
            statusText = String(localized: "等待输入法加载，打字时生效")
            statusOK = false
            return
        }
        if let err = s.error, s.state == "failed" {
            statusText = String(localized: "加载失败：\(err)")
            statusOK = false
            return
        }
        let wantSingle = mode == "single" || weightA <= 0 || weightA >= 1
        switch s.state {
        case "loading":
            statusText = String(localized: "正在加载")
            statusOK = false
        case "ready":
            if let l = s.loaded, mode == "fused", l.mode == "fused", l.model == modelA, l.model_b == modelB,
               (l.refiner != nil) == refine {
                statusText = refine ? String(localized: "已加载三个模型") : String(localized: "已加载两个模型")
                statusOK = true
            } else if let l = s.loaded, l.mode == "single", wantSingle,
                      mode == "fused" || l.model == modelSingle {
                statusText = mode == "fused" ? String(localized: "已加载 1 个模型，权重为 0% 的模型不参与计算")
                                             : String(localized: "已加载")
                statusOK = true
            } else {
                statusText = String(localized: "等待输入法加载，打字时生效")
                statusOK = false
            }
        default:
            statusText = String(localized: "等待输入法加载，打字时生效")
            statusOK = false
        }
    }

    /// 单独使用模型库里的一个模型
    func useSingle(_ id: String) {
        supersedePendingDownload()
        write(["enabled": true, "mode": "single", "id_single": id])
    }

    /// 改用“模型”页下载的模型：模型库这边停用，记住单模型模式
    func yieldToCatalog() {
        supersedePendingDownload()
        write(["enabled": false, "mode": "single", "id_single": ""])
    }

    /// 回到单模型模式：上次用的是模型库里的模型就接着用它，否则交给下载的模型
    /// - Returns: 是否已由模型库接管
    @discardableResult
    func resumeSingle() -> Bool {
        supersedePendingDownload()
        if !idSingle.isEmpty, availableModels.contains(where: { $0.id == idSingle }) {
            write(["enabled": true, "mode": "single"])
            return true
        }
        write(["enabled": false, "mode": "single"])
        return false
    }

    func turnOff() {
        supersedePendingDownload()
        write(["enabled": false])
    }

    func commitWeight() {
        weightA = min(1, max(0, (weightA * 100).rounded() / 100))
        write(["weight_a": weightA])
    }

    /// 这两个模型的默认配比：有对应的预设就用预设的，否则各占一半
    func tuned(_ pair: PleromaCombination) -> PleromaCombination {
        if let p = presets.first(where: { $0.a == pair.a && $0.b == pair.b }) { return p.combination }
        if let p = presets.first(where: { $0.a == pair.b && $0.b == pair.a }) {
            return .init(a: pair.a, b: pair.b, weightA: 1 - p.weight_a)
        }
        return .init(a: pair.a, b: pair.b, weightA: 0.5)
    }

    /// 换掉一个模型，配比回到新组合的默认值
    func replacing(_ slot: PleromaCombination.Slot, in pair: PleromaCombination, with id: String) -> PleromaCombination {
        let next = pair.replacing(slot, with: id)
        return next == pair ? pair : tuned(next)
    }

    func apply(_ pair: PleromaCombination) {
        supersedePendingDownload()
        var changes: [String: Any] = ["enabled": true, "mode": "fused", "weight_a": pair.weightA,
                                      "refine": wantsHenosis && refiner?.available == true]
        // 已有自定义模型可能不在随包名录中。未替换的槽位沿用已保存的路径。
        if pair.a != idA || models.contains(where: { $0.id == pair.a }) { changes["id_a"] = pair.a }
        if pair.b != idB || models.contains(where: { $0.id == pair.b }) { changes["id_b"] = pair.b }
        write(changes)
    }

    func revealLibrary() {
        let url = URL(fileURLWithPath: libraryDir, isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        NSWorkspace.shared.open(url)
    }

    func remove(_ model: PleromaModel) {
        if perform({ suzu_pleroma_remove_json_ex(userDataDir.path, catalogPath, modelsPath, model.id, &$0) }) {
            refresh()
        }
    }

    private func write(_ changes: [String: Any]) {
        guard let data = try? JSONSerialization.data(withJSONObject: changes, options: [.sortedKeys]),
              let body = String(data: data, encoding: .utf8) else { return }
        guard perform({
            suzu_pleroma_write_json_ex(userDataDir.path, catalogPath, modelsPath, body, &$0)
        }) else {
            // 模型文件可能在设置开着时被移走：重读一遍。只是缺 Ennoia 就先按两个模型保存，页面改成提示下载
            refresh()
            if changes["refine"] as? Bool == true, refiner?.available != true {
                error = nil
                write(changes.merging(["refine": false]) { $1 })
            }
            return
        }
        SettingsBridge.notifySettingsChanged()
        refreshStatus(full: true)
    }

    @discardableResult
    private func perform(_ action: (inout UnsafeMutablePointer<CChar>?) -> SuzuStatus) -> Bool {
        error = nil
        var errPtr: UnsafeMutablePointer<CChar>?
        let status = action(&errPtr)
        defer { if let errPtr { suzu_string_free(errPtr) } }
        if status != SUZU_OK {
            if let errPtr, let d = String(cString: errPtr).data(using: .utf8),
               let dict = try? JSONDecoder().decode([String: String].self, from: d) {
                error = dict.values.sorted().joined(separator: "，")
            } else {
                error = String(localized: "保存失败")
            }
        }
        return status == SUZU_OK
    }

    private func call<T: Decodable>(_ f: (inout UnsafeMutablePointer<CChar>?) -> SuzuStatus) -> T? {
        var ptr: UnsafeMutablePointer<CChar>?
        let status = f(&ptr)
        defer { if let ptr { suzu_string_free(ptr) } }
        guard status == SUZU_OK, let ptr else { return nil }
        return try? JSONDecoder().decode(T.self, from: Data(String(cString: ptr).utf8))
    }
}

// MARK: - Pleroma 原版主题几何纹理、切换胶囊与图形

/// 与安卓端一致的 Syzygy 双环标识
struct SyzygyRingsGlyph: View {
    var color: Color = .primary
    var size: CGFloat = 20

    var body: some View {
        Canvas { ctx, s in
            let w = s.width
            let r = w * 0.29
            let cy = s.height / 2
            let dx = r * 0.62
            let stroke = StrokeStyle(lineWidth: max(1.2, w * 0.075))
            let left = CGRect(x: w / 2 - dx - r, y: cy - r, width: r * 2, height: r * 2)
            let right = CGRect(x: w / 2 + dx - r, y: cy - r, width: r * 2, height: r * 2)
            ctx.stroke(Path(ellipseIn: left), with: .color(color), style: stroke)
            ctx.stroke(Path(ellipseIn: right), with: .color(color), style: stroke)
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// 与安卓端一致的“基础模型”图标：线框四面体（背面棱较淡）
struct BaseModelGlyph: View {
    var color: Color = .accentColor
    var size: CGFloat = 16

    var body: some View {
        Canvas { ctx, s in
            let u = min(s.width, s.height) / 24
            func pt(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: x * u, y: y * u) }
            var front = Path()
            front.move(to: pt(12, 2.5))
            front.addLine(to: pt(3, 16.5))
            front.addLine(to: pt(11, 21.5))
            front.addLine(to: pt(21, 16.5))
            front.closeSubpath()
            front.move(to: pt(12, 2.5))
            front.addLine(to: pt(11, 21.5))
            let style = StrokeStyle(lineWidth: 1.5 * u, lineCap: .round, lineJoin: .round)
            ctx.stroke(front, with: .color(color), style: style)

            var back = Path()
            back.move(to: pt(3, 16.5))
            back.addLine(to: pt(21, 16.5))
            ctx.stroke(back, with: .color(color.opacity(0.4)), style: style)
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// 与安卓端一致的“协同模型”图标：八芒星（四长四短）
struct PartnerModelGlyph: View {
    var color: Color = .accentColor
    var size: CGFloat = 16

    var body: some View {
        Canvas { ctx, s in
            let u = min(s.width, s.height) / 24
            var path = Path()
            for k in 0..<16 {
                let ang = (22.5 * Double(k) - 90.0) * .pi / 180.0
                let r: CGFloat = (k % 4 == 0) ? 10.0 : (k % 2 == 0 ? 5.8 : 2.3)
                let p = CGPoint(x: (12 + r * CGFloat(cos(ang))) * u, y: (12 + r * CGFloat(sin(ang))) * u)
                if k == 0 { path.move(to: p) } else { path.addLine(to: p) }
            }
            path.closeSubpath()
            let style = StrokeStyle(lineWidth: 1.5 * u, lineCap: .round, lineJoin: .round)
            ctx.stroke(path, with: .color(color), style: style)
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

/// 顺应 macOS 原版浅/深色主题的 Syzygy 三弧日食纹理背景（不强行染紫，自然融入原生界面）
struct SyzygyCardArt: View {
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        Canvas { ctx, size in
            let w = size.width
            let h = size.height
            let rect = CGRect(origin: .zero, size: size)
            let isDark = scheme == .dark

            ctx.drawLayer { layer in
                // 1. 只绘制日食纹理，底色由外层 Section 提供。三个圆共点于 F。
                let fx = w * 0.82
                let fy = h * 0.29

                let r1 = h * 0.82
                let ang1Deg = -76.5
                let ang1 = ang1Deg * .pi / 180
                let c1 = CGPoint(x: fx - r1 * cos(ang1), y: fy - r1 * sin(ang1))

                let r2 = h * 0.72
                let ang2Deg = -22.7
                let ang2 = ang2Deg * .pi / 180
                let c2 = CGPoint(x: fx - r2 * cos(ang2), y: fy - r2 * sin(ang2))

                let r3 = h * 0.50
                let ang3Deg = -125.4
                let ang3 = ang3Deg * .pi / 180
                let c3 = CGPoint(x: fx - r3 * cos(ang3), y: fy - r3 * sin(ang3))

                // 2. 柔和日冕光晕
                if isDark {
                    layer.fill(
                        Path(rect),
                        with: .radialGradient(
                            Gradient(stops: [
                                .init(color: Color(red: 0.94, green: 0.78, blue: 0.62).opacity(0.36), location: 0),
                                .init(color: SyzygyTheme.accent.opacity(0.14), location: 0.48),
                                .init(color: Color.clear, location: 1),
                            ]),
                            center: CGPoint(x: fx - h * 0.02, y: fy - h * 0.015),
                            startRadius: 0,
                            endRadius: h * 0.42
                        )
                    )
                } else {
                    layer.fill(
                        Path(rect),
                        with: .radialGradient(
                            Gradient(stops: [
                                .init(color: Color(red: 0.96, green: 0.72, blue: 0.40).opacity(0.36), location: 0),
                                .init(color: SyzygyTheme.accent.opacity(0.14), location: 0.46),
                                .init(color: Color.clear, location: 1),
                            ]),
                            center: CGPoint(x: fx - h * 0.02, y: fy - h * 0.015),
                            startRadius: 0,
                            endRadius: h * 0.45
                        )
                    )
                }

                // 3. 背景两条极细弧线
                let backPeak = isDark
                    ? Color(red: 0.96, green: 0.84, blue: 0.70).opacity(0.58)
                    : Color(red: 0.80, green: 0.54, blue: 0.24).opacity(0.62)
                let backMid = isDark ? Color.white.opacity(0.24) : SyzygyTheme.accent.opacity(0.28)
                let backTail = isDark ? Color.white.opacity(0.10) : SyzygyTheme.accent.opacity(0.12)
                strokeArc(in: &layer, center: c2, radius: r2, peakDeg: ang2Deg, spreadLeft: 62, spreadRight: 10, lineWidth: 1.0,
                          peak: backPeak, mid: backMid, tail: backTail)
                strokeArc(in: &layer, center: c3, radius: r3, peakDeg: ang3Deg, spreadLeft: 10, spreadRight: 50, lineWidth: 1.0,
                          peak: backPeak, mid: backMid, tail: backTail)

                // 4. 前景主天体柔和剪影遮挡下半光晕
                layer.drawLayer { planet in
                    let pRect = CGRect(x: c1.x - r1, y: c1.y - r1, width: r1 * 2, height: r1 * 2)
                    planet.clip(to: Path(ellipseIn: pRect))
                    let bodyStops: [Gradient.Stop] = isDark
                        ? [
                            .init(color: Color(red: 0.12, green: 0.11, blue: 0.18).opacity(0.32), location: 0),
                            .init(color: Color(red: 0.14, green: 0.13, blue: 0.20).opacity(0.16), location: 0.45),
                            .init(color: Color.clear, location: 1),
                        ]
                        : [
                            .init(color: Color(red: 0.855, green: 0.896, blue: 0.968).opacity(0.88), location: 0),
                            .init(color: Color(red: 0.895, green: 0.926, blue: 0.980).opacity(0.48), location: 0.48),
                            .init(color: Color.clear, location: 1),
                        ]
                    planet.fill(
                        Path(rect),
                        with: .radialGradient(
                            Gradient(stops: bodyStops),
                            center: CGPoint(x: fx - h * 0.06, y: fy + h * 0.16),
                            startRadius: 0,
                            endRadius: h * 0.72
                        )
                    )
                }

                // 5. 前景主弧线边缘高光
                let rimBloom = isDark
                    ? Color(red: 0.96, green: 0.78, blue: 0.58).opacity(0.28)
                    : Color(red: 0.94, green: 0.68, blue: 0.34).opacity(0.30)
                strokeArc(in: &layer, center: c1, radius: r1, peakDeg: ang1Deg, spreadLeft: 26, spreadRight: 18, lineWidth: 3.8,
                          peak: rimBloom, mid: rimBloom.opacity(0.35), tail: Color.clear)

                let rimPeak = isDark
                    ? Color(red: 1.0, green: 0.92, blue: 0.80).opacity(0.92)
                    : Color(red: 0.86, green: 0.58, blue: 0.22).opacity(0.90)
                let rimMid = isDark ? Color.white.opacity(0.36) : SyzygyTheme.accent.opacity(0.36)
                let rimTail = isDark ? Color.white.opacity(0.12) : SyzygyTheme.accent.opacity(0.14)
                strokeArc(in: &layer, center: c1, radius: r1, peakDeg: ang1Deg, spreadLeft: 66, spreadRight: 30, lineWidth: 1.25,
                          peak: rimPeak, mid: rimMid, tail: rimTail)

                // 6. 交汇点切线微芒
                layer.drawLayer { glint in
                    glint.translateBy(x: fx, y: fy)
                    glint.rotate(by: .degrees(ang1Deg + 90))
                    glint.scaleBy(x: 1.8, y: 0.7)
                    let gr = h * 0.026
                    let glintCore = isDark
                        ? Color(red: 1.0, green: 0.96, blue: 0.90).opacity(0.72)
                        : Color.white.opacity(0.90)
                    let glintMid = isDark
                        ? Color(red: 0.96, green: 0.78, blue: 0.60).opacity(0.28)
                        : Color(red: 0.94, green: 0.74, blue: 0.46).opacity(0.36)
                    glint.fill(
                        Path(ellipseIn: CGRect(x: -gr, y: -gr, width: gr * 2, height: gr * 2)),
                        with: .radialGradient(
                            Gradient(stops: [
                                .init(color: glintCore, location: 0),
                                .init(color: glintMid, location: 0.45),
                                .init(color: Color.clear, location: 1),
                            ]),
                            center: .zero,
                            startRadius: 0,
                            endRadius: gr
                        )
                    )
                }
            }
        }
    }

    private func strokeArc(
        in ctx: inout GraphicsContext,
        center: CGPoint,
        radius: CGFloat,
        peakDeg: Double,
        spreadLeft: Double,
        spreadRight: Double,
        lineWidth: CGFloat,
        peak: Color,
        mid: Color,
        tail: Color
    ) {
        let fl = spreadLeft / 360.0
        let fr = spreadRight / 360.0
        let clear = tail.opacity(0)
        let grad = Gradient(stops: [
            .init(color: clear, location: 0.0),
            .init(color: clear, location: max(0.001, 0.5 - fl)),
            .init(color: tail, location: 0.5 - fl * 0.58),
            .init(color: mid, location: 0.5 - fl * 0.24),
            .init(color: peak, location: 0.5),
            .init(color: mid, location: 0.5 + fr * 0.24),
            .init(color: tail, location: 0.5 + fr * 0.58),
            .init(color: clear, location: min(0.999, 0.5 + fr)),
            .init(color: clear, location: 1.0),
        ])
        let circle = Path(ellipseIn: CGRect(x: center.x - radius, y: center.y - radius, width: radius * 2, height: radius * 2))
        ctx.stroke(
            circle,
            with: .conicGradient(grad, center: center, angle: .degrees(peakDeg - 180)),
            style: StrokeStyle(lineWidth: lineWidth, lineCap: .round)
        )
    }
}

/// 与上面两个同一画风的“精排模型”图标：两条交错的椭圆轨道，中间一点
struct RefinerModelGlyph: View {
    var color: Color = .accentColor
    var size: CGFloat = 16

    var body: some View {
        Canvas { ctx, s in
            let u = min(s.width, s.height) / 24
            let style = StrokeStyle(lineWidth: 1.5 * u, lineCap: .round)
            for angle in [-40.0, 40.0] {
                ctx.drawLayer { layer in
                    layer.translateBy(x: 12 * u, y: 12 * u)
                    layer.rotate(by: .degrees(angle))
                    layer.stroke(Path(ellipseIn: CGRect(x: -10 * u, y: -4.6 * u, width: 20 * u, height: 9.2 * u)),
                                 with: .color(color), style: style)
                }
            }
            ctx.fill(Path(ellipseIn: CGRect(x: 10 * u, y: 10 * u, width: 4 * u, height: 4 * u)), with: .color(color))
        }
        .frame(width: size, height: size)
        .accessibilityHidden(true)
    }
}

struct ModelMenuItem {
    let id: String
    let code: String
    let note: String
    let selected: Bool
    let needsDownload: Bool
    let enabled: Bool
}

/// 模型下拉菜单：代号在左，灰色说明在右，中间用右对齐制表位补齐，各行右端对齐。
/// SwiftUI 的 Menu 只能显示一行纯文字，这里直接弹出 NSMenu。
struct ModelMenuButton<Label: View>: View {
    let items: [ModelMenuItem]
    let onSelect: (String) -> Void
    @ViewBuilder let label: () -> Label
    @State private var anchor = MenuAnchor.Box()

    var body: some View {
        Button(action: popUp, label: label)
            .buttonStyle(.plain)
            .background(MenuAnchor(box: anchor))
    }

    private func popUp() {
        guard let view = anchor.view else { return }
        let font = NSFont.menuFont(ofSize: 0)
        let width = { (text: String) in (text as NSString).size(withAttributes: [.font: font]).width }
        let codeWidth = items.map { width($0.code) }.max() ?? 0
        let noteWidth = items.map { width($0.note) }.max() ?? 0
        let paragraph = NSMutableParagraphStyle()
        // 左右两列之间至少留 28 pt，说明按右端对齐
        paragraph.tabStops = [NSTextTab(textAlignment: .right, location: ceil(codeWidth + 28 + noteWidth))]

        let menu = NSMenu()
        menu.autoenablesItems = false
        for item in items {
            let title = NSMutableAttributedString(
                string: item.code,
                attributes: [.font: font, .paragraphStyle: paragraph, .foregroundColor: NSColor.labelColor]
            )
            if !item.note.isEmpty {
                title.append(NSAttributedString(
                    string: "\t" + item.note,
                    attributes: [.font: font, .paragraphStyle: paragraph, .foregroundColor: NSColor.secondaryLabelColor]
                ))
            }
            let menuItem = ClosureMenuItem(title: item.code) { onSelect(item.id) }
            menuItem.attributedTitle = title
            menuItem.state = item.selected ? .on : .off
            menuItem.isEnabled = item.enabled
            if item.needsDownload {
                menuItem.image = NSImage(systemSymbolName: "arrow.down.circle", accessibilityDescription: String(localized: "需要下载"))
            }
            menuItem.setAccessibilityLabel(item.needsDownload ? "\(item.code)，\(item.note)，\(String(localized: "需要下载"))"
                                                              : "\(item.code)，\(item.note)")
            menu.addItem(menuItem)
        }
        let y = view.isFlipped ? view.bounds.height + 4 : -4
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: y), in: view)
    }
}

/// 记下 SwiftUI 按钮背后的 NSView，弹出菜单时用它定位
struct MenuAnchor: NSViewRepresentable {
    final class Box { weak var view: NSView? }
    let box: Box

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        box.view = view
        return view
    }

    func updateNSView(_ nsView: NSView, context: Context) { box.view = nsView }
}

private final class ClosureMenuItem: NSMenuItem {
    private let handler: () -> Void

    init(title: String, handler: @escaping () -> Void) {
        self.handler = handler
        super.init(title: title, action: #selector(run), keyEquivalent: "")
        target = self
    }

    @available(*, unavailable)
    required init(coder: NSCoder) { fatalError() }

    @objc private func run() { handler() }
}
