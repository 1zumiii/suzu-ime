import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 结构化数据模型（与 suzu_variants.yaml 双向转换，主界面零 YAML 暴露）

enum FormulaBlock: Identifiable, Equatable {
    case var1
    case var2
    case literal(id: UUID = UUID(), text: String, pinyin: String)

    var id: String {
        switch self {
        case .var1: return "v1-\(UUID().uuidString)"
        case .var2: return "v2-\(UUID().uuidString)"
        case .literal(let id, _, _): return "lit-\(id.uuidString)"
        }
    }
}

struct FormulaTokenItem: Identifiable, Equatable {
    let id: UUID
    enum Kind: Equatable {
        case var1
        case var2
        case literal(text: String, pinyin: String)
    }
    var kind: Kind

    init(id: UUID = UUID(), kind: Kind) {
        self.id = id
        self.kind = kind
    }

    var formFragment: String {
        switch kind {
        case .var1: return "{1}"
        case .var2: return "{2}"
        case .literal(let text, _): return text
        }
    }

    var spellingFragment: String {
        switch kind {
        case .var1: return "{1}"
        case .var2: return "{2}"
        case .literal(_, let pinyin): return pinyin.trimmingCharacters(in: .whitespacesAndNewlines)
        }
    }
}

struct FormulaWordEntry: Identifiable, Equatable {
    let id: UUID
    var word: String
    var pinyin: String

    init(id: UUID = UUID(), word: String = "", pinyin: String = "") {
        self.id = id
        self.word = word
        self.pinyin = pinyin
    }
}

enum FormulaRuleMode: String, CaseIterable, Identifiable {
    case inverse = "二字词重组"
    case wordSet = "词集套用"
    case alias = "指定读音"

    var id: String { rawValue }
}

struct WorkshopRule: Identifiable, Equatable {
    let id: UUID
    var ruleId: String
    var name: String
    var enabled: Bool
    var mode: FormulaRuleMode
    var tokens: [FormulaTokenItem]          // inverse / wordSet 使用
    var setName: String                     // wordSet 使用
    var setEntries: [FormulaWordEntry]      // wordSet 使用
    var aliasSurface: String                // alias 使用
    var aliasSpelling: String               // alias 使用
    var restoreContext: Bool                // AI 联想时按原词理解

    init(
        id: UUID = UUID(),
        ruleId: String = "rule-\(Int.random(in: 1000...9999))",
        name: String = "",
        enabled: Bool = true,
        mode: FormulaRuleMode = .inverse,
        tokens: [FormulaTokenItem] = [],
        setName: String = "words",
        setEntries: [FormulaWordEntry] = [],
        aliasSurface: String = "",
        aliasSpelling: String = "",
        restoreContext: Bool = true
    ) {
        self.id = id
        self.ruleId = ruleId
        self.name = name
        self.enabled = enabled
        self.mode = mode
        self.tokens = tokens
        self.setName = setName
        self.setEntries = setEntries
        self.aliasSurface = aliasSurface
        self.aliasSpelling = aliasSpelling
        self.restoreContext = restoreContext
    }

    var formTemplate: String {
        tokens.map(\.formFragment).joined()
    }

    var spellingTemplate: String {
        tokens.map(\.spellingFragment).filter { !$0.isEmpty }.joined(separator: " ")
    }

    var displayTitle: String {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { return trimmed }
        switch mode {
        case .inverse: return formTemplate.isEmpty ? "二字词重组" : formTemplate.replacingOccurrences(of: "{1}", with: "A").replacingOccurrences(of: "{2}", with: "B")
        case .wordSet:
            if let first = setEntries.first, !first.word.isEmpty {
                return "\(first.word)等 \(setEntries.count) 词"
            }
            return "词集套用"
        case .alias:
            return aliasSurface.isEmpty ? "指定读音" : aliasSurface
        }
    }

    func previewExampleText(word: String, pinyin: String) -> (input: String, surface: String, semantic: String?) {
        switch mode {
        case .alias:
            let sp = aliasSpelling.split(whereSeparator: \.isWhitespace).joined(separator: " ")
            return (sp.replacingOccurrences(of: " ", with: ""), aliasSurface, nil)
        case .inverse, .wordSet:
            let srcWord: String
            let srcPinyin: String
            if mode == .wordSet, let first = setEntries.first(where: { !$0.word.trimmingCharacters(in: .whitespaces).isEmpty }) {
                srcWord = first.word.trimmingCharacters(in: .whitespaces)
                srcPinyin = first.pinyin.trimmingCharacters(in: .whitespaces)
            } else {
                srcWord = word
                srcPinyin = pinyin
            }
            let chars = Array(srcWord).map(String.init)
            let syls = srcPinyin.split(whereSeparator: \.isWhitespace).map(String.init)
            var outSurface = ""
            var outSyls: [String] = []
            for t in tokens {
                switch t.kind {
                case .var1:
                    outSurface += chars.indices.contains(0) ? chars[0] : "甲"
                    outSyls.append(syls.indices.contains(0) ? syls[0] : "a")
                case .var2:
                    outSurface += chars.indices.contains(1) ? chars[1] : "乙"
                    outSyls.append(syls.indices.contains(1) ? syls[1] : "b")
                case .literal(let text, let py):
                    outSurface += text
                    let parts = py.split(whereSeparator: \.isWhitespace).map(String.init)
                    outSyls.append(contentsOf: parts)
                }
            }
            let sem = (restoreContext && !srcWord.isEmpty && srcWord != outSurface) ? srcWord : nil
            return (outSyls.joined(), outSurface, sem)
        }
    }

