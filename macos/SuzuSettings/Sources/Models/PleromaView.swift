import AppKit
import SwiftUI

// MARK: - 模型库与 Syzygy 组合推理
//
// 模型库（用户目录 pleroma/library.json）里的模型可以单独使用，也可以两个按权重组合打分（Syzygy）。
// 界面只负责选择与显示：清单、校验、写入与融合都在核心里（suzu_pleroma_*），输入法热更新，改完下一次按键生效。

struct PleromaModel: Decodable, Identifiable, Hashable {
    let id: String
    let title: String
    let note: String
    let role: String
    let available: Bool

    /// 通才可以单独使用；领域专家只在组合里用
    var isGeneralist: Bool { role != "expert" }
}

struct PleromaPreset: Decodable, Hashable {
    let title: String
    let a: String
    let b: String
    let weight_a: Double

    /// 清单里的标题形如“综合增强：PG200 20% + V2-pg 80%”，菜单里只显示冒号前的名字
    var name: String {
        if let r = title.range(of: "：") ?? title.range(of: ":") { return String(title[..<r.lowerBound]) }
        return title
    }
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
    private var modelA = ""
    private var modelB = ""
    private var modelSingle = ""
    private var timer: Timer?

    init(userDataDir: URL = SettingsBridge.defaultUserDataDir) {
        self.userDataDir = userDataDir
    }

    var availableModels: [PleromaModel] { models.filter(\.available) }
    var canFuse: Bool { availableModels.count >= 2 }
    var isSyzygy: Bool { enabled && mode == "fused" }
    var isLibrarySingle: Bool { enabled && mode == "single" && !idSingle.isEmpty }
    var availablePresets: [PleromaPreset] {
        let ids = Set(availableModels.map(\.id))
        return presets.filter { ids.contains($0.a) && ids.contains($0.b) }
    }

    /// 当前组合正好是某个预设时返回它的下标
    var currentPreset: Int? {
        availablePresets.firstIndex { $0.a == idA && $0.b == idB && abs($0.weight_a - weightA) < 0.005 }
    }

    func title(of id: String) -> String {
        models.first { $0.id == id }?.title ?? id
    }

