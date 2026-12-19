import SwiftUI

/// “拼音方式”行：右侧下拉框选全拼或双拼，选了双拼时左侧再出一个下拉框选具体方案。
/// 设置值仍是一个字段（0 全拼，1 起为各双拼方案，顺序同核心 kSchemes）；拼写规则要重新部署才编译进方案，
/// 设置与已部署的方案不一致时提示重新部署。
struct ShuangpinRow: View {
    let field: SettingField
    @ObservedObject var store: SettingsStore
    /// 已部署（编译进 build/rime_ice.schema.yaml）的方案；读不到时为 nil，不提示
    @State private var compiled: Int?
    @State private var deployRequested = false
    /// 从双拼切回全拼再切回来时，恢复上次选的双拼方案
    @AppStorage("suzu.lastShuangpinScheme") private var lastScheme = 1

    private var options: [String] { field.options ?? [] }
    private var current: Int {
        min(max(Int(store.value(for: field).doubleValue.rounded()), 0), max(options.count - 1, 0))
    }
    private var pending: Bool { compiled.map { $0 != current } ?? false }

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            LabeledContent(field.label) {
                HStack(spacing: 8) {
                    if current > 0 {
                        Picker(String(localized: "双拼方案"), selection: Binding(
                            get: { current },
                            set: { set($0) }
                        )) {
                            ForEach(options.indices.dropFirst(), id: \.self) { i in
                                Text(options[i]).tag(i)
                            }
                        }
                        .labelsHidden()
                        .pickerStyle(.menu)
                        .fixedSize()
                    }
                    Picker(field.label, selection: Binding(
                        get: { current > 0 ? 1 : 0 },
                        set: { set($0 == 0 ? 0 : (options.indices.contains(lastScheme) && lastScheme > 0 ? lastScheme : 1)) }
                    )) {
                        Text("全拼").tag(0)
                        Text("双拼").tag(1)
                    }
                    .labelsHidden()
                    .pickerStyle(.menu)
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
                    Label(deployRequested ? String(localized: "正在重新部署…") : String(localized: "重新部署后生效"),
                          systemImage: "arrow.triangle.2.circlepath")
                        .font(.caption)
                        .foregroundStyle(.orange)
                    if !deployRequested {
                        Button(String(localized: "立即部署")) {
                            deployRequested = true
                            SettingsBridge.notifyDeploy()
                        }
                        .controlSize(.small)
                    }
                }
            }
        }
        .padding(.vertical, 2)
        // 部署由输入法进程完成：不一致时每 2 秒重读一次编译结果，一致后停止
        .task(id: current) {
            while !Task.isCancelled {
                compiled = Self.readCompiled(userDataDir: store.userDataDir)
                if !pending { deployRequested = false; break }
                try? await Task.sleep(nanoseconds: 2_000_000_000)
            }
        }
    }

    private var help: String {
        guard let helps = field.optionHelp, helps.indices.contains(current) else { return field.helpText }
        return helps[current]
    }

    private func set(_ v: Int) {
        // 切回全拼前记下当前方案：值可能来自旧版设置页、备份恢复或其他设备同步，不一定经过这里
        if v == 0, current > 0 { lastScheme = current }
        if v > 0 { lastScheme = v }
        deployRequested = false
        store.setNumber(field, Double(v))
    }

    /// 读已部署方案里的 suzu_shuangpin/scheme（部署时由设置补丁编译进去；没有这一项说明是全拼）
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