    // 快捷预设模板
    static func presetAAYouBB() -> WorkshopRule {
        WorkshopRule(
            ruleId: "open-repeat",
            name: "叠字强调（AA又BB）",
            enabled: true,
            mode: .inverse,
            tokens: [
                .init(kind: .var1), .init(kind: .var1),
                .init(kind: .literal(text: "又", pinyin: "you")),
                .init(kind: .var2), .init(kind: .var2),
            ],
            restoreContext: true
        )
    }

    static func presetAABB() -> WorkshopRule {
        WorkshopRule(
            ruleId: "open-double",
            name: "双字叠词（AABB）",
            enabled: true,
            mode: .inverse,
            tokens: [
                .init(kind: .var1), .init(kind: .var1),
                .init(kind: .var2), .init(kind: .var2),
            ],
            restoreContext: true
        )
    }

    static func presetElementsJimi() -> WorkshopRule {
        WorkshopRule(
            ruleId: "jimi",
            name: "元素基米",
            enabled: true,
            mode: .wordSet,
            tokens: [
                .init(kind: .var1),
                .init(kind: .literal(text: "基米", pinyin: "ji mi")),
            ],
            setName: "elements",
            setEntries: [
                .init(word: "碳", pinyin: "tan"),
                .init(word: "氖", pinyin: "nai"),
                .init(word: "氚", pinyin: "chuan"),
            ],
            restoreContext: false
        )
    }

    static func presetGuguGaga() -> WorkshopRule {
        WorkshopRule(
            ruleId: "gaga",
            name: "谷谷歌歌",
            enabled: true,
            mode: .alias,
            aliasSurface: "谷谷歌歌",
            aliasSpelling: "gu gu ga ga",
            restoreContext: false
        )
    }
}

// MARK: - YAML 编解码（对用户完全透明）

enum WorkshopCodec {
    static func serialize(_ rules: [WorkshopRule]) -> String {
        if rules.isEmpty { return "" }
        var setBlocks: [(String, [FormulaWordEntry])] = []
        var usedSetNames: Set<String> = []
        var ruleBlocks: [String] = []
        var usedIds: Set<String> = []

        for (idx, r) in rules.enumerated() {
            var rid = sanitizeId(r.ruleId)
            if rid.isEmpty || usedIds.contains(rid) {
                rid = "rule-\(idx + 1)"
                while usedIds.contains(rid) { rid += "x" }
            }
            usedIds.insert(rid)

            var lines: [String] = []
            lines.append("  - id: \(rid)")
            let cleanName = r.name.trimmingCharacters(in: .whitespacesAndNewlines)
            if !cleanName.isEmpty {
                lines.append("    name: \"\(escapeYaml(cleanName))\"")
            }
            if !r.enabled {
                lines.append("    enabled: false")
            }

            switch r.mode {
            case .inverse:
                let form = r.formTemplate
                let sp = r.spellingTemplate
                if form == "{1}{1}又{2}{2}" && sp == "{1} {1} you {2} {2}" {
                    lines.append("    inverse: AA又BB")
                } else if form == "{1}{1}{2}{2}" && sp == "{1} {1} {2} {2}" {
                    lines.append("    inverse: AABB")
                } else {
                    lines.append("    inverse: custom")
                    lines.append("    form: \"\(escapeYaml(form))\"")
                    lines.append("    spelling: \"\(escapeYaml(sp))\"")
                }
                if r.restoreContext {
                    lines.append("    context: source")
                }
            case .wordSet:
                var sname = sanitizeId(r.setName)
                if sname.isEmpty { sname = "set_\(idx + 1)" }
                while usedSetNames.contains(sname) { sname += "_\(idx + 1)" }
                usedSetNames.insert(sname)
                let validEntries = r.setEntries.filter {
                    !$0.word.trimmingCharacters(in: .whitespaces).isEmpty ||
                    !$0.pinyin.trimmingCharacters(in: .whitespaces).isEmpty
                }
                setBlocks.append((sname, validEntries))
                lines.append("    source: \(sname)")
                lines.append("    form: \"\(escapeYaml(r.formTemplate))\"")
                lines.append("    spelling: \"\(escapeYaml(r.spellingTemplate))\"")
                if r.restoreContext {
                    lines.append("    context: source")
                }
            case .alias:
                lines.append("    form: \"\(escapeYaml(r.aliasSurface.trimmingCharacters(in: .whitespacesAndNewlines)))\"")
                lines.append("    spelling: \"\(escapeYaml(r.aliasSpelling.trimmingCharacters(in: .whitespacesAndNewlines)))\"")
            }
            ruleBlocks.append(lines.joined(separator: "\n"))
        }

        var out = "version: 1\n"
        if !setBlocks.isEmpty {
            out += "sets:\n"
            for (name, entries) in setBlocks {
                let items = entries.map { e in
                    let w = escapeYaml(e.word.trimmingCharacters(in: .whitespacesAndNewlines))
                    let p = escapeYaml(e.pinyin.trimmingCharacters(in: .whitespacesAndNewlines))
                    return "[\"\(w)\", \"\(p)\"]"
                }.joined(separator: ", ")
                out += "  \(name): [\(items)]\n"
            }
        }
        out += "rules:\n"
        out += ruleBlocks.joined(separator: "\n") + "\n"
        return out
    }

