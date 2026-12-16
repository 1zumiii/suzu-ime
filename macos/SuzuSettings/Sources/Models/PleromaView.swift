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
    let presets: [PleromaPreset]
    let error: String?
}

private struct PleromaLoaded: Decodable {
    let mode: String
    let model: String
    let model_b: String?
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
    let status: PleromaStatus?
}

@MainActor
final class PleromaStore: ObservableObject {
    @Published private(set) var models: [PleromaModel] = []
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
    @Published private(set) var error: String?

    private let userDataDir: URL
    private let catalogPath = Bundle.main.path(forResource: "pleroma", ofType: "json") ?? ""
    private var modelsPath: String { ModelLibrary(userDataDir: userDataDir).root.path }
    var downloads: PleromaDownloads {
        PleromaDownloads(directory: userDataDir.appendingPathComponent("pleroma", isDirectory: true))
    }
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

    /// 组合的下载已开始（ModelStore 只负责下载和进度）
    func expectDownload(for combination: PleromaCombination) {
        awaitingDownload = combination
    }

    /// 组合的下载结束。只有等待的仍是这个组合时才启用；改过选择则只刷新模型库，已下载的文件留下
    func downloadFinished(for combination: PleromaCombination, succeeded: Bool) {
        refresh()
        guard awaitingDownload == combination else { return }
        awaitingDownload = nil
        if succeeded { apply(combination) }
    }

    /// 写入了别的选择：等待下载的组合作废
    func supersedePendingDownload() {
        awaitingDownload = nil
    }

    func uses(_ id: String) -> Bool {
        (isSyzygy && (idA == id || idB == id)) || (isLibrarySingle && idSingle == id)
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
        if full { weightA = sel.weight_a }
        updateStatusText(sel.status)
    }

