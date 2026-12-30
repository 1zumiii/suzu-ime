import SwiftUI

/// 拼音方式的读写，设置页与引导页共用。设置值是一个字段：0 全拼，1 起为各双拼方案，顺序同核心 kSchemes
extension SettingsStore {
    private static let lastSchemeKey = "suzu.lastShuangpinScheme"

    var shuangpinField: SettingField? { fields.first { $0.key == SettingField.shuangpinKey } }

    func shuangpinScheme(_ field: SettingField) -> Int {
        min(max(Int(value(for: field).doubleValue.rounded()), 0), max((field.options ?? []).count - 1, 0))
    }

    func setShuangpinScheme(_ field: SettingField, _ v: Int) {
        // 切回全拼前记下当前方案：值可能来自旧版设置页、备份恢复或其他设备同步，不一定经过这里
        let current = shuangpinScheme(field)
        if v > 0 || current > 0 { UserDefaults.standard.set(v > 0 ? v : current, forKey: Self.lastSchemeKey) }
        setNumber(field, Double(v))
    }

    /// 在全拼与双拼之间切换。切回双拼时恢复上次选的方案
    func useShuangpin(_ field: SettingField, _ on: Bool) {
        guard on != (shuangpinScheme(field) > 0) else { return }
        let last = UserDefaults.standard.integer(forKey: Self.lastSchemeKey)
        setShuangpinScheme(field, !on ? 0 : (last > 0 && (field.options ?? []).indices.contains(last) ? last : 1))
    }
}

/// “拼音方式”行：右侧下拉框选全拼或双拼，选了双拼时左侧再出一个下拉框选具体方案。
/// 设置值仍是一个字段（0 全拼，1 起为各双拼方案，顺序同核心 kSchemes）；保存后输入法在后台换上新的拼写规则，
/// 还没换好时显示“正在切换方案”。
struct ShuangpinRow: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore
    /// 输入法正在用的方案（它换好后写进 build/rime_ice.schema.yaml）；读不到时为 nil，不提示
    @State private var compiled: Int?

    private var options: [String] { field.options ?? [] }
    private var current: Int { store.shuangpinScheme(field) }
    private var pending: Bool { compiled.map { $0 != current } ?? false }

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(field.label) {
                HStack(spacing: 8) {
                    if current > 0 {
                        Picker(String(localized: "双拼方案"), selection: Binding(
                            get: { current },
                            set: { store.setShuangpinScheme(field, $0) }
                        )) {
                            ForEach(options.indices.dropFirst(), id: \.self) { i in
                                Text(options[i]).tag(i)
                            }
                        }
                        .labelsHidden()
                        .pickerStyle(.menu)
                        .buttonStyle(.borderless)
                        .fixedSize()
                    }
                    Picker(field.label, selection: Binding(
                        get: { current > 0 ? 1 : 0 },
                        set: { store.useShuangpin(field, $0 == 1) }
                    )) {
                        Text("全拼").tag(0)
                        Text("双拼").tag(1)
                    }
                    .labelsHidden()
                    .pickerStyle(.menu)
                    .buttonStyle(.borderless)
                    .fixedSize()
                }
            }
            if !help.isEmpty {
                Text(help)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if pending {
                // 提示放在右侧，对齐上方的下拉框
                HStack(spacing: 8) {
                    Spacer(minLength: 0)
                    Label(String(localized: "正在切换方案…"), systemImage: "arrow.triangle.2.circlepath")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }
        }
        .padding(.vertical, 2)
        // 由输入法进程换上：不一致时隔一会儿重读一次，一致后停止
        .task(id: current) {
            while !Task.isCancelled {
                compiled = Self.readCompiled(userDataDir: store.userDataDir)
                if !pending { break }
                try? await Task.sleep(for: .milliseconds(300))
            }
        }
    }

    private var help: String {
        guard let helps = field.optionHelp, helps.indices.contains(current) else { return field.helpText }
        return helps[current]
    }

    /// 读正在用的方案里的 suzu_shuangpin/scheme（来自设置补丁；没有这一项说明是全拼）
    static func readCompiled(userDataDir: URL) -> Int? {
        let url = userDataDir.appendingPathComponent("build/rime_ice.schema.yaml")
        guard let text = try? String(contentsOf: url, encoding: .utf8) else { return nil }
        guard let block = text.range(of: "\nsuzu_shuangpin:\n") else { return 0 }
        for line in text[block.upperBound...].split(separator: "\n", omittingEmptySubsequences: false) {
            guard line.hasPrefix("  ") else { break }
            let t = line.trimmingCharacters(in: .whitespaces)
            if t.hasPrefix("scheme:") { return Int(t.dropFirst("scheme:".count).trimmingCharacters(in: .whitespaces)) }
        }
        return 0
    }
}