    static func parse(_ yaml: String) -> [WorkshopRule] {
        let trimmed = yaml.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty { return [] }

        var sets: [String: [FormulaWordEntry]] = [:]
        struct RawRule {
            var id = ""
            var name = ""
            var enabled = true
            var inverse = ""
            var source = ""
            var form = ""
            var spelling = ""
            var context = ""
        }
        var rawRules: [RawRule] = []
        var section = ""
        var currentSet = ""

        for rawLine in yaml.components(separatedBy: .newlines) {
            let line = stripComment(rawLine)
            let t = line.trimmingCharacters(in: .whitespaces)
            if t.isEmpty { continue }
            let indent = line.prefix(while: { $0 == " " }).count
            if indent == 0 {
                currentSet = ""
                if t.hasPrefix("sets:") { section = "sets" }
                else if t.hasPrefix("rules:") { section = "rules" }
                else { section = "" }
                continue
            }
            if section == "sets" {
                if t.hasPrefix("- ") && !currentSet.isEmpty {
                    if let pair = parsePair(String(t.dropFirst(2))) {
                        sets[currentSet, default: []].append(pair)
                    }
                } else if let colon = t.firstIndex(of: ":") {
                    let key = unquote(String(t[..<colon]))
                    let val = t[t.index(after: colon)...].trimmingCharacters(in: .whitespaces)
                    currentSet = key
                    sets[key] = sets[key] ?? []
                    if val.hasPrefix("[") && val.hasSuffix("]") {
                        let inner = String(val.dropFirst().dropLast())
                        for chunk in splitTopLevel(inner) {
                            if let pair = parsePair(chunk) {
                                sets[key, default: []].append(pair)
                            }
                        }
                    }
                }
            } else if section == "rules" {
                var body = t
                if body.hasPrefix("-") {
                    rawRules.append(RawRule())
                    body = body.dropFirst().trimmingCharacters(in: .whitespaces)
                }
                guard !rawRules.isEmpty, !body.isEmpty, let colon = body.firstIndex(of: ":") else { continue }
                let k = body[..<colon].trimmingCharacters(in: .whitespaces)
                let v = unquote(String(body[body.index(after: colon)...]))
                let i = rawRules.count - 1
                switch k {
                case "id": rawRules[i].id = v
                case "name": rawRules[i].name = v
                case "enabled": rawRules[i].enabled = (v != "false" && v != "0")
                case "inverse": rawRules[i].inverse = v
                case "source": rawRules[i].source = v
                case "form": rawRules[i].form = v
                case "spelling": rawRules[i].spelling = v
                case "context": rawRules[i].context = v
                default: break
                }
            }
        }

        return rawRules.map { rr in
            if !rr.inverse.isEmpty {
                let tokens: [FormulaTokenItem]
                if rr.inverse == "AA又BB" {
                    tokens = [
                        .init(kind: .var1), .init(kind: .var1),
                        .init(kind: .literal(text: "又", pinyin: "you")),
                        .init(kind: .var2), .init(kind: .var2),
                    ]
                } else if rr.inverse == "AABB" {
                    tokens = [.init(kind: .var1), .init(kind: .var1), .init(kind: .var2), .init(kind: .var2)]
                } else {
                    tokens = parseTokens(form: rr.form, spelling: rr.spelling)
                }
                return WorkshopRule(
                    ruleId: rr.id,
                    name: rr.name,
                    enabled: rr.enabled,
                    mode: .inverse,
                    tokens: tokens,
                    restoreContext: rr.context == "source"
                )
            } else if !rr.source.isEmpty {
                return WorkshopRule(
                    ruleId: rr.id,
                    name: rr.name,
                    enabled: rr.enabled,
                    mode: .wordSet,
                    tokens: parseTokens(form: rr.form, spelling: rr.spelling),
                    setName: rr.source,
                    setEntries: sets[rr.source] ?? [],
                    restoreContext: rr.context == "source"
                )
            } else {
                return WorkshopRule(
                    ruleId: rr.id,
                    name: rr.name,
                    enabled: rr.enabled,
                    mode: .alias,
                    aliasSurface: rr.form,
                    aliasSpelling: rr.spelling,
                    restoreContext: false
                )
            }
        }
    }

