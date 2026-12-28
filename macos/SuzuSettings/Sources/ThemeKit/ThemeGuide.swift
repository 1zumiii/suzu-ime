import Foundation

/// 给 AI 看的说明。字段和操作直接取渲染核心与共享编辑核心的 README，不另写一份
enum ThemeGuide {
    static func text(_ topic: String) throws -> String {
        switch topic {
        case "features": return try file("theme-features")
        case "format": return "# 场景文件\n\n" + section(try file("theme-format"), from: "长度单位为 dp", to: "## 安装位置")
        case "edit": return section(try file("theme-edit"), from: "### 操作", to: nil)
        default:
            let initial = ThemeWorkshop.json(.suzuDefault) ?? .object([])
            return "这些参数不在场景文件里，用 set 修改。颜色和材质写在场景里。默认不设的，不改时跟随其他参数。\n\n" + ThemeWorkshop.parameters.map { p in
            let range = p.min.flatMap { lo in p.max.map { "\(plain(lo)) 到 \(plain($0))" } } ?? (p.kind == "ramp" ? "2 到 4 个色标，由小到大，如 #FF0000@0,#0000FF@1" : p.options.isEmpty ? p.kind : p.options.joined(separator: "、"))
            return "\(p.key)：\(range)，默认 \(p.value(in: initial).map { $0 == .string("") ? "不设" : $0.text(indented: false) } ?? "不设")\(follows(p.key))"
        }.joined(separator: "\n")
        }
    }

    /// 和默认不一样的参数
    static func current(_ s: AppearanceSettings) -> String {
        guard let now = ThemeWorkshop.json(s), let base = ThemeWorkshop.json(.suzuDefault) else { return "" }
        let changed = ThemeWorkshop.parameters.filter { $0.value(in: now) != $0.value(in: base) }
        return changed.isEmpty ? "都是默认值" : changed.map { "\($0.key)：\($0.value(in: now)?.text(indented: false) ?? "不设")" }.joined(separator: "\n")
    }

    private static func follows(_ key: String) -> String {
        guard let p = NodeTable.byKey[key] else { return "" }
        guard let from = p.follow else { return "" }
        // 描边、投影、内发光、内阴影整组跟随，单独写这几项不起作用
        if !p.isColor, ["outline_", "shadow_", "inner_"].contains(where: p.id.hasPrefix) { return "，同组设了颜色才起作用" }
        return "，不设时跟随 \(from)" + (p.isColor && p.id != "color" ? "，none 为关闭" : "")
    }

    private static func plain(_ v: Double) -> String { SceneJSON.number(v).text(indented: false) }

    private static func file(_ name: String) throws -> String {
        guard let url = Bundle.main.url(forResource: name, withExtension: "md") else { throw ThemeWorkshop.Failure("说明文件 \(name).md 不在应用里") }
        return try String(contentsOf: url, encoding: .utf8)
    }

    private static func section(_ text: String, from start: String, to end: String?) -> String {
        guard let a = text.range(of: start) else { return text }
        let rest = text[a.lowerBound...]
        return String(end.flatMap { rest.range(of: $0) }.map { rest[..<$0.lowerBound] } ?? rest)
    }
}
