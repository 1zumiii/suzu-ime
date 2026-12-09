import AppKit
import SwiftUI

// MARK: - 组合推理（Pleroma 预览）
//
// 两个模型按权重组合打分。界面只负责选择与显示：模型库清单、校验、写入与融合都在核心里
// （suzu_pleroma_*），输入法热更新，改完下一次按键生效。

struct PleromaModel: Decodable, Identifiable, Hashable {
    let id: String
    let title: String
    let note: String
    let available: Bool
}

struct PleromaPreset: Decodable, Hashable {
    let title: String
    let a: String
    let b: String
    let weight_a: Double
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
    let status: PleromaStatus?
}

final class PleromaStore: ObservableObject {
    @Published private(set) var models: [PleromaModel] = []
    @Published private(set) var presets: [PleromaPreset] = []
    @Published private(set) var libraryDir = ""
    @Published private(set) var libraryMissing = false
    @Published private(set) var enabled = false
    @Published private(set) var idA = ""
    @Published private(set) var idB = ""
    /// 模型 A 的权重（0~1），滑块拖动时先改这里，松手再写入
    @Published var weightA = 0.5
    @Published private(set) var statusText = ""
    @Published private(set) var statusOK = false
    @Published private(set) var error: String?

    private let userDataDir: URL
    private var modelA = ""
    private var modelB = ""
    private var timer: Timer?

    init(userDataDir: URL = SettingsBridge.defaultUserDataDir) {
        self.userDataDir = userDataDir
    }

    var availableModels: [PleromaModel] { models.filter(\.available) }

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
            libraryMissing = lib.error != nil || lib.models.isEmpty
        }
        refreshStatus(full: true)
    }

    private func refreshStatus(full: Bool = false) {
        guard let sel: PleromaSelection = call({ suzu_pleroma_read_json($0, &$1) }) else { return }
        enabled = sel.enabled
        idA = sel.id_a
        idB = sel.id_b
        modelA = sel.model_a
        modelB = sel.model_b
        if full { weightA = sel.weight_a }
        updateStatusText(sel.status)
    }

    private func updateStatusText(_ s: PleromaStatus?) {
        guard enabled else {
            statusText = String(localized: "未开启，使用上方选中的模型")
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
        switch s.state {
        case "loading":
            statusText = String(localized: "正在加载")
            statusOK = false
        case "ready":
            if let l = s.loaded, l.mode == "fused", l.model == modelA, l.model_b == modelB {
                statusText = String(localized: "已加载两个模型")
                statusOK = true
            } else if let l = s.loaded, l.mode == "single", weightA <= 0 || weightA >= 1 {
                statusText = String(localized: "已加载 1 个模型，权重为 0% 的模型不参与计算")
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

    func setEnabled(_ on: Bool) {
        var changes: [String: Any] = ["enabled": on]
        if on {
            // 第一次开启：默认用模型库里前两个可用的模型，各占一半
            let avail = availableModels
            if idA.isEmpty, let a = avail.first { changes["id_a"] = a.id }
            if idB.isEmpty, let b = avail.first(where: { $0.id != (changes["id_a"] as? String ?? idA) }) { changes["id_b"] = b.id }
            if idA.isEmpty && idB.isEmpty { changes["weight_a"] = 0.5 }
        }
        write(changes)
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
        weightA = (weightA * 100).rounded() / 100
        write(["weight_a": weightA])
    }

    func apply(_ p: PleromaPreset) {
        weightA = p.weight_a
        write(["enabled": true, "id_a": p.a, "id_b": p.b, "weight_a": p.weight_a])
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

struct PleromaSection: View {
    @ObservedObject var store: PleromaStore
    @State private var percentText = ""

    var body: some View {
        Section {
            Toggle("同时使用两个模型", isOn: Binding(get: { store.enabled }, set: { store.setEnabled($0) }))
                .disabled(store.libraryMissing)
            if store.libraryMissing {
                HStack {
                    Text("模型库是空的。把模型、词表与 library.json 放进模型库文件夹后再开启。")
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                    Spacer()
                    Button("打开文件夹") { store.revealLibrary() }
                }
            }
            if store.enabled {
                Picker("模型 A", selection: Binding(get: { store.idA }, set: { store.setModelA($0) })) {
                    ForEach(store.availableModels) { Text($0.title).tag($0.id) }
                }
                Picker("模型 B", selection: Binding(get: { store.idB }, set: { store.setModelB($0) })) {
                    ForEach(store.availableModels) { Text($0.title).tag($0.id) }
                }
                weightRow
                if !store.presets.isEmpty {
                    Menu("推荐组合") {
                        ForEach(store.presets, id: \.self) { p in
                            Button(p.title) { store.apply(p) }
                        }
                    }
                    .fixedSize()
                }
                Label(store.statusText, systemImage: store.statusOK ? "checkmark.circle.fill" : "clock")
                    .foregroundStyle(store.statusOK ? Color(nsColor: .systemGreen) : .secondary)
            }
            if let error = store.error {
                Label(error, systemImage: "exclamationmark.triangle")
                    .foregroundStyle(Color(nsColor: .systemRed))
            }
        } header: {
            Text("组合推理（预览）")
        } footer: {
            Text("两个模型各自给候选打分，按权重相加后排序。权重为 0% 的模型不参与计算。关闭后回到上方选中的模型。")
        }
        .onAppear {
            store.startWatching()
            percentText = Self.percent(store.weightA)
        }
        .onDisappear { store.stopWatching() }
        .onChange(of: store.weightA) { _, v in percentText = Self.percent(v) }
    }

    private var weightRow: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 10) {
                Text("\(store.title(of: store.idA)) \(Self.percent(store.weightA))%")
                    .monospacedDigit()
                    .frame(minWidth: 110, alignment: .leading)
                Slider(value: $store.weightA, in: 0...1, step: 0.05) { editing in
                    if !editing { store.commitWeight() }
                }
                .accessibilityLabel("模型 A 的权重")
                Text("\(Self.percent(1 - store.weightA))% \(store.title(of: store.idB))")
                    .monospacedDigit()
                    .frame(minWidth: 110, alignment: .trailing)
            }
            HStack(spacing: 6) {
                Text("模型 A 占")
                TextField("0~100", text: $percentText)
                    .frame(width: 56)
                    .multilineTextAlignment(.trailing)
                    .onSubmit { commitPercent() }
                Text("%，两者合计 100%")
                    .foregroundStyle(.secondary)
            }
            .font(.callout)
        }
    }

    private func commitPercent() {
        guard let v = Double(percentText.trimmingCharacters(in: .whitespaces)), v >= 0, v <= 100 else {
            percentText = Self.percent(store.weightA)
            return
        }
        store.weightA = v / 100
        store.commitWeight()
    }

    static func percent(_ w: Double) -> String { String(Int((w * 100).rounded())) }
}