    private static func parseTokens(form: String, spelling: String) -> [FormulaTokenItem] {
        // 将 form 拆成 {1}、{2}、字面块，与 spelling 里的 {1}、{2}、拼音块按顺序对齐
        enum FormPart { case v1, v2, lit(String) }
        var formParts: [FormPart] = []
        var buf = ""
        var i = form.startIndex
        while i < form.endIndex {
            if form[i...].hasPrefix("{1}") {
                if !buf.isEmpty { formParts.append(.lit(buf)); buf = "" }
                formParts.append(.v1)
                i = form.index(i, offsetBy: 3)
            } else if form[i...].hasPrefix("{2}") {
                if !buf.isEmpty { formParts.append(.lit(buf)); buf = "" }
                formParts.append(.v2)
                i = form.index(i, offsetBy: 3)
            } else {
                buf.append(form[i])
                i = form.index(after: i)
            }
        }
        if !buf.isEmpty { formParts.append(.lit(buf)) }

        let spTokens = spelling.split(whereSeparator: \.isWhitespace).map(String.init)
        var spIdx = 0
        var out: [FormulaTokenItem] = []
        for fp in formParts {
            switch fp {
            case .v1:
                out.append(.init(kind: .var1))
                if spIdx < spTokens.count && spTokens[spIdx] == "{1}" { spIdx += 1 }
            case .v2:
                out.append(.init(kind: .var2))
                if spIdx < spTokens.count && spTokens[spIdx] == "{2}" { spIdx += 1 }
            case .lit(let txt):
                var syls: [String] = []
                while spIdx < spTokens.count && spTokens[spIdx] != "{1}" && spTokens[spIdx] != "{2}" {
                    syls.append(spTokens[spIdx])
                    spIdx += 1
                }
                out.append(.init(kind: .literal(text: txt, pinyin: syls.joined(separator: " "))))
            }
        }
        return out
    }

    private static func stripComment(_ s: String) -> String {
        var inQ = false
        for (idx, ch) in s.enumerated() {
            if ch == "\"" { inQ.toggle() }
            if ch == "#" && !inQ {
                return String(s.prefix(idx))
            }
        }
        return s
    }

    private static func unquote(_ s: String) -> String {
        let t = s.trimmingCharacters(in: .whitespaces)
        if t.count >= 2 && ((t.hasPrefix("\"") && t.hasSuffix("\"")) || (t.hasPrefix("'") && t.hasSuffix("'"))) {
            return String(t.dropFirst().dropLast()).replacingOccurrences(of: "\\\"", with: "\"")
        }
        return t
    }

    private static func splitTopLevel(_ s: String) -> [String] {
        var res: [String] = []
        var depth = 0
        var inQ = false
        var cur = ""
        for ch in s {
            if ch == "\"" { inQ.toggle() }
            if !inQ {
                if ch == "[" { depth += 1 }
                else if ch == "]" { depth -= 1 }
                else if ch == "," && depth == 0 {
                    res.append(cur.trimmingCharacters(in: .whitespaces))
                    cur = ""
                    continue
                }
            }
            cur.append(ch)
        }
        let tail = cur.trimmingCharacters(in: .whitespaces)
        if !tail.isEmpty { res.append(tail) }
        return res
    }

    private static func parsePair(_ s: String) -> FormulaWordEntry? {
        let t = s.trimmingCharacters(in: .whitespaces)
        guard t.hasPrefix("[") && t.hasSuffix("]") else { return nil }
        let parts = splitTopLevel(String(t.dropFirst().dropLast()))
        guard parts.count == 2 else { return nil }
        return FormulaWordEntry(word: unquote(parts[0]), pinyin: unquote(parts[1]))
    }

    private static func sanitizeId(_ s: String) -> String {
        let allowed = s.filter { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") }
        return allowed
    }

    private static func escapeYaml(_ s: String) -> String {
        s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
    }
}

// MARK: - 积木胶囊视觉组件（macOS 快捷指令风格）

struct FormulaTokenPill: View {
    let token: FormulaTokenItem
    var compact: Bool = false
    var onRemove: (() -> Void)? = nil

    var body: some View {
        HStack(spacing: 4) {
            switch token.kind {
            case .var1:
                Image(systemName: "1.circle.fill")
                    .font(.system(size: compact ? 11 : 12))
                Text("第1字")
                    .font(compact ? .caption.weight(.medium) : .callout.weight(.medium))
            case .var2:
                Image(systemName: "2.circle.fill")
                    .font(.system(size: compact ? 11 : 12))
                Text("第2字")
                    .font(compact ? .caption.weight(.medium) : .callout.weight(.medium))
            case .literal(let text, let pinyin):
                Text(text)
                    .font(compact ? .caption.weight(.medium) : .callout.weight(.medium))
                if !compact && !pinyin.isEmpty {
                    Text(pinyin)
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                }
            }

            if let onRemove {
                Button(action: onRemove) {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 12))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("移除积木")
            }
        }
        .padding(.horizontal, compact ? 7 : 10)
        .padding(.vertical, compact ? 3 : 5)
        .background(pillBackground, in: Capsule())
        .foregroundStyle(pillForeground)
    }

    private var pillBackground: Color {
        switch token.kind {
        case .var1: return Color.accentColor.opacity(0.16)
        case .var2: return Color.purple.opacity(0.16)
        case .literal: return Color.primary.opacity(0.07)
        }
    }

    private var pillForeground: Color {
        switch token.kind {
        case .var1: return Color.accentColor
        case .var2: return Color.purple
        case .literal: return Color.primary
        }
    }
}