    private func updateStatusText(_ s: PleromaStatus?) {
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
            if let l = s.loaded, mode == "fused", l.mode == "fused", l.model == modelA, l.model_b == modelB {
                statusText = String(localized: "已加载两个模型")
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

    func apply(_ pair: PleromaCombination) {
        supersedePendingDownload()
        var changes: [String: Any] = ["enabled": true, "mode": "fused", "weight_a": pair.weightA]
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
        }) else { return }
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

/// 推理模式切换胶囊：单模型时保持清爽的 macOS 原生质感，联合推理时带双环标识与柔和星曜微光
struct InferenceModeSwitch: View {
    @Binding var mode: InferenceMode
    var disabled: Bool = false
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        HStack(spacing: 2) {
            segmentButton(title: String(localized: "单模型"), target: .single, showsGlyph: false)
            segmentButton(title: String(localized: "联合推理"), target: .syzygy, showsGlyph: true)
        }
        .padding(3)
        .background(
            Capsule()
                .fill(scheme == .dark ? Color.white.opacity(0.08) : Color.black.opacity(0.055))
                .overlay(
                    Capsule()
                        .strokeBorder(
                            scheme == .dark ? Color.white.opacity(0.12) : Color.black.opacity(0.08),
                            lineWidth: 0.75
                        )
                )
        )
        .opacity(disabled ? 0.5 : 1)
        .disabled(disabled)
    }

    private func segmentButton(title: String, target: InferenceMode, showsGlyph: Bool) -> some View {
        let selected = mode == target
        let isSyzygySelected = selected && target == .syzygy
        let fg: Color = {
            if isSyzygySelected { return .white }
            if selected { return scheme == .dark ? .white : .primary }
            return .secondary
        }()

        return Button {
            guard !disabled, mode != target else { return }
            withAnimation(.easeInOut(duration: 0.18)) {
                mode = target
            }
        } label: {
            HStack(spacing: 5) {
                if showsGlyph {
                    SyzygyRingsGlyph(color: fg, size: 14)
                }
                Text(title)
                    .font(.system(size: 12.5, weight: selected ? .semibold : .regular))
                    .foregroundStyle(fg)
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 5)
            .background {
                if isSyzygySelected {
                    Capsule()
                        .fill(
                            LinearGradient(
                                colors: [
                                    Color.accentColor,
                                    Color.accentColor.opacity(0.82),
                                ],
                                startPoint: .top,
                                endPoint: .bottom
                            )
                        )
                        .overlay(
                            Capsule()
                                .strokeBorder(Color.white.opacity(0.38), lineWidth: 0.8)
                        )
                        .shadow(color: Color.accentColor.opacity(scheme == .dark ? 0.45 : 0.30), radius: 5, y: 1)
                } else if selected {
                    Capsule()
                        .fill(scheme == .dark ? Color.white.opacity(0.16) : Color.white)
                        .shadow(color: Color.black.opacity(scheme == .dark ? 0.25 : 0.10), radius: 2, y: 1)
                }
            }
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
    }
}

/// Syzygy 联合推理模式底纹（精密星图）：紫色双极微光 + 极淡星图点阵 + 两条克制细扫弧
struct PleromaMacBackdrop: View {
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        Canvas { ctx, size in
            let w = size.width
            let h = size.height
            let full = CGRect(origin: .zero, size: size)
            let isDark = scheme == .dark

            // 0. 浅色模式下铺一层极淡的冷紫底晕，避免纯白底吃掉星图纵深感
            if !isDark {
                ctx.fill(
                    Path(full),
                    with: .color(Color(red: 0.45, green: 0.31, blue: 0.85).opacity(0.035))
                )
            }

            // 1. 角落星云紫 / 靛蓝双极弥散微光
            let topGlow = isDark
                ? Color(red: 0.61, green: 0.48, blue: 0.97).opacity(0.14)
                : Color(red: 0.45, green: 0.31, blue: 0.85).opacity(0.16)
            let bottomGlow = isDark
                ? Color(red: 0.39, green: 0.40, blue: 0.95).opacity(0.11)
                : Color(red: 0.39, green: 0.40, blue: 0.95).opacity(0.13)

            ctx.fill(
                Path(full),
                with: .radialGradient(
                    Gradient(colors: [topGlow, topGlow.opacity(0)]),
                    center: CGPoint(x: w * 0.84, y: h * 0.14),
                    startRadius: 0,
                    endRadius: w * 0.62
                )
            )
            ctx.fill(
                Path(full),
                with: .radialGradient(
                    Gradient(colors: [bottomGlow, bottomGlow.opacity(0)]),
                    center: CGPoint(x: w * 0.14, y: h * 0.88),
                    startRadius: 0,
                    endRadius: w * 0.56
                )
            )

            // 2. 极淡紫色微点阵（精密星图）
            let dotColor = isDark
                ? Color(red: 0.73, green: 0.63, blue: 1.0).opacity(0.11)
                : Color(red: 0.45, green: 0.31, blue: 0.85).opacity(0.155)
            let step: CGFloat = 18
            let radius: CGFloat = 0.9
            var dots = Path()
            var x: CGFloat = 10
            while x < w {
                var y: CGFloat = 10
                while y < h {
                    dots.addEllipse(in: CGRect(x: x - radius, y: y - radius, width: radius * 2, height: radius * 2))
                    y += step
                }
                x += step
            }
            ctx.fill(dots, with: .color(dotColor))

            // 3. 两条克制紫色细扫弧
            let arcColor = isDark
                ? Color(red: 0.73, green: 0.63, blue: 1.0)
                : Color(red: 0.45, green: 0.31, blue: 0.85)
            let arcs: [(CGPoint, CGFloat, Double, CGFloat)] = [
                (CGPoint(x: w * 0.86, y: h * 0.14), w * 0.50, isDark ? 0.18 : 0.21, 1.0),
                (CGPoint(x: w * 0.05, y: h * 0.95), w * 0.58, isDark ? 0.13 : 0.16, 1.0),
            ]
            for (c, r, alpha, lw) in arcs {
                let rect = CGRect(x: c.x - r, y: c.y - r, width: r * 2, height: r * 2)
                ctx.stroke(Path(ellipseIn: rect), with: .color(arcColor.opacity(alpha)), lineWidth: lw)
            }
        }
    }
}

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
    var cornerRadius: CGFloat = 10
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        Canvas { ctx, size in
            let w = size.width
            let h = size.height
            let rect = CGRect(origin: .zero, size: size)
            let clipPath = Path(roundedRect: rect, cornerRadius: cornerRadius)
            let isDark = scheme == .dark

            ctx.drawLayer { layer in
                layer.clip(to: clipPath)

                // 1. 轻盈半透明微渐变（融入外层 grouped Section 卡片，深色不再压出死黑块）
                let bgStops: [Gradient.Stop] = isDark
                    ? [
                        .init(color: Color(red: 0.52, green: 0.44, blue: 0.90).opacity(0.09), location: 0.0),
                        .init(color: Color.white.opacity(0.015), location: 0.55),
                        .init(color: Color(red: 0.38, green: 0.46, blue: 0.92).opacity(0.06), location: 1.0),
                    ]
                    : [
                        .init(color: Color(red: 0.960, green: 0.973, blue: 0.996).opacity(0.75), location: 0.0),
                        .init(color: Color(red: 0.922, green: 0.945, blue: 0.988).opacity(0.55), location: 0.55),
                        .init(color: Color(red: 0.892, green: 0.924, blue: 0.980).opacity(0.70), location: 1.0),
                    ]
                layer.fill(
                    Path(rect),
                    with: .linearGradient(
                        Gradient(stops: bgStops),
                        startPoint: .zero,
                        endPoint: CGPoint(x: w * 0.25, y: h)
                    )
                )

                // 三个圆精确共点于交汇点 F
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
                                .init(color: Color.accentColor.opacity(0.14), location: 0.48),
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
                                .init(color: Color.accentColor.opacity(0.14), location: 0.46),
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
                let backMid = isDark ? Color.white.opacity(0.24) : Color.accentColor.opacity(0.28)
                let backTail = isDark ? Color.white.opacity(0.10) : Color.accentColor.opacity(0.12)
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
                let rimMid = isDark ? Color.white.opacity(0.36) : Color.accentColor.opacity(0.36)
                let rimTail = isDark ? Color.white.opacity(0.12) : Color.accentColor.opacity(0.14)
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

// MARK: - Syzygy 设置区

struct SyzygySection: View {
    @ObservedObject var store: PleromaStore
    let choose: (PleromaCombination) -> Void
    @State private var showWeightPopover = false
    @Environment(\.colorScheme) private var scheme

    static let colorA = Color.accentColor
    static let colorB = Color.secondary.opacity(0.25)

    private var trayBg: Color {
        scheme == .dark ? Color.white.opacity(0.05) : Color.white.opacity(0.65)
    }

    private var trayBorder: Color {
        scheme == .dark ? Color.white.opacity(0.09) : Color.black.opacity(0.08)
    }

    private var chipBg: Color {
        scheme == .dark ? Color.white.opacity(0.08) : Color.black.opacity(0.05)
    }

    var body: some View {
        let combination = store.combination
        let idA = combination?.a ?? store.idA
        let idB = combination?.b ?? store.idB
        let weight = combination?.weightA ?? store.weightA
        Section {
            VStack(alignment: .leading, spacing: 14) {
                // 顶部：Syzygy 双环标识 + 副标题
                HStack(spacing: 8) {
                    SyzygyRingsGlyph(color: .accentColor, size: 20)
                    Text("Syzygy 联合推理 · 实验性")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                }

                Menu {
                    ForEach(store.presets, id: \.self) { p in
                        let missing = store.missingModels(for: p.combination)
                        Button {
                            choose(p.combination)
                        } label: {
                            choiceLabel(p.name, needsDownload: !missing.isEmpty, selected: p == store.currentPreset)
                        }
                        .disabled(missing.contains { !$0.canDownload })
                    }
                } label: {
                    HStack(spacing: 6) {
                        Text(store.currentPreset?.name ?? String(localized: "自定义"))
                            .font(.system(size: 24, weight: .bold))
                            .foregroundStyle(.primary)
                        Image(systemName: "chevron.down")
                            .font(.system(size: 13, weight: .semibold))
                            .foregroundStyle(.secondary)
                    }
                    .contentShape(Rectangle())
                }
                .menuStyle(.button)
                .buttonStyle(.plain)
                .menuIndicator(.hidden)
                .fixedSize()
                .disabled(store.presets.isEmpty)

                // 模型权重比例条
                VStack(spacing: 8) {
                    HStack {
                        Text("\(store.shortTitle(of: idA)) · \(Self.percent(weight))%")
                            .font(.subheadline)
                            .foregroundStyle(.primary.opacity(0.88))
                            .monospacedDigit()
                        Spacer()
                        Text("\(Self.percent(1 - weight))% · \(store.shortTitle(of: idB))")
                            .font(.subheadline)
                            .foregroundStyle(.primary.opacity(0.88))
                            .monospacedDigit()
                    }
                    GeometryReader { geo in
                        let w = max(geo.size.width, 1)
                        let fillW = max(min(CGFloat(weight) * w, w), 0)
                        ZStack(alignment: .leading) {
                            Capsule()
                                .fill(Self.colorB)
                            Capsule()
                                .fill(Self.colorA)
                                .frame(width: fillW)
                        }
                    }
                    .frame(height: 6)
                }

                // 底部紧凑三栏控制条：基础模型 / 协同模型 / 组合权重
                HStack(spacing: 0) {
                    modelSlotMenu(
                        title: String(localized: "基础模型"),
                        selectedId: idA,
                        onSelect: { id in
                            if let combination { choose(combination.replacing(.base, with: id)) }
                        }
                    ) {
                        BaseModelGlyph(color: .accentColor, size: 16)
                    }

                    slotDivider

                    modelSlotMenu(
                        title: String(localized: "协同模型"),
                        selectedId: idB,
                        onSelect: { id in
                            if let combination { choose(combination.replacing(.partner, with: id)) }
                        }
                    ) {
                        PartnerModelGlyph(color: .accentColor, size: 16)
                    }

                    slotDivider

                    weightControlSlot(weight)
                        .disabled(!store.isSyzygy)
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 9)
                .background(
                    RoundedRectangle(cornerRadius: 10)
                        .fill(trayBg)
                        .overlay(
                            RoundedRectangle(cornerRadius: 10)
                                .strokeBorder(trayBorder, lineWidth: 0.75)
                        )
                )
            }
            .padding(18)
            .background(SyzygyCardArt(cornerRadius: 10))
            .clipShape(RoundedRectangle(cornerRadius: 10))
            .listRowInsets(EdgeInsets(top: 0, leading: 0, bottom: 0, trailing: 0))
        } footer: {
            VStack(alignment: .leading, spacing: 6) {
                if !store.statusText.isEmpty {
                    Label(store.statusText, systemImage: store.statusOK ? "checkmark.circle.fill" : "clock")
                        .font(.callout)
                        .foregroundStyle(store.statusOK ? Color(nsColor: .systemGreen) : .secondary)
                }
                Text("按设定的权重融合两个模型的评分。权重为 0% 的模型不参与计算。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            .padding(.top, 4)
        }
    }

    private var slotDivider: some View {
        Rectangle()
            .fill(trayBorder)
            .frame(width: 1, height: 18)
            .padding(.horizontal, 10)
    }

    @ViewBuilder
    private func choiceLabel(_ title: String, needsDownload: Bool, selected: Bool) -> some View {
        if needsDownload {
            Label(title, systemImage: "arrow.down.circle")
                .labelStyle(.titleAndIcon)
                .accessibilityLabel(Text("\(title)，需要下载"))
        } else if selected {
            Label(title, systemImage: "checkmark")
                .labelStyle(.titleAndIcon)
        } else {
            Text(title)
        }
    }

    /// 下拉胶囊的固定宽度：三栏的胶囊对齐，名字长短不同也不挤压左侧标题
    private static let chipWidth: CGFloat = 108

    private func chip(_ text: String) -> some View {
        HStack(spacing: 4) {
            Text(text)
                .font(.callout.weight(.medium))
                .foregroundStyle(.primary)
                .monospacedDigit()
                .lineLimit(1)
                .truncationMode(.tail)
            Spacer(minLength: 0)
            Image(systemName: "chevron.down")
                .font(.system(size: 10, weight: .semibold))
                .foregroundStyle(.secondary)
        }
        .padding(.horizontal, 9)
        .padding(.vertical, 4)
        .frame(width: Self.chipWidth)
        .background(
            Capsule()
                .fill(chipBg)
                .overlay(Capsule().strokeBorder(trayBorder, lineWidth: 0.75))
        )
        .contentShape(Capsule())
    }

    /// 一栏：左侧图标和标题，右侧定宽胶囊，中间留空。放不下标题时只留图标。
    private func slot<Icon: View, Control: View>(
        title: String,
        @ViewBuilder icon: () -> Icon,
        @ViewBuilder control: () -> Control
    ) -> some View {
        let icon = icon()
        let control = control()
        return ViewThatFits(in: .horizontal) {
            HStack(spacing: 6) {
                icon
                Text(title)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .fixedSize()
                Spacer(minLength: 8)
                control
            }
            HStack(spacing: 6) {
                icon
                Spacer(minLength: 4)
                control
            }
            .help(title)
        }
        .frame(maxWidth: .infinity)
        .accessibilityElement(children: .contain)
        .accessibilityLabel(title)
    }

    private func modelSlotMenu<Icon: View>(
        title: String,
        selectedId: String,
        onSelect: @escaping (String) -> Void,
        @ViewBuilder icon: () -> Icon
    ) -> some View {
        slot(title: title, icon: icon) {
            ModelMenuButton(
                items: store.models.map { m in
                    ModelMenuButton.Item(id: m.id, code: m.shortTitle, note: m.pickerNote,
                                         selected: m.id == selectedId, needsDownload: !m.available,
                                         enabled: m.available || m.canDownload)
                },
                onSelect: onSelect
            ) {
                chip(store.shortTitle(of: selectedId))
            }
            .fixedSize()
            .disabled(store.combination == nil)
        }
    }

    private func weightControlSlot(_ weight: Double) -> some View {
        slot(title: String(localized: "组合权重")) {
            Image(systemName: "slider.horizontal.3")
                .font(.system(size: 13, weight: .medium))
                .foregroundStyle(Color.accentColor)
        } control: {
            Button {
                showWeightPopover.toggle()
            } label: {
                chip("\(Self.percent(weight))% : \(Self.percent(1 - weight))%")
            }
            .buttonStyle(.plain)
            .popover(isPresented: $showWeightPopover, arrowEdge: .bottom) {
                VStack(alignment: .leading, spacing: 10) {
                    Text("组合权重")
                        .font(.headline)
                    HStack {
                        Text("\(store.shortTitle(of: store.idA)) · \(Self.percent(store.weightA))%")
                            .font(.callout)
                            .monospacedDigit()
                        Spacer()
                        Text("\(Self.percent(1 - store.weightA))% · \(store.shortTitle(of: store.idB))")
                            .font(.callout)
                            .monospacedDigit()
                    }
                    WeightSlider(
                        value: $store.weightA,
                        colorA: Self.colorA,
                        colorB: Self.colorB,
                        label: String(localized: "基础模型的权重"),
                        step: 0.05
                    ) {
                        store.commitWeight()
                    }
                    .frame(width: 240)
                }
                .padding(16)
            }
        }
    }

    static func percent(_ w: Double) -> String { String(Int((w * 100).rounded())) }
}

/// 两端分色的权重滑块：滑块左侧是模型 A 的份额，右侧是模型 B 的份额。
/// 拖动时实时改值，松手后 commit；支持辅助功能的增减操作（每次 5%）。
struct WeightSlider: View {
    @Binding var value: Double
    let colorA: Color
    let colorB: Color
    let label: String
    var step = 0.01
    let commit: () -> Void

    private let thumb: CGFloat = 20
    private let track: CGFloat = 6

    var body: some View {
        GeometryReader { geo in
            let width = max(geo.size.width - thumb, 1)
            let x = CGFloat(min(max(value, 0), 1)) * width
            ZStack(alignment: .leading) {
                HStack(spacing: 0) {
                    Rectangle().fill(colorA).frame(width: x)
                    Rectangle().fill(colorB)
                }
                .frame(width: width, height: track)
                .clipShape(Capsule())
                .offset(x: thumb / 2)
                Circle()
                    .fill(Color.white)
                    .overlay(Circle().strokeBorder(Color.black.opacity(0.15), lineWidth: 0.5))
                    .shadow(color: .black.opacity(0.25), radius: 1.5, y: 0.5)
                    .frame(width: thumb, height: thumb)
                    .offset(x: x)
            }
            .frame(width: geo.size.width, height: geo.size.height)
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 0)
                    .onChanged { g in
                        let v = min(max((g.location.x - thumb / 2) / width, 0), 1)
                        value = (Double(v) / step).rounded() * step
                    }
                    .onEnded { _ in commit() }
            )
        }
        .frame(height: 24)
        .frame(minWidth: 120)
        .accessibilityElement()
        .accessibilityLabel(label)
        .accessibilityValue("\(Int((value * 100).rounded()))%")
        .accessibilityAdjustableAction { direction in
            switch direction {
            case .increment: value = min(1, value + 0.05)
            case .decrement: value = max(0, value - 0.05)
            @unknown default: return
            }
            commit()
        }
    }
}

/// 模型下拉菜单：代号在左，灰色说明在右，中间用右对齐制表位补齐，各行右端对齐。
/// SwiftUI 的 Menu 只能显示一行纯文字，这里直接弹出 NSMenu。
struct ModelMenuButton<Label: View>: View {
    struct Item {
        let id: String
        let code: String
        let note: String
        let selected: Bool
        let needsDownload: Bool
        let enabled: Bool
    }

    let items: [Item]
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
