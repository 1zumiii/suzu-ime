import SwiftUI

/// 输入方式：三选一
enum InputMode { case fullPinyin, shuangpin, code }

/// 输入方式的读写，设置页与引导页共用。背后是两个字段：双拼方案（0 全拼，1 起为各双拼方案，顺序同核心 kSchemes）
/// 与形码方案（标识，空为不用）。选形码时双拼方案不动
extension SettingsStore {
    private static let lastSchemeKey = "suzu.lastShuangpinScheme"
    private static let lastCodeKey = "suzu.lastCodeScheme"

    var shuangpinField: SettingField? { fields.first { $0.key == SettingField.shuangpinKey } }
    /// 没有装形码方案时为 nil
    var codeField: SettingField? { fields.first { $0.key == SettingField.codeSchemeKey } }

    var inputMode: InputMode {
        if let codeField, optionIndex(codeField) > 0 { return .code }
        if let shuangpinField, shuangpinScheme(shuangpinField) > 0 { return .shuangpin }
        return .fullPinyin
    }

    /// 恢复这种方式上次用的方案
    func setInputMode(_ mode: InputMode) {
        guard mode != inputMode, mode != .code || codeField != nil else { return }
        if let codeField {
            let current = optionIndex(codeField)
            if current > 0 { UserDefaults.standard.set(value(for: codeField).stringValue, forKey: Self.lastCodeKey) }
            let last = UserDefaults.standard.string(forKey: Self.lastCodeKey).flatMap { codeField.values?.firstIndex(of: $0) } ?? 1
            setOption(codeField, mode == .code ? max(last, 1) : 0)
        }
        if mode != .code, let shuangpinField { useShuangpin(shuangpinField, mode == .shuangpin) }
    }

    /// 只对某一种方式有用的项，选了它才列出；形码方案在“输入方式”里选，不单独成行
    func showsInMode(_ field: SettingField) -> Bool {
        if field.key == SettingField.codeSchemeKey { return shuangpinField == nil }
        if field.key == SettingField.shuangpinRawPreeditKey { return inputMode == .shuangpin }
        if field.key.hasPrefix(SettingField.codePrefix) { return inputMode == .code }
        return true
    }

    func shuangpinScheme(_ field: SettingField) -> Int {
        optionIndex(field)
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

/// 第二级下拉框：当前方式的各个方案
struct InputSchemePicker: View {
    @ObservedObject var store: SettingsStore

    var body: some View {
        let mode = store.inputMode
        if mode != .fullPinyin, let field = mode == .code ? store.codeField : store.shuangpinField {
            let options = field.options ?? []
            Picker(mode == .code ? String(localized: "形码方案") : String(localized: "双拼方案"), selection: Binding(
                get: { store.optionIndex(field) },
                set: { mode == .code ? store.setOption(field, $0) : store.setShuangpinScheme(field, $0) }
            )) {
                ForEach(options.indices.dropFirst(), id: \.self) { i in
                    Text(options[i]).tag(i)
                }
            }
            .labelsHidden()
            .pickerStyle(.menu)
            .fixedSize()
        }
    }
}

/// “输入方式”行：右侧下拉框选全拼、双拼或形码，选了后两种时左侧再出一个下拉框选具体方案。
/// 保存后输入法在后台换上新的拼写规则，还没换好时显示“正在切换方案”。
struct ShuangpinRow: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore
    /// 输入法正在用的方案（它换好后写进 build/rime_ice.schema.yaml）；读不到时为 nil，不提示
    @State private var compiled: Schemes?

    struct Schemes: Equatable {
        var shuangpin = 0
        var code = ""
    }

    private var current: Schemes {
        Schemes(shuangpin: store.shuangpinScheme(field), code: store.codeField.map { store.value(for: $0).stringValue } ?? "")
    }
    private var pending: Bool { compiled.map { $0 != current } ?? false }

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(field.label) {
                HStack(spacing: 8) {
                    InputSchemePicker(store: store)
                        .buttonStyle(.borderless)
                    Picker(field.label, selection: Binding(
                        get: { store.inputMode },
                        set: { store.setInputMode($0) }
                    )) {
                        Text("全拼").tag(InputMode.fullPinyin)
                        Text("双拼").tag(InputMode.shuangpin)
                        if store.codeField != nil { Text("形码").tag(InputMode.code) }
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
        if store.inputMode == .code { return store.codeField?.helpText ?? "" }
        guard let helps = field.optionHelp, helps.indices.contains(current.shuangpin) else { return field.helpText }
        return helps[current.shuangpin]
    }

    /// 读正在用的方案里的 suzu_shuangpin/scheme 与 suzu_table/scheme（来自设置补丁；没有说明是全拼、不用形码）
    static func readCompiled(userDataDir: URL) -> Schemes? {
        let url = userDataDir.appendingPathComponent("build/rime_ice.schema.yaml")
        guard let text = try? String(contentsOf: url, encoding: .utf8) else { return nil }
        return Schemes(shuangpin: Int(scheme(in: text, section: "suzu_shuangpin")) ?? 0, code: scheme(in: text, section: "suzu_table"))
    }

    private static func scheme(in text: String, section: String) -> String {
        guard let block = text.range(of: "\n\(section):\n") else { return "" }
        for line in text[block.upperBound...].split(separator: "\n", omittingEmptySubsequences: false) {
            guard line.hasPrefix("  ") else { break }
            let t = line.trimmingCharacters(in: .whitespaces)
            if t.hasPrefix("scheme:") {
                return t.dropFirst("scheme:".count).trimmingCharacters(in: CharacterSet(charactersIn: " \"'"))
            }
        }
        return ""
    }
}