// MARK: - 主视图：造词工坊

struct FormulaWorkshopView: View {
    @ObservedObject var store: SettingsStore

    @State private var rules: [WorkshopRule] = []
    @State private var editingRule: WorkshopRule?
    @State private var isCreatingNew: Bool = false
    @State private var deletingRule: WorkshopRule?
    @State private var feedbackText: String?
    @State private var errorText: String?

    private var userDir: URL { store.userDataDir }
    private var enabledCount: Int { rules.filter(\.enabled).count }

    var body: some View {
        VStack(spacing: 0) {
            headerBar
            Divider()

            if rules.isEmpty {
                emptyStateView
            } else {
                ruleListView
            }
        }
        .onAppear { loadRules() }
        .sheet(item: $editingRule) { draft in
            RuleEditorSheet(
                initialRule: draft,
                existingRules: rules,
                isNew: isCreatingNew,
                onSave: { updated in
                    applyRuleChange(updated, isNew: isCreatingNew)
                    editingRule = nil
                },
                onCancel: { editingRule = nil }
            )
        }
        .alert("删除规则？", isPresented: Binding(
            get: { deletingRule != nil },
            set: { if !$0 { deletingRule = nil } }
        )) {
            Button("取消", role: .cancel) { deletingRule = nil }
            Button("删除", role: .destructive) {
                if let target = deletingRule {
                    rules.removeAll { $0.id == target.id }
                    persistRules(toast: "已删除「\(target.displayTitle)」")
                }
                deletingRule = nil
            }
        } message: {
            if let target = deletingRule {
                Text("删除后「\(target.displayTitle)」将不再触发。")
            }
        }
    }

    // 顶部页头：单主操作 + 极简状态
    private var headerBar: some View {
        HStack(spacing: 12) {
            SettingsSymbol(name: "wand.and.stars")

            VStack(alignment: .leading, spacing: 2) {
                Text("造词工坊")
                    .font(.headline)
                if let err = errorText {
                    Text(err)
                        .font(.subheadline)
                        .foregroundStyle(.red)
                } else if let ok = feedbackText {
                    Text(ok)
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                } else if rules.isEmpty {
                    Text("用积木组合构词公式，输入完整拼音直接出词。")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                } else {
                    Text("已启用 \(enabledCount) / \(rules.count) 条规则，下次组字自动生效。")
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                }
            }

            Spacer()

            Menu {
                Button("导入规则文件…") { importYamlFile() }
                Button("导出规则文件…") { exportYamlFile() }
                    .disabled(rules.isEmpty)
            } label: {
                Image(systemName: "ellipsis.circle")
                    .font(.system(size: 16))
            }
            .menuStyle(.borderlessButton)
            .fixedSize()
            .help("导入或导出规则")
            .accessibilityLabel("更多操作")

            Button {
                isCreatingNew = true
                editingRule = WorkshopRule(
                    ruleId: "rule-\(rules.count + 1)",
                    mode: .inverse,
                    tokens: [
                        .init(kind: .var1), .init(kind: .var1),
                        .init(kind: .literal(text: "又", pinyin: "you")),
                        .init(kind: .var2), .init(kind: .var2),
                    ]
                )
            } label: {
                Label("新建规则", systemImage: "plus")
            }
            .buttonStyle(.borderedProminent)
        }
        .padding(.horizontal, 20)
        .padding(.vertical, 14)
    }