    func startWatching() {
        refresh()
        timer?.invalidate()
        // 加载状态由输入法写入，页面打开时每秒看一次
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in self?.refreshStatus() }
    }

    func stopWatching() {
        timer?.invalidate()
        timer = nil
    }

    func refresh() {
        if let lib: PleromaLibrary = call({ suzu_pleroma_library_json($0, &$1) }) {
            models = lib.models
            presets = lib.presets
            libraryDir = lib.dir
        }
        refreshStatus(full: true)
    }

    private func refreshStatus(full: Bool = false) {
        guard let sel: PleromaSelection = call({ suzu_pleroma_read_json($0, &$1) }) else { return }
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

    /// 切到 Syzygy。第一次用时默认取前两个可用的模型，各占一半
    func useSyzygy() {
        guard canFuse else {
            error = String(localized: "模型库里可用的模型不足两个，无法组合。")
            return
        }
        var changes: [String: Any] = ["enabled": true, "mode": "fused"]
        let avail = availableModels
        let ids = Set(avail.map(\.id))
        var a = idA, b = idB
        if !ids.contains(a), let first = avail.first?.id { a = first; changes["id_a"] = a }
        if !ids.contains(b) || b == a, let second = avail.first(where: { $0.id != a })?.id { changes["id_b"] = second }
        if idA.isEmpty && idB.isEmpty { changes["weight_a"] = 0.5 }
        write(changes)
    }

    /// 单独使用模型库里的一个模型
    func useSingle(_ id: String) {
        write(["enabled": true, "mode": "single", "id_single": id])
    }

    /// 改用“模型”页下载的模型：模型库这边停用，记住单模型模式
    func yieldToCatalog() {
        write(["enabled": false, "mode": "single", "id_single": ""])
    }

    /// 回到单模型模式：上次用的是模型库里的模型就接着用它，否则交给下载的模型
    /// - Returns: 是否已由模型库接管
    @discardableResult
    func resumeSingle() -> Bool {
        if !idSingle.isEmpty, availableModels.contains(where: { $0.id == idSingle }) {
            write(["enabled": true, "mode": "single"])
            return true
        }
        write(["enabled": false, "mode": "single"])
        return false
    }

    func turnOff() {
        write(["enabled": false])
    }

    func setModelA(_ id: String) {
        var changes: [String: Any] = ["id_a": id]
        if id == idB, !idA.isEmpty { changes["id_b"] = idA }   // 两边选成同一个时互换
        write(changes)
    }

    func setModelB(_ id: String) {
        var changes: [String: Any] = ["id_b": id]
        if id == idA, !idB.isEmpty { changes["id_a"] = idB }
        write(changes)
    }

    func commitWeight() {
        weightA = min(1, max(0, (weightA * 100).rounded() / 100))
        write(["weight_a": weightA])
    }

    func apply(_ p: PleromaPreset) {
        weightA = p.weight_a
        write(["enabled": true, "mode": "fused", "id_a": p.a, "id_b": p.b, "weight_a": p.weight_a])
    }

    func revealLibrary() {
        let url = URL(fileURLWithPath: libraryDir, isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        NSWorkspace.shared.open(url)
    }

    private func write(_ changes: [String: Any]) {
        error = nil
        guard let data = try? JSONSerialization.data(withJSONObject: changes, options: [.sortedKeys]),
              let body = String(data: data, encoding: .utf8) else { return }
        var errPtr: UnsafeMutablePointer<CChar>?
        let status = userDataDir.path.withCString { dir in body.withCString { suzu_pleroma_write_json(dir, $0, &errPtr) } }
        defer { if let errPtr { suzu_string_free(errPtr) } }
        if status != SUZU_OK {
            if let errPtr, let d = String(cString: errPtr).data(using: .utf8),
               let dict = try? JSONDecoder().decode([String: String].self, from: d) {
                error = dict.values.sorted().joined(separator: "，")
            } else {
                error = String(localized: "保存失败")
            }
        }
        // 输入法收到通知后立即重读设置文件
        SettingsBridge.notifySettingsChanged()
        refreshStatus()
    }

    private func call<T: Decodable>(_ f: (UnsafePointer<CChar>, inout UnsafeMutablePointer<CChar>?) -> SuzuStatus) -> T? {
        var ptr: UnsafeMutablePointer<CChar>?
        let status = userDataDir.path.withCString { f($0, &ptr) }
        guard status == SUZU_OK, let ptr else { return nil }
        defer { suzu_string_free(ptr) }
        return try? JSONDecoder().decode(T.self, from: Data(String(cString: ptr).utf8))
    }
}

// MARK: - Syzygy 设置区

struct SyzygySection: View {
    @ObservedObject var store: PleromaStore

    static let colorA = Color.accentColor
    static let colorB = Color(nsColor: .systemOrange)

    var body: some View {
        Section {
            Picker("组合预设", selection: Binding(
                get: { store.currentPreset ?? -1 },
                set: { i in if i >= 0, i < store.availablePresets.count { store.apply(store.availablePresets[i]) } }
            )) {
                ForEach(Array(store.availablePresets.enumerated()), id: \.offset) { i, p in
                    Text(p.name).tag(i)
                }
                Text("自定义").tag(-1)
            }
            Picker("模型 A", selection: Binding(get: { store.idA }, set: { store.setModelA($0) })) {
                ForEach(store.availableModels) { Text($0.title).tag($0.id) }
            }
            Picker("模型 B", selection: Binding(get: { store.idB }, set: { store.setModelB($0) })) {
                ForEach(store.availableModels) { Text($0.title).tag($0.id) }
            }
            weightRow
            if !store.statusText.isEmpty {
                Label(store.statusText, systemImage: store.statusOK ? "checkmark.circle.fill" : "clock")
                    .foregroundStyle(store.statusOK ? Color(nsColor: .systemGreen) : .secondary)
            }
        } header: {
            HStack(spacing: 8) {
                Text("Syzygy 组合推理")
                ExperimentalBadge()
            }
        } footer: {
            Text("按设定的权重融合两个模型的评分。权重为 0% 的模型不参与计算。")
        }
    }

    private var weightRow: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 6) {
                Text("组合权重")
                Spacer(minLength: 12)
                Text("模型 A 占").foregroundStyle(.secondary)
                NumericField(title: String(localized: "模型 A 的权重"), value: (store.weightA * 100).rounded(),
                             range: 0...100, step: 1) { v in
                    store.weightA = v / 100
                    store.commitWeight()
                }
                Text("%").foregroundStyle(.secondary)
            }
            HStack(spacing: 12) {
                Text("\(store.title(of: store.idA)) \(Self.percent(store.weightA))%")
                    .foregroundStyle(Self.colorA)
                    .fontWeight(.medium)
                    .monospacedDigit()
                    .frame(minWidth: 96, alignment: .leading)
                WeightSlider(value: $store.weightA, colorA: Self.colorA, colorB: Self.colorB,
                             label: String(localized: "模型 A 的权重")) {
                    store.commitWeight()
                }
                Text("\(Self.percent(1 - store.weightA))% \(store.title(of: store.idB))")
                    .foregroundStyle(Self.colorB)
                    .fontWeight(.medium)
                    .monospacedDigit()
                    .frame(minWidth: 96, alignment: .trailing)
            }
        }
        .padding(.vertical, 4)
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
