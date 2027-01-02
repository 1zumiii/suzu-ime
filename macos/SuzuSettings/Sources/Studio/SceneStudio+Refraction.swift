import Foundation
import SwiftUI

/// 模型的透光材质：几种现成的，和各项数值。没写的取模型文件自带的值，再没有时取引擎的默认值
extension SceneModels {
    struct Glass {
        var transmits = false, textured = false
        var amount = 1.0, ior = 1.5, dispersion = 0.0, density = 0.6
        var tint = "#FFFFFF"
    }

    /// 读模型文件自带的透光属性，文件用不了时为 nil
    static func glass(_ data: Data) -> Glass? {
        var g = SuzuRenderModelGlass()
        guard data.withUnsafeBytes({ suzu_render_model_glass($0.bindMemory(to: UInt8.self).baseAddress, $0.count, &g) }) != 0 else { return nil }
        return Glass(transmits: g.transmits != 0, textured: g.textured != 0, amount: Double(g.amount), ior: Double(g.ior), dispersion: Double(g.dispersion), density: Double(g.density),
                     tint: String(format: "#%02X%02X%02X", Int(g.tint.0), Int(g.tint.1), Int(g.tint.2)))
    }

    @MainActor private static var known: [String: Glass] = [:]
    /// 场景目录或应用包里的一个模型。界面刷新时会反复问，读过的记着，文件变了再读
    @MainActor static func glass(file: String, userDataDir: URL) -> Glass {
        guard let url = SceneFiles.find(file, in: SceneFiles.directories(userDataDir)), let a = try? FileManager.default.attributesOfItem(atPath: url.path) else { return Glass() }
        let key = "\(url.path)|\(a[.size] ?? 0)|\(a[.modificationDate] ?? 0)"
        if let have = known[key] { return have }
        let read = SceneFiles.read(url, limit: SceneFiles.maxModelBytes).flatMap(glass) ?? Glass()
        known[key] = read
        return read
    }
}

extension SceneStudio {
    enum ClearPreset: String, CaseIterable {
        case own, gem, glass, ice, water

        /// 写进场景的各项。宝石留着模型自己的颜色
        var values: KeyValuePairs<String, SceneJSON> {
            switch self {
            case .own: [:]
            case .gem: ["ior": .number(1.75), "dispersion": .number(0.5), "density": .number(0.8)]
            case .glass: ["ior": .number(1.5), "dispersion": .number(0.15), "tint": .string("#E4F2EE"), "density": .number(0.15)]
            case .ice: ["ior": .number(1.31), "dispersion": .number(0.05), "tint": .string("#CFE8FB"), "density": .number(0.3)]
            case .water: ["ior": .number(1.33), "dispersion": .number(0.1), "tint": .string("#8FD3F2"), "density": .number(0.22)]
            }
        }
        var title: String {
            switch self {
            case .own: String(localized: "模型自带")
            case .gem: String(localized: "宝石")
            case .glass: String(localized: "玻璃")
            case .ice: String(localized: "冰")
            case .water: String(localized: "水")
            }
        }
    }

    var clearPart: Bool {
        get { part?.kind == .model && prop(["refract"]) != nil }
        set {
            guard newValue != clearPart else { return }
            setProp(["refract"], newValue ? .fields((modelGlass.transmits ? ClearPreset.own : .gem).values) : nil)
        }
    }
    /// 没写的各项实际取多少
    var modelGlass: SceneModels.Glass {
        guard let p = part, p.kind == .model, let file = scene?.string(p, "file") else { return .init() }
        return SceneModels.glass(file: file, userDataDir: store.userDataDir)
    }

    /// 与哪一种现成的完全相同，调过之后为 nil
    var clearPreset: ClearPreset? {
        get {
            guard let now = prop(["refract"]) else { return nil }
            return ClearPreset.allCases.first { SceneJSON.fields($0.values).sortedText == now.sortedText }
        }
        set { if clearPart, let newValue, newValue != clearPreset { setProp(["refract"], .fields(newValue.values)) } }
    }
}

private extension SceneJSON {
    /// 与写的先后无关，比较用
    var sortedText: String { fields.map { "\($0.key)=\($0.value.text(indented: false))" }.sorted().joined(separator: ",") }
}

extension AppearanceForm {
    @ViewBuilder var clearRows: some View {
        let own = studio.modelGlass
        let presets: [SceneStudio.ClearPreset] = [.gem, .glass, .ice, .water, .own]
        HStack(spacing: 4) {
            ForEach(presets, id: \.self) { p in
                let on = studio.clearPreset == p
                Button { studio.clearPreset = p } label: {
                    Text(p == .own ? String(localized: "自带") : p.title)
                        .font(.system(size: 11.5, weight: on ? .semibold : .regular))
                        .frame(maxWidth: .infinity, minHeight: 24)
                        .background(on ? AnyShapeStyle(SyzygyTheme.accent.opacity(0.22)) : AnyShapeStyle(StudioLook.field), in: RoundedRectangle(cornerRadius: 6))
                        .overlay(RoundedRectangle(cornerRadius: 6).strokeBorder(on ? AnyShapeStyle(SyzygyTheme.accent.opacity(0.55)) : AnyShapeStyle(StudioLook.line), lineWidth: 1))
                        .foregroundStyle(on ? Color.primary : Color.secondary)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
        propRow(String(localized: "透光度"), ["refract", "amount"], own.amount, 0...1, step: 1, unit: "%")
        propRow(String(localized: "折射率"), ["refract", "ior"], own.ior, 1...2.5, step: 0.01, unit: "")
        propRow(String(localized: "色散强度"), ["refract", "dispersion"], own.dispersion, 0...1, step: 1, unit: "%")
        propColor(String(localized: "颜色"), ["refract", "tint"], own.tint)
        propRow(String(localized: "颜色浓度"), ["refract", "density"], min(own.density, 4), 0...4, step: 5, unit: "%")
    }
}