    // 空状态：干净极简，不硬塞尴尬示例
    private var emptyStateView: some View {
        VStack(spacing: 14) {
            Spacer()
            Image(systemName: "sparkles.rectangle.stack")
                .font(.system(size: 38))
                .foregroundStyle(Color.accentColor.opacity(0.75))
                .accessibilityHidden(true)
            Text("还没有构词规则")
                .font(.title3.weight(.semibold))
            Text("用积木组合字词与读音，打完整拼音直接出词。")
                .font(.callout)
                .foregroundStyle(.secondary)
            Button {
                isCreatingNew = true
                editingRule = WorkshopRule(
                    ruleId: "rule-1",
                    mode: .inverse,
                    tokens: [.init(kind: .var1), .init(kind: .var2)]
                )
            } label: {
                Label("新建规则", systemImage: "plus")
            }
            .buttonStyle(.borderedProminent)
            .padding(.top, 4)
            Spacer()
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .padding(24)
    }

    // 可视化规则卡片列表
    private var ruleListView: some View {
        Form {
            Section {
                ForEach(rules) { rule in
                    ruleRow(rule)
                }
            }
        }
        .formStyle(.grouped)
    }

    private func ruleRow(_ rule: WorkshopRule) -> some View {
        let preview = rule.previewExampleText(word: "甲乙", pinyin: "jia yi")
        return HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 8) {
                    Text(rule.displayTitle)
                        .font(.body.weight(.medium))
                    Text(rule.mode.rawValue)
                        .font(.caption2.weight(.medium))
                        .padding(.horizontal, 6)
                        .padding(.vertical, 2)
                        .background(Color.primary.opacity(0.06), in: Capsule())
                        .foregroundStyle(.secondary)
                }

                // 积木预览行
                if rule.mode == .alias {
                    HStack(spacing: 6) {
                        Text(rule.aliasSpelling)
                            .font(.system(.caption, design: .monospaced))
                            .padding(.horizontal, 7)
                            .padding(.vertical, 3)
                            .background(Color.primary.opacity(0.06), in: Capsule())
                        Image(systemName: "arrow.right")
                            .font(.caption2)
                            .foregroundStyle(.secondary)
                        Text(rule.aliasSurface)
                            .font(.caption.weight(.medium))
                    }
                } else {
                    HStack(spacing: 4) {
                        ForEach(rule.tokens) { tok in
                            FormulaTokenPill(token: tok, compact: true)
                        }
                    }
                }

                // 实时效果示例
                HStack(spacing: 6) {
                    Text("示例：\(preview.input) → \(preview.surface)")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    if let sem = preview.semantic {
                        Text("· AI 按「\(sem)」联想")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }
            }
            .opacity(rule.enabled ? 1.0 : 0.48)

            Spacer()

            HStack(spacing: 10) {
                Toggle("", isOn: Binding(
                    get: { rule.enabled },
                    set: { on in
                        if let idx = rules.firstIndex(where: { $0.id == rule.id }) {
                            rules[idx].enabled = on
                            persistRules(toast: on ? "已启用「\(rule.displayTitle)」" : "已停用「\(rule.displayTitle)」")
                        }
                    }
                ))
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.small)
                .accessibilityLabel("启用或停用 \(rule.displayTitle)")

                Button {
                    isCreatingNew = false
                    editingRule = rule
                } label: {
                    Image(systemName: "pencil")
                        .frame(width: 24, height: 24)
                }
                .buttonStyle(.borderless)
                .help("编辑规则")
                .accessibilityLabel("编辑 \(rule.displayTitle)")

                Button {
                    deletingRule = rule
                } label: {
                    Image(systemName: "trash")
                        .foregroundStyle(.secondary)
                        .frame(width: 24, height: 24)
                }
                .buttonStyle(.borderless)
                .help("删除规则")
                .accessibilityLabel("删除 \(rule.displayTitle)")
            }
        }
        .padding(.vertical, 4)
    }

    // 读写逻辑
    private func loadRules() {
        let yaml = SettingsBridge.loadFormulaYaml(userDataDir: userDir)
        rules = WorkshopCodec.parse(yaml)
        errorText = nil
    }

    private func applyRuleChange(_ updated: WorkshopRule, isNew: Bool) {
        var next = rules
        if isNew {
            next.append(updated)
        } else if let idx = next.firstIndex(where: { $0.id == updated.id }) {
            next[idx] = updated
        }
        rules = next
        persistRules(toast: isNew ? "已添加「\(updated.displayTitle)」" : "已更新「\(updated.displayTitle)」")
    }

    private func persistRules(toast: String) {
        let yaml = WorkshopCodec.serialize(rules)
        do {
            _ = try SettingsBridge.saveFormulaYaml(userDataDir: userDir, text: yaml)
            errorText = nil
            feedbackText = toast
        } catch {
            errorText = error.localizedDescription
            loadRules()
        }
    }

    private func importYamlFile() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.yaml, .plainText]
        panel.canChooseDirectories = false
        panel.message = "选择造词工坊规则文件（suzu_variants.yaml）"
        guard panel.runModal() == .OK, let url = panel.url else { return }
        do {
            let text = try String(contentsOf: url, encoding: .utf8)
            _ = try SettingsBridge.saveFormulaYaml(userDataDir: userDir, text: text)
            loadRules()
            feedbackText = "已导入 \(rules.count) 条规则"
            errorText = nil
        } catch {
            errorText = "导入失败：\(error.localizedDescription)"
        }
    }

    private func exportYamlFile() {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = SettingsBridge.formulaFileName
        panel.allowedContentTypes = [.yaml, .plainText]
        guard panel.runModal() == .OK, let url = panel.url else { return }
        let yaml = WorkshopCodec.serialize(rules)
        do {
            try yaml.write(to: url, atomically: true, encoding: .utf8)
            feedbackText = "已导出规则文件"
            errorText = nil
        } catch {
            errorText = "导出失败：\(error.localizedDescription)"
        }
    }
}

// MARK: - 「快捷指令」风积木编辑器弹窗

private struct RuleEditorSheet: View {
    @State private var draft: WorkshopRule
    let existingRules: [WorkshopRule]
    let isNew: Bool
    let onSave: (WorkshopRule) -> Void
    let onCancel: () -> Void

    @State private var litText: String = ""
    @State private var litPinyin: String = ""
    @State private var sampleWord: String = ""
    @State private var samplePinyin: String = ""
    @State private var validation: SettingsBridge.FormulaValidationResult?

    init(
        initialRule: WorkshopRule,
        existingRules: [WorkshopRule],
        isNew: Bool,
        onSave: @escaping (WorkshopRule) -> Void,
        onCancel: @escaping () -> Void
    ) {
        _draft = State(initialValue: initialRule)
        self.existingRules = existingRules
        self.isNew = isNew
        self.onSave = onSave
        self.onCancel = onCancel
    }

