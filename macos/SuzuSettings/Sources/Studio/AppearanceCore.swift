import Foundation

/// 共享外观配置（core/render/include/suzu/appearance/c_api.h）：键表、校验和场景的编辑规则，三端同一份。
/// JSON 进、JSON 出，没有状态。方法和参数见 core/render/src/appearance/README.md
enum AppearanceCore {
    /// 做不了（参数不对、场景里没有这个部位等）时返回 nil
    static func call(_ method: String, _ args: KeyValuePairs<String, SceneJSON>) -> SceneJSON? {
        guard let reply = reply(method, args), reply["error"] == nil else { return nil }
        return reply
    }

    /// 同上，做不了时留着 error，说明是哪一步
    static func reply(_ method: String, _ args: KeyValuePairs<String, SceneJSON>) -> SceneJSON? {
        guard let raw = suzu_appearance_call(method, SceneJSON.fields(args).text(indented: false)) else { return nil }
        defer { suzu_appearance_free(raw) }
        return SceneJSON.parse(String(cString: raw))
    }

    /// 外观换成共享外观配置里的键
    static func flat(_ s: AppearanceSettings) -> SceneJSON {
        json(s).flatMap { call("from_package", ["package": $0]) } ?? .object([])
    }

    static func json(_ s: AppearanceSettings) -> SceneJSON? {
        (try? JSONEncoder().encode(s)).flatMap { SceneJSON.parse(String(decoding: $0, as: UTF8.self)) }
    }

    /// 能完整显示这份外观和它的场景的最低版本，哪个版本都行时为 nil。画廊据此标注
    static func minAppVersion(_ s: AppearanceSettings, scene: PackagedScene?) -> String? {
        let strokes = json(s).flatMap { call("from_package", ["package": $0]) }.flatMap { call("to_package", ["flat": $0]) }?["minAppVersion"]?.string
        let own = scene.flatMap { SceneDocument(id: $0.id, text: $0.text)?.minAppVersion }
        return [strokes, own].compactMap { $0 }.filter { !$0.isEmpty }
            .max { (SemanticVersion.parse($0) ?? SemanticVersion(major: 0, minor: 0)) < (SemanticVersion.parse($1) ?? SemanticVersion(major: 0, minor: 0)) }
    }

    enum BorderMode: String { case whole, segments, leftBar = "left_bar" }

    /// 换描边的分法：整圈一样粗、四边四角分别设置（从现在的样子起），或者只留左侧一段短竖条
    static func setBorder(_ owner: StrokeOwner, _ mode: BorderMode, in s: inout AppearanceSettings) {
        guard let changes = call("border_mode", ["flat": flat(s), "name": .string(owner.rawValue), "mode": .string(mode.rawValue)]) else { return }
        set(changes.fields, in: &s)
    }

    /// 改分别设置的描边里的一项，group 与场景描边相同
    static func setBorder(_ owner: StrokeOwner, _ group: StrokeModel.Group, _ index: Int, _ value: Double, in s: inout AppearanceSettings) {
        let edges = ["top", "right", "bottom", "left"], corners = ["top_left", "top_right", "bottom_right", "bottom_left"]
        let key = switch group {
        case .sides: edges[index]
        case .corners: "corner_" + corners[index]
        case .spans: "span_" + edges[index]
        }
        set([.init(key: "\(owner.rawValue)_\(key)", value: .number(value))], in: &s)
    }

    /// 按外观文件里的键改，nil 是去掉
    static func put(_ values: [(String, SceneJSON?)], in s: inout AppearanceSettings) {
        guard var all = json(s) else { return }
        for (key, v) in values { all[key] = v }
        if let next = try? JSONDecoder().decode(AppearanceSettings.self, from: Data(all.text(indented: false).utf8)) { s = next }
    }

    /// 外观文件里是同名的驼峰键
    private static func set(_ changes: [SceneJSON.Field], in s: inout AppearanceSettings) {
        guard var all = json(s) else { return }
        for c in changes {
            let words = c.key.split(separator: "_")
            all[String(words[0]) + words.dropFirst().map { $0.prefix(1).uppercased() + $0.dropFirst() }.joined()] = c.value
        }
        if let next = try? JSONDecoder().decode(AppearanceSettings.self, from: Data(all.text(indented: false).utf8)) { s = next }
    }
}