    private var canSave: Bool {
        validation?.ok == true
    }

    var body: some View {
        VStack(spacing: 0) {
            // 弹窗标题栏
            HStack {
                Text(isNew ? "新建构词规则" : "编辑构词规则")
                    .font(.headline)
                Spacer()
                Picker("类型", selection: $draft.mode) {
                    ForEach(FormulaRuleMode.allCases) { m in
                        Text(m.rawValue).tag(m)
                    }
                }
                .labelsHidden()
                .pickerStyle(.segmented)
                .frame(width: 280)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 14)

            Divider()

            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    // 规则名称
                    VStack(alignment: .leading, spacing: 6) {
                        Text("规则名称（选填）")
                            .font(.caption.weight(.medium))
                            .foregroundStyle(.secondary)
                        TextField("输入便于识别的名称", text: $draft.name)
                            .textFieldStyle(.roundedBorder)
                    }

                    if draft.mode == .alias {
                        aliasEditorSection
                    } else {
                        tokenBuilderSection
                        if draft.mode == .wordSet {
                            wordSetEditorSection
                        }
                        contextToggleSection
                    }

                    livePreviewCard
                }
                .padding(20)
            }

            Divider()

            HStack {
                Button("取消") { onCancel() }
                    .keyboardShortcut(.cancelAction)
                Spacer()
                Button(isNew ? "添加规则" : "保存修改") {
                    onSave(draft)
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(!canSave)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 12)
        }
        .frame(width: 560, height: 580)
        .onAppear { runValidation() }
        .onChange(of: draft) { runValidation() }
    }

    // 积木公式拼装画布
    private var tokenBuilderSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("构词公式")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.secondary)
                Spacer()
                if draft.mode == .inverse {
                    HStack(spacing: 6) {
                        presetChip("AA又BB") {
                            draft.tokens = [
                                .init(kind: .var1), .init(kind: .var1),
                                .init(kind: .literal(text: "又", pinyin: "you")),
                                .init(kind: .var2), .init(kind: .var2),
                            ]
                        }
                        presetChip("AABB") {
                            draft.tokens = [
                                .init(kind: .var1), .init(kind: .var1),
                                .init(kind: .var2), .init(kind: .var2),
                            ]
                        }
                        presetChip("A里AB") {
                            draft.tokens = [
                                .init(kind: .var1),
                                .init(kind: .literal(text: "里", pinyin: "li")),
                                .init(kind: .var1), .init(kind: .var2),
                            ]
                        }
                        presetChip("A不AB") {
                            draft.tokens = [
                                .init(kind: .var1),
                                .init(kind: .literal(text: "不", pinyin: "bu")),
                                .init(kind: .var1), .init(kind: .var2),
                            ]
                        }
                    }
                }
            }

            // 积木画布
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    if draft.tokens.isEmpty {
                        Text("点下方按钮插入变量或文字，拼出你的构词公式")
                            .font(.callout)
                            .foregroundStyle(.tertiary)
                    } else {
                        ForEach(draft.tokens) { tok in
                            FormulaTokenPill(token: tok) {
                                draft.tokens.removeAll { $0.id == tok.id }
                            }
                        }
                    }
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 10)
            }
            .frame(maxWidth: .infinity, minHeight: 46, alignment: .leading)
            .background(Color(nsColor: .textBackgroundColor), in: RoundedRectangle(cornerRadius: 8))
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(Color.primary.opacity(0.14), lineWidth: 1)
            )

            // 快捷积木工具栏
            HStack(spacing: 8) {
                Button {
                    draft.tokens.append(.init(kind: .var1))
                } label: {
                    Label("第1字", systemImage: "plus.circle.fill")
                }
                .buttonStyle(.bordered)
                .tint(.accentColor)

                Button {
                    draft.tokens.append(.init(kind: .var2))
                } label: {
                    Label("第2字", systemImage: "plus.circle.fill")
                }
                .buttonStyle(.bordered)
                .tint(.purple)

                Divider().frame(height: 18)

                TextField("固定文字", text: $litText)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 115)
                TextField("对应拼音", text: $litPinyin)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 115)
                Button("插入") {
                    let t = litText.trimmingCharacters(in: .whitespacesAndNewlines)
                    let p = litPinyin.trimmingCharacters(in: .whitespacesAndNewlines)
                    guard !t.isEmpty, !p.isEmpty else { return }
                    draft.tokens.append(.init(kind: .literal(text: t, pinyin: p)))
                    litText = ""
                    litPinyin = ""
                }
                .disabled(litText.trimmingCharacters(in: .whitespaces).isEmpty ||
                          litPinyin.trimmingCharacters(in: .whitespaces).isEmpty)
            }
        }
    }

    private func presetChip(_ label: String, action: @escaping () -> Void) -> some View {
        Button(label, action: action)
            .buttonStyle(.borderless)
            .font(.caption)
            .padding(.horizontal, 7)
            .padding(.vertical, 3)
            .background(Color.primary.opacity(0.06), in: Capsule())
    }

    // 词集管理区（仅词集套用模式）
    private var wordSetEditorSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("套用的词集（1–2 个汉字，多音词可写多行）")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.secondary)
                Spacer()
                Button {
                    draft.setEntries.append(FormulaWordEntry())
                } label: {
                    Label("添加词条", systemImage: "plus")
                        .font(.caption)
                }
                .buttonStyle(.borderless)
            }

            VStack(spacing: 6) {
                ForEach($draft.setEntries) { $entry in
                    HStack(spacing: 8) {
                        TextField("汉字（1–2 字）", text: $entry.word)
                            .textFieldStyle(.roundedBorder)
                            .frame(width: 140)
                        TextField("读音（音节间用空格隔开）", text: $entry.pinyin)
                            .textFieldStyle(.roundedBorder)
                        Button {
                            draft.setEntries.removeAll { $0.id == entry.id }
                        } label: {
                            Image(systemName: "minus.circle")
                                .foregroundStyle(.secondary)
                        }
                        .buttonStyle(.borderless)
                        .accessibilityLabel("删除词条")
                    }
                }
                if draft.setEntries.isEmpty {
                    Button("添加第一条词") {
                        draft.setEntries.append(FormulaWordEntry())
                    }
                    .buttonStyle(.bordered)
                }
            }
            .padding(10)
            .background(Color(nsColor: .controlBackgroundColor), in: RoundedRectangle(cornerRadius: 8))
        }
    }

    // 指定读音区
    private var aliasEditorSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            VStack(alignment: .leading, spacing: 6) {
                Text("输出文字")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.secondary)
                TextField("输入目标文字", text: $draft.aliasSurface)
                    .textFieldStyle(.roundedBorder)
            }
            VStack(alignment: .leading, spacing: 6) {
                Text("完整拼音（音节之间用空格隔开）")
                    .font(.caption.weight(.medium))
                    .foregroundStyle(.secondary)
                TextField("输入空格隔开的拼音", text: $draft.aliasSpelling)
                    .textFieldStyle(.roundedBorder)
            }
        }
    }

    // 人话开关（遵循 ui-state-copy：只说这一句）
    private var contextToggleSection: some View {
        VStack(alignment: .leading, spacing: 4) {
            Toggle("AI 联想时按原词理解", isOn: $draft.restoreContext)
            Text("上屏后，下一句 AI 会按原词继续联想。")
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }

    // 所见即所得实时预览卡（中性占位，支持用户自由输入试打词）
    private var livePreviewCard: some View {
        let w = sampleWord.trimmingCharacters(in: .whitespaces).isEmpty ? "甲乙" : sampleWord
        let p = samplePinyin.trimmingCharacters(in: .whitespaces).isEmpty ? "jia yi" : samplePinyin
        let pv = draft.previewExampleText(word: w, pinyin: p)
        return VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 8) {
                Label("实时预览", systemImage: "eye")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.secondary)
                Spacer()
                if draft.mode == .inverse {
                    TextField("试打二字词", text: $sampleWord)
                        .textFieldStyle(.roundedBorder)
                        .controlSize(.small)
                        .frame(width: 84)
                    TextField("读音", text: $samplePinyin)
                        .textFieldStyle(.roundedBorder)
                        .controlSize(.small)
                        .frame(width: 84)
                }
            }

            HStack(spacing: 12) {
                Text(pv.input.isEmpty ? "—" : pv.input)
                    .font(.system(.body, design: .monospaced))
                    .padding(.horizontal, 10)
                    .padding(.vertical, 6)
                    .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 6))

                Image(systemName: "arrow.right")
                    .foregroundStyle(.secondary)

                Text(pv.surface.isEmpty ? "—" : pv.surface)
                    .font(.title3.weight(.semibold))

                Spacer()

                if let sem = pv.semantic {
                    Text("下句按「\(sem)」联想")
                        .font(.caption)
                        .padding(.horizontal, 8)
                        .padding(.vertical, 4)
                        .background(Color.accentColor.opacity(0.12), in: Capsule())
                        .foregroundStyle(Color.accentColor)
                }
            }

            // 校验错误与多音/重码提醒（由核心校验器实时驱动）
            if let v = validation {
                if !v.errors.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach(v.errors) { e in
                            Label(e.message, systemImage: "exclamationmark.triangle.fill")
                                .font(.caption)
                                .foregroundStyle(.red)
                        }
                    }
                } else if !v.warnings.isEmpty {
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach(v.warnings) { w in
                            Label(w.message, systemImage: "info.circle.fill")
                                .font(.caption)
                                .foregroundStyle(.orange)
                        }
                    }
                }
            }
        }
        .padding(14)
        .background(Color(nsColor: .controlBackgroundColor), in: RoundedRectangle(cornerRadius: 10))
        .overlay(
            RoundedRectangle(cornerRadius: 10)
                .stroke(Color.primary.opacity(0.08), lineWidth: 1)
        )
    }

    private func runValidation() {
        var previewList = existingRules
        if isNew {
            previewList.append(draft)
        } else if let idx = previewList.firstIndex(where: { $0.id == draft.id }) {
            previewList[idx] = draft
        }
        let yaml = WorkshopCodec.serialize(previewList)
        validation = try? SettingsBridge.validateFormulaYaml(yaml)
    }
}
