import AppKit
import SwiftUI
import UniformTypeIdentifiers

// MARK: - 主题语义色（与原型图柔和紫/蓝视觉一致，兼顾深浅模式）

private enum WorkshopPalette {
    static let brandPurple = Color(red: 0.45, green: 0.31, blue: 0.85)
    static let softPurpleBg = Color(red: 0.48, green: 0.34, blue: 0.90).opacity(0.11)
    static let softPurpleStrongBg = Color(red: 0.48, green: 0.34, blue: 0.90).opacity(0.18)
    static let softBlueText = Color(red: 0.16, green: 0.45, blue: 0.86)
    static let softBlueBg = Color(red: 0.22, green: 0.54, blue: 0.96).opacity(0.14)
    static let heroGradient = LinearGradient(
        colors: [
            Color(red: 0.52, green: 0.36, blue: 0.94).opacity(0.09),
            Color(red: 0.52, green: 0.36, blue: 0.94).opacity(0.18),
        ],
        startPoint: .leading,
        endPoint: .trailing
    )
    static let previewCardBg = Color(red: 0.52, green: 0.36, blue: 0.94).opacity(0.08)
    static let previewStripBg = Color(nsColor: NSColor(name: nil) { appearance in
        let isDark = appearance.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
        if isDark {
            return NSColor(red: 0.45, green: 0.31, blue: 0.85, alpha: 0.08)
        } else {
            return NSColor(red: 0xF3 / 255.0, green: 0xEF / 255.0, blue: 0xFB / 255.0, alpha: 1.0)
        }
    })
    static let cardBorder = Color.primary.opacity(0.08)
}

// MARK: - 结构化数据模型（与 suzu_variants.yaml 双向无损编解码）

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

    var shortFormulaText: String {
        switch kind {
        case .var1: return "A"
        case .var2: return "B"
        case .literal(let text, _): return text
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

    var symbol: String {
        switch self {
        case .inverse: return "arrow.left.arrow.right"
        case .wordSet: return "list.bullet.rectangle.portrait"
        case .alias: return "character"
        }
    }
}

struct WorkshopRule: Identifiable, Equatable {
    let id: UUID
    var ruleId: String
    var name: String
    var enabled: Bool
    var mode: FormulaRuleMode
    var tokens: [FormulaTokenItem]
    var setName: String
    var setEntries: [FormulaWordEntry]
    var aliasSurface: String
    var aliasSpelling: String
    var restoreContext: Bool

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

    var formulaDisplayString: String {
        switch mode {
        case .alias:
            return aliasSurface.isEmpty ? "指定读音" : aliasSurface
        case .inverse, .wordSet:
            let s = tokens.map(\.shortFormulaText).joined()
            return s.isEmpty ? "—" : s
        }
    }

    var displayTitle: String {
        let trimmed = name.trimmingCharacters(in: .whitespacesAndNewlines)
        if !trimmed.isEmpty { return trimmed }
        switch mode {
        case .inverse: return formulaDisplayString
        case .wordSet:
            if let first = setEntries.first, !first.word.isEmpty {
                return "\(first.word)等 \(setEntries.count) 词"
            }
            return "词集公式"
        case .alias:
            return aliasSurface.isEmpty ? "指定读音" : aliasSurface
        }
    }

    func previewResult(sampleWord: String) -> (source: String, surface: String, semantic: String?, hint: String?) {
        switch mode {
        case .alias:
            let sp = aliasSpelling.split(whereSeparator: \.isWhitespace).joined(separator: " ")
            return (sp.isEmpty ? "—" : sp, aliasSurface.isEmpty ? "—" : aliasSurface, nil, nil)
        case .inverse:
            let src = sampleWord.trimmingCharacters(in: .whitespaces)
            if src.isEmpty {
                let formula = formulaDisplayString
                return ("AB", formula, restoreContext ? "AB" : nil, nil)
            }
            let chars = Array(src).map(String.init)
            if chars.count != 2 {
                return (src, "—", nil, "二字词重组仅支持输入 2 个字的原词试看")
            }
            var outSurface = ""
            for t in tokens {
                switch t.kind {
                case .var1: outSurface += chars[0]
                case .var2: outSurface += chars[1]
                case .literal(let text, _): outSurface += text
                }
            }
            if outSurface.isEmpty { outSurface = "—" }
            let sem = (restoreContext && src != outSurface && outSurface != "—") ? src : nil
            return (src, outSurface, sem, nil)
        case .wordSet:
            let custom = sampleWord.trimmingCharacters(in: .whitespaces)
            let src: String
            if !custom.isEmpty {
                src = custom
            } else if let first = setEntries.first(where: { !$0.word.trimmingCharacters(in: .whitespaces).isEmpty }) {
                src = first.word.trimmingCharacters(in: .whitespaces)
            } else {
                let usesB = tokens.contains(where: { $0.kind == .var2 })
                let placeholderSrc = usesB ? "AB" : "A"
                return (placeholderSrc, formulaDisplayString, restoreContext ? placeholderSrc : nil, nil)
            }
            let chars = Array(src).map(String.init)
            let usesB = tokens.contains(where: { $0.kind == .var2 })
            if usesB && chars.count < 2 {
                return (src, "—", nil, "当前公式含 B，请输入 2 个字的词试看")
            }
            if chars.count > 2 {
                return (src, "—", nil, "词集条目仅支持 1 至 2 个字")
            }
            var outSurface = ""
            for t in tokens {
                switch t.kind {
                case .var1: outSurface += chars[0]
                case .var2: outSurface += chars[1]
                case .literal(let text, _): outSurface += text
                }
            }
            if outSurface.isEmpty { outSurface = "—" }
            let sem = (restoreContext && src != outSurface && outSurface != "—") ? src : nil
            return (src, outSurface, sem, nil)
        }
    }
}

// MARK: - YAML 编解码（后台自动转换，对用户透明）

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
            if ch == "#" && !inQ { return String(s.prefix(idx)) }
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
        s.filter { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "-" || $0 == "_") }
    }

    private static func escapeYaml(_ s: String) -> String {
        s.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
    }
}

// MARK: - 主页面（1:1 还原原型图 1）

struct FormulaWorkshopView: View {
    @ObservedObject var store: SettingsStore
    @Environment(\.syzygyActive) private var syzygyActive

    @State private var rules: [WorkshopRule] = []
    @State private var showTypePicker: Bool = false
    @State private var editingRule: WorkshopRule?
    @State private var isCreatingNew: Bool = false
    @State private var deletingRule: WorkshopRule?
    @State private var showTrySheet: Bool = false
    @State private var errorText: String?

    private var userDir: URL { store.userDataDir }
    private var enabledCount: Int { rules.filter(\.enabled).count }

    var body: some View {
        VStack(spacing: 0) {
            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    heroBanner

                    if let err = errorText {
                        Label(err, systemImage: "exclamationmark.triangle.fill")
                            .font(.callout)
                            .foregroundStyle(.red)
                    }

                    // 我的规则头部
                    HStack(alignment: .center) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text("我的规则")
                                .font(.title3.weight(.semibold))
                            Text("已启用 \(enabledCount) / \(rules.count) 条规则")
                                .font(.caption)
                                .foregroundStyle(.secondary)
                        }
                        Spacer()

                        Menu {
                            Button("导入规则文件…") { importYamlFile() }
                            Button("导出规则文件…") { exportYamlFile() }
                                .disabled(rules.isEmpty)
                        } label: {
                            Image(systemName: "ellipsis")
                                .font(.system(size: 13, weight: .semibold))
                                .foregroundStyle(.primary)
                                .frame(width: 34, height: 28)
                                .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 7))
                        }
                        .menuStyle(.borderlessButton)
                        .menuIndicator(.hidden)
                        .fixedSize()
                        .help("导入或导出规则")
                        .accessibilityLabel("更多操作")

                        Button {
                            showTypePicker = true
                        } label: {
                            Label("新建规则", systemImage: "plus")
                                .padding(.horizontal, 4)
                        }
                        .buttonStyle(.borderedProminent)
                        .controlSize(.large)
                    }

                    // 规则卡片列表 / 空态
                    if rules.isEmpty {
                        VStack(spacing: 10) {
                            Text("还没有构词规则，点右上角「新建规则」开始创建。")
                                .font(.callout)
                                .foregroundStyle(.secondary)
                        }
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 32)
                        .background(SyzygyTheme.cardSurface(syzygyActive: syzygyActive), in: RoundedRectangle(cornerRadius: 12))
                        .overlay(
                            RoundedRectangle(cornerRadius: 12)
                                .stroke(WorkshopPalette.cardBorder, lineWidth: 1)
                        )
                    } else {
                        VStack(spacing: 10) {
                            ForEach(rules) { rule in
                                ruleCard(rule)
                            }
                        }
                        Text("规则修改后自动生效，无需重新部署。")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .padding(.leading, 2)
                    }
                }
                .padding(.horizontal, 24)
                .padding(.vertical, 20)
            }

            Divider()

            // 底部栏（原型图 1）
            HStack {
                HStack(spacing: 6) {
                    Image(systemName: "sparkle")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    Text("让表达不止一种可能。")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                Button {
                    showTrySheet = true
                } label: {
                    HStack(spacing: 4) {
                        Text("试用规则")
                        Image(systemName: "arrow.up.right")
                            .font(.caption2)
                    }
                }
                .buttonStyle(.bordered)
                .disabled(enabledCount == 0)
            }
            .padding(.horizontal, 24)
            .padding(.vertical, 12)
        }
        .onAppear { loadRules() }
        // Step 1：类型选择弹窗（原型图 2）
        .sheet(isPresented: $showTypePicker) {
            RuleTypePickerSheet(
                onSelect: { mode in
                    showTypePicker = false
                    isCreatingNew = true
                    DispatchQueue.main.async {
                        editingRule = makeNewRule(mode: mode)
                    }
                },
                onCancel: { showTypePicker = false }
            )
        }
        // Step 2：规则编辑弹窗（原型图 3、4、5）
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
        // 试用规则轻弹窗
        .sheet(isPresented: $showTrySheet) {
            TryRulesSheet(rules: rules.filter(\.enabled)) {
                showTrySheet = false
            }
        }
        .alert("删除规则？", isPresented: Binding(
            get: { deletingRule != nil },
            set: { if !$0 { deletingRule = nil } }
        )) {
            Button("取消", role: .cancel) { deletingRule = nil }
            Button("删除", role: .destructive) {
                if let target = deletingRule {
                    rules.removeAll { $0.id == target.id }
                    persistRules()
                }
                deletingRule = nil
            }
        } message: {
            if let target = deletingRule {
                Text("删除后「\(target.displayTitle)」将不再触发。")
            }
        }
    }

    // 淡紫渐变 Hero Banner（去掉具体梗词例子，只保留抽象公式展示）
    private var heroBanner: some View {
        HStack(spacing: 20) {
            VStack(alignment: .leading, spacing: 8) {
                Text("SUZU · WORDS")
                    .font(.caption2.weight(.semibold))
                    .tracking(2.2)
                    .foregroundStyle(WorkshopPalette.brandPurple.opacity(0.85))
                Text("一个公式，无数种表达。")
                    .font(.system(size: 20, weight: .bold))
                Text("创造独属于你的表达方式。")
                    .font(.callout)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            HStack(spacing: 6) {
                Text("A").foregroundStyle(WorkshopPalette.brandPurple).fontWeight(.bold)
                Text("A").foregroundStyle(WorkshopPalette.brandPurple).fontWeight(.bold)
                Text("又").foregroundStyle(.secondary).fontWeight(.regular)
                Text("B").foregroundStyle(WorkshopPalette.brandPurple).fontWeight(.bold)
                Text("B").foregroundStyle(WorkshopPalette.brandPurple).fontWeight(.bold)
            }
            .font(.system(size: 16))
            .padding(.horizontal, 18)
            .padding(.vertical, 10)
            .background(Color(nsColor: .windowBackgroundColor).opacity(0.92), in: RoundedRectangle(cornerRadius: 10))
            .shadow(color: Color.black.opacity(0.04), radius: 4, y: 2)
        }
        .padding(.horizontal, 24)
        .padding(.vertical, 20)
        .background(WorkshopPalette.heroGradient, in: RoundedRectangle(cornerRadius: 14))
        .overlay(
            RoundedRectangle(cornerRadius: 14)
                .stroke(WorkshopPalette.brandPurple.opacity(0.14), lineWidth: 1)
        )
    }

    // 规则卡片（去掉重复的铅笔按钮，保留开关与三点菜单；通用示例展示）
    private func ruleCard(_ rule: WorkshopRule) -> some View {
        let pv = rule.previewResult(sampleWord: "")
        return HStack(spacing: 14) {
            Image(systemName: rule.mode.symbol)
                .font(.system(size: 16, weight: .medium))
                .foregroundStyle(WorkshopPalette.brandPurple)
                .frame(width: 40, height: 40)
                .background(WorkshopPalette.softPurpleBg, in: RoundedRectangle(cornerRadius: 10))
                .accessibilityHidden(true)

            VStack(alignment: .leading, spacing: 5) {
                HStack(spacing: 8) {
                    Text(rule.displayTitle)
                        .font(.body.weight(.semibold))
                    Text(rule.mode.rawValue)
                        .font(.caption2.weight(.medium))
                        .padding(.horizontal, 7)
                        .padding(.vertical, 2)
                        .background(Color.primary.opacity(0.06), in: RoundedRectangle(cornerRadius: 5))
                        .foregroundStyle(.secondary)
                }

                Text(rule.formulaDisplayString)
                    .font(.system(size: 15, weight: .bold))
                    .foregroundStyle(WorkshopPalette.brandPurple)

                HStack(spacing: 6) {
                    Text("\(pv.source) → ")
                        .foregroundStyle(.secondary)
                    + Text(pv.surface)
                        .foregroundStyle(.primary)
                        .fontWeight(.medium)
                    if rule.restoreContext && rule.mode != .alias {
                        Text("·")
                            .foregroundStyle(.tertiary)
                        HStack(spacing: 3) {
                            Image(systemName: "sparkle")
                                .font(.system(size: 9))
                            Text("AI 按原词理解")
                        }
                        .foregroundStyle(.secondary)
                    }
                }
                .font(.caption)
            }
            .opacity(rule.enabled ? 1.0 : 0.48)

            Spacer()

            HStack(spacing: 10) {
                Toggle("", isOn: Binding(
                    get: { rule.enabled },
                    set: { on in
                        if let idx = rules.firstIndex(where: { $0.id == rule.id }) {
                            rules[idx].enabled = on
                            persistRules()
                        }
                    }
                ))
                .labelsHidden()
                .toggleStyle(.switch)
                .controlSize(.small)
                .accessibilityLabel("启用或停用 \(rule.displayTitle)")

                Menu {
                    Button("编辑规则") {
                        isCreatingNew = false
                        editingRule = rule
                    }
                    Divider()
                    Button("删除规则", role: .destructive) {
                        deletingRule = rule
                    }
                } label: {
                    Image(systemName: "ellipsis")
                        .font(.system(size: 14, weight: .medium))
                        .foregroundStyle(.secondary)
                        .frame(width: 28, height: 28)
                        .contentShape(Rectangle())
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .accessibilityLabel("更多操作")
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
        .background(SyzygyTheme.cardSurface(syzygyActive: syzygyActive), in: RoundedRectangle(cornerRadius: 12))
        .overlay(
            RoundedRectangle(cornerRadius: 12)
                .stroke(WorkshopPalette.cardBorder, lineWidth: 1)
        )
    }

    private func makeNewRule(mode: FormulaRuleMode) -> WorkshopRule {
        let rid = "rule-\(rules.count + 1)"
        switch mode {
        case .inverse:
            return WorkshopRule(
                ruleId: rid,
                mode: .inverse,
                tokens: [
                    .init(kind: .var1), .init(kind: .var1),
                    .init(kind: .literal(text: "又", pinyin: "you")),
                    .init(kind: .var2), .init(kind: .var2),
                ],
                restoreContext: true
            )
        case .wordSet:
            return WorkshopRule(
                ruleId: rid,
                mode: .wordSet,
                tokens: [
                    .init(kind: .var1), .init(kind: .var1),
                    .init(kind: .literal(text: "又", pinyin: "you")),
                    .init(kind: .var2), .init(kind: .var2),
                ],
                setName: "set_\(rules.count + 1)",
                setEntries: [],
                restoreContext: true
            )
        case .alias:
            return WorkshopRule(
                ruleId: rid,
                mode: .alias,
                restoreContext: false
            )
        }
    }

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
        persistRules()
    }

    private func persistRules() {
        let yaml = WorkshopCodec.serialize(rules)
        do {
            _ = try SettingsBridge.saveFormulaYaml(userDataDir: userDir, text: yaml)
            errorText = nil
        } catch {
            errorText = error.localizedDescription
            loadRules()
        }
    }

    private func importYamlFile() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.yaml, .plainText]
        panel.canChooseDirectories = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        do {
            let text = try String(contentsOf: url, encoding: .utf8)
            _ = try SettingsBridge.saveFormulaYaml(userDataDir: userDir, text: text)
            loadRules()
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
        do {
            try WorkshopCodec.serialize(rules).write(to: url, atomically: true, encoding: .utf8)
            errorText = nil
        } catch {
            errorText = "导出失败：\(error.localizedDescription)"
        }
    }
}

// MARK: - Step 1：类型选择弹窗（1:1 还原原型图 2）

private struct RuleTypePickerSheet: View {
    let onSelect: (FormulaRuleMode) -> Void
    let onCancel: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Text("新建规则")
                    .font(.headline)
                Spacer()
                Button(action: onCancel) {
                    Image(systemName: "xmark")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(.secondary)
                        .frame(width: 24, height: 24)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("关闭")
            }
            .padding(.horizontal, 22)
            .padding(.vertical, 16)

            Divider()

            VStack(alignment: .leading, spacing: 14) {
                Text("选择你想创造的表达方式。")
                    .font(.callout)
                    .foregroundStyle(.secondary)

                typeCard(
                    mode: .inverse,
                    description: "让任意二字词按你的公式变换。",
                    example: "二字原词 → 衍生表达"
                )
                typeCard(
                    mode: .wordSet,
                    description: "为指定的一组词语套用同一个公式。",
                    example: "自定义词集 → 衍生表达"
                )
                typeCard(
                    mode: .alias,
                    description: "为自定义文字指定输入拼音。",
                    example: "指定拼音 → 目标文字"
                )
            }
            .padding(22)

            Divider()

            HStack {
                Button("取消", action: onCancel)
                    .keyboardShortcut(.cancelAction)
                Spacer()
            }
            .padding(.horizontal, 22)
            .padding(.vertical, 14)
        }
        .frame(width: 440)
    }

    private func typeCard(mode: FormulaRuleMode, description: String, example: String) -> some View {
        Button {
            onSelect(mode)
        } label: {
            HStack(spacing: 14) {
                Image(systemName: mode.symbol)
                    .font(.system(size: 16, weight: .medium))
                    .foregroundStyle(WorkshopPalette.brandPurple)
                    .frame(width: 42, height: 42)
                    .background(WorkshopPalette.softPurpleBg, in: RoundedRectangle(cornerRadius: 10))

                VStack(alignment: .leading, spacing: 4) {
                    Text(mode.rawValue)
                        .font(.body.weight(.semibold))
                        .foregroundStyle(.primary)
                    Text(description)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                    Text(example)
                        .font(.caption)
                        .foregroundStyle(WorkshopPalette.brandPurple)
                }

                Spacer()

                Image(systemName: "chevron.right")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.tertiary)
            }
            .padding(14)
            .background(Color(nsColor: .controlBackgroundColor), in: RoundedRectangle(cornerRadius: 12))
            .overlay(
                RoundedRectangle(cornerRadius: 12)
                    .stroke(WorkshopPalette.cardBorder, lineWidth: 1)
            )
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}

// MARK: - 拖拽排序积木块（原型图 3、4）

private struct DraggableTokenBlock: View {
    let token: FormulaTokenItem
    let onRemove: () -> Void

    var body: some View {
        HStack(spacing: 5) {
            Text(token.shortFormulaText)
                .font(.system(size: 13.5, weight: .semibold))
                .foregroundStyle(foregroundColor)
            Button(action: onRemove) {
                Image(systemName: "xmark")
                    .font(.system(size: 8.5, weight: .bold))
                    .foregroundStyle(foregroundColor.opacity(0.65))
            }
            .buttonStyle(.plain)
            .accessibilityLabel("移除 \(token.shortFormulaText)")
        }
        .padding(.horizontal, 9)
        .padding(.vertical, 4)
        .background(backgroundColor, in: RoundedRectangle(cornerRadius: 7))
    }

    private var backgroundColor: Color {
        switch token.kind {
        case .var1: return WorkshopPalette.softPurpleStrongBg
        case .var2: return WorkshopPalette.softBlueBg
        case .literal: return Color.primary.opacity(0.08)
        }
    }

    private var foregroundColor: Color {
        switch token.kind {
        case .var1: return WorkshopPalette.brandPurple
        case .var2: return WorkshopPalette.softBlueText
        case .literal: return Color.primary
        }
    }
}

private struct TokenDropDelegate: DropDelegate {
    let target: FormulaTokenItem
    @Binding var tokens: [FormulaTokenItem]
    @Binding var dragging: FormulaTokenItem?

    func dropEntered(info: DropInfo) {
        guard let dragging, dragging.id != target.id,
              let from = tokens.firstIndex(where: { $0.id == dragging.id }),
              let to = tokens.firstIndex(where: { $0.id == target.id }) else { return }
        withAnimation(.easeInOut(duration: 0.15)) {
            tokens.move(fromOffsets: IndexSet(integer: from), toOffset: to > from ? to + 1 : to)
        }
    }

    func performDrop(info: DropInfo) -> Bool {
        dragging = nil
        return true
    }
}

// MARK: - Step 2：规则编辑弹窗（1:1 还原原型图 3、4、5）

private enum PinyinHelper {
    /// 将中文转为 Rime 全拼（空格分隔音节，ü 转 v）
    static func autoPinyin(for text: String) -> String {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return "" }
        guard let latin = trimmed.applyingTransform(.mandarinToLatin, reverse: false) else {
            return ""
        }
        let vFixed = latin
            .replacingOccurrences(of: "ǖ", with: "v")
            .replacingOccurrences(of: "ǘ", with: "v")
            .replacingOccurrences(of: "ǚ", with: "v")
            .replacingOccurrences(of: "ǜ", with: "v")
            .replacingOccurrences(of: "ü", with: "v")
        let stripped = vFixed.applyingTransform(.stripDiacritics, reverse: false) ?? vFixed
        let tokens = stripped
            .lowercased()
            .split(whereSeparator: { !$0.isASCII || !$0.isLetter })
            .map(String.init)
            .filter { !$0.isEmpty }
        return tokens.joined(separator: " ")
    }

    static func isPinyinToken(_ s: Substring) -> Bool {
        !s.isEmpty && s.allSatisfy { $0.isASCII && $0.isLetter }
    }
}

private struct RuleEditorSheet: View {
    @State private var draft: WorkshopRule
    let existingRules: [WorkshopRule]
    let isNew: Bool
    let onSave: (WorkshopRule) -> Void
    let onCancel: () -> Void

    @State private var litText: String = ""
    @State private var litPinyin: String = ""
    @State private var litPinyinManual: Bool = false
    @State private var sampleWord: String = ""
    @State private var wordSetBulkText: String = ""
    @State private var draggingToken: FormulaTokenItem?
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
        let bulk = initialRule.setEntries.map { e in
            let auto = PinyinHelper.autoPinyin(for: e.word)
            return (e.pinyin.isEmpty || e.pinyin == auto) ? e.word : "\(e.word) \(e.pinyin)"
        }.joined(separator: "\n")
        _wordSetBulkText = State(initialValue: bulk)
    }

    private var canSave: Bool {
        validation?.ok == true
    }

    var body: some View {
        VStack(spacing: 0) {
            // 标题栏 + 右上角普通灰色类型文字
            HStack {
                Text(isNew ? "新建规则" : "编辑规则")
                    .font(.headline)
                Spacer()
                Text(draft.mode.rawValue)
                    .font(.subheadline)
                    .foregroundStyle(.secondary)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 14)

            Divider()

            VStack(alignment: .leading, spacing: 14) {
                // 规则名称：标签与输入框同行
                HStack(spacing: 12) {
                    Text("规则名称")
                        .font(.subheadline.weight(.medium))
                    TextField("选填，便于识别", text: $draft.name)
                        .textFieldStyle(.roundedBorder)
                }

                if draft.mode == .alias {
                    aliasFieldsSection
                } else {
                    formulaBuilderSection
                    if draft.mode == .wordSet {
                        wordSetBulkSection
                    }
                }

                compactPreviewAndSemanticSection
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 16)

            Divider()

            HStack {
                Button("取消", action: onCancel)
                    .keyboardShortcut(.cancelAction)
                Spacer()
                Button(isNew ? "创建规则" : "保存修改") {
                    onSave(draft)
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(!canSave)
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 12)
        }
        .background(
            Color.clear
                .contentShape(Rectangle())
                .onTapGesture { dismissFocus() }
        )
        .frame(width: 540)
        .fixedSize(horizontal: false, vertical: true)
        .onAppear {
            runValidation()
            clearInitialFocus()
        }
        .onChange(of: draft) { runValidation() }
    }

    @MainActor
    private func dismissFocus() {
        for window in NSApp.windows where window.isSheet || window.isKeyWindow {
            if window.firstResponder is NSTextView || window.firstResponder is NSTextField {
                window.makeFirstResponder(nil)
            }
        }
    }

    private func clearInitialFocus() {
        Task { @MainActor in
            dismissFocus()
            try? await Task.sleep(nanoseconds: 80_000_000)
            dismissFocus()
        }
    }

    // 构词公式积木区（紧凑尺寸）
    private var formulaBuilderSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("构词公式")
                    .font(.subheadline.weight(.medium))
                Spacer()
                HStack(spacing: 5) {
                    presetChip("AA又BB", active: draft.formulaDisplayString == "AA又BB") {
                        draft.tokens = [
                            .init(kind: .var1), .init(kind: .var1),
                            .init(kind: .literal(text: "又", pinyin: "you")),
                            .init(kind: .var2), .init(kind: .var2),
                        ]
                    }
                    presetChip("AABB", active: draft.formulaDisplayString == "AABB") {
                        draft.tokens = [
                            .init(kind: .var1), .init(kind: .var1),
                            .init(kind: .var2), .init(kind: .var2),
                        ]
                    }
                    presetChip("A里AB", active: draft.formulaDisplayString == "A里AB") {
                        draft.tokens = [
                            .init(kind: .var1),
                            .init(kind: .literal(text: "里", pinyin: "li")),
                            .init(kind: .var1), .init(kind: .var2),
                        ]
                    }
                    presetChip("A不AB", active: draft.formulaDisplayString == "A不AB") {
                        draft.tokens = [
                            .init(kind: .var1),
                            .init(kind: .literal(text: "不", pinyin: "bu")),
                            .init(kind: .var1), .init(kind: .var2),
                        ]
                    }
                }
            }

            // 可拖拽排序的积木画布
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    if draft.tokens.isEmpty {
                        Text("点击下方 + A、+ B 或插入固定文字拼装公式")
                            .font(.callout)
                            .foregroundStyle(.tertiary)
                    } else {
                        ForEach(draft.tokens) { tok in
                            DraggableTokenBlock(token: tok) {
                                draft.tokens.removeAll { $0.id == tok.id }
                            }
                            .onDrag {
                                draggingToken = tok
                                return NSItemProvider(object: tok.id.uuidString as NSString)
                            }
                            .onDrop(
                                of: [UTType.text],
                                delegate: TokenDropDelegate(
                                    target: tok,
                                    tokens: $draft.tokens,
                                    dragging: $draggingToken
                                )
                            )
                        }
                    }
                }
                .padding(.horizontal, 10)
                .padding(.vertical, 7)
            }
            .frame(maxWidth: .infinity, minHeight: 42, alignment: .leading)
            .background(Color.primary.opacity(0.03), in: RoundedRectangle(cornerRadius: 8))
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(WorkshopPalette.cardBorder, lineWidth: 1)
            )

            // 插入工具栏
            HStack(spacing: 7) {
                Button {
                    dismissFocus()
                    draft.tokens.append(.init(kind: .var1))
                } label: {
                    Text("+ A")
                        .font(.callout.weight(.semibold))
                        .foregroundStyle(WorkshopPalette.brandPurple)
                        .padding(.horizontal, 9)
                        .padding(.vertical, 4)
                        .background(WorkshopPalette.softPurpleBg, in: RoundedRectangle(cornerRadius: 6))
                }
                .buttonStyle(.plain)

                Button {
                    dismissFocus()
                    draft.tokens.append(.init(kind: .var2))
                } label: {
                    Text("+ B")
                        .font(.callout.weight(.semibold))
                        .foregroundStyle(WorkshopPalette.softBlueText)
                        .padding(.horizontal, 9)
                        .padding(.vertical, 4)
                        .background(WorkshopPalette.softBlueBg, in: RoundedRectangle(cornerRadius: 6))
                }
                .buttonStyle(.plain)

                TextField("固定文字", text: $litText)
                    .textFieldStyle(.roundedBorder)
                    .onChange(of: litText) { _, newValue in
                        if newValue.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                            litPinyin = ""
                            litPinyinManual = false
                        } else if !litPinyinManual {
                            litPinyin = PinyinHelper.autoPinyin(for: newValue)
                        }
                    }

                TextField("读音", text: $litPinyin)
                    .textFieldStyle(.roundedBorder)
                    .frame(width: 84)
                    .onChange(of: litPinyin) { _, newValue in
                        let auto = PinyinHelper.autoPinyin(for: litText)
                        if newValue != auto && !newValue.isEmpty {
                            litPinyinManual = true
                        }
                    }

                Button("插入") {
                    let t = litText.trimmingCharacters(in: .whitespacesAndNewlines)
                    let p = litPinyin.trimmingCharacters(in: .whitespacesAndNewlines)
                    let finalPinyin = p.isEmpty ? PinyinHelper.autoPinyin(for: t) : p
                    guard !t.isEmpty, !finalPinyin.isEmpty else { return }
                    draft.tokens.append(.init(kind: .literal(text: t, pinyin: finalPinyin)))
                    litText = ""
                    litPinyin = ""
                    litPinyinManual = false
                }
                .buttonStyle(.bordered)
                .disabled(litText.trimmingCharacters(in: .whitespaces).isEmpty ||
                          (litPinyin.trimmingCharacters(in: .whitespaces).isEmpty &&
                           PinyinHelper.autoPinyin(for: litText).isEmpty))
            }

            Text("A、B 分别代表原词的第一、第二个字，支持拖动排序。")
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }

    private func presetChip(_ label: String, active: Bool, action: @escaping () -> Void) -> some View {
        Button {
            dismissFocus()
            action()
        } label: {
            Text(label)
        }
            .buttonStyle(.plain)
            .font(.caption.weight(active ? .medium : .regular))
            .foregroundStyle(active ? WorkshopPalette.brandPurple : .secondary)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(
                active ? WorkshopPalette.softPurpleBg : Color.primary.opacity(0.03),
                in: RoundedRectangle(cornerRadius: 6)
            )
    }

    // 应用词集多行输入区
    private var wordSetBulkSection: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("应用词集")
                .font(.subheadline.weight(.medium))
            ZStack(alignment: .topLeading) {
                TextEditor(text: $wordSetBulkText)
                    .font(.body)
                    .scrollContentBackground(.hidden)
                    .padding(6)
                    .onChange(of: wordSetBulkText) { _, text in
                        syncWordSetFromText(text)
                    }
                if wordSetBulkText.isEmpty {
                    Text("输入词语，空格或换行分隔（自动识别拼音，多音字可在行内词后附拼音）")
                        .font(.body)
                        .foregroundStyle(.tertiary)
                        .padding(.horizontal, 11)
                        .padding(.vertical, 10)
                        .allowsHitTesting(false)
                }
            }
            .frame(height: 72)
            .background(Color(nsColor: .textBackgroundColor), in: RoundedRectangle(cornerRadius: 8))
            .overlay(
                RoundedRectangle(cornerRadius: 8)
                    .stroke(Color.primary.opacity(0.14), lineWidth: 1)
            )
        }
    }

    private func syncWordSetFromText(_ text: String) {
        let separators = CharacterSet.whitespaces.union(CharacterSet(charactersIn: ",，、;；"))
        var entries: [FormulaWordEntry] = []
        for raw in text.components(separatedBy: .newlines) {
            let trimmed = raw.trimmingCharacters(in: .whitespaces)
            if trimmed.isEmpty { continue }
            let wsParts = trimmed.split(whereSeparator: \.isWhitespace)
            if wsParts.count >= 2 && wsParts.dropFirst().allSatisfy({ PinyinHelper.isPinyinToken($0) }) {
                let word = String(wsParts[0])
                let py = wsParts.dropFirst().map { $0.lowercased() }.joined(separator: " ")
                entries.append(FormulaWordEntry(word: word, pinyin: py))
            } else {
                let words = trimmed.components(separatedBy: separators).filter { !$0.isEmpty }
                for w in words {
                    entries.append(FormulaWordEntry(word: w, pinyin: PinyinHelper.autoPinyin(for: w)))
                }
            }
        }
        draft.setEntries = entries
    }

    // 指定读音区
    private var aliasFieldsSection: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 12) {
                Text("输出文字")
                    .font(.subheadline.weight(.medium))
                TextField("输入想要的文字", text: $draft.aliasSurface)
                    .textFieldStyle(.roundedBorder)
            }
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 12) {
                    Text("对应拼音")
                        .font(.subheadline.weight(.medium))
                    TextField("输入空格分隔的拼音", text: $draft.aliasSpelling)
                        .textFieldStyle(.roundedBorder)
                }
                Text("音节之间使用空格分隔。")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .padding(.leading, 68)
            }
        }
    }

    // 单行淡紫预览条（#F3EFFB / 深色 8% 紫，无上方分割线）+ 合并后的 AI 语境说明
    private var compactPreviewAndSemanticSection: some View {
        let pv = draft.previewResult(sampleWord: sampleWord)
        return VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 10) {
                HStack(spacing: 5) {
                    Image(systemName: "eye")
                        .font(.system(size: 12, weight: .medium))
                    Text("预览")
                        .font(.subheadline.weight(.medium))
                }
                .foregroundStyle(WorkshopPalette.brandPurple.opacity(0.88))

                if draft.mode == .alias {
                    Text(pv.source)
                        .font(.subheadline)
                        .foregroundStyle(.secondary)
                } else {
                    TextField(draft.mode == .inverse ? "输入二字词" : "输入试打词", text: $sampleWord)
                        .textFieldStyle(.roundedBorder)
                        .frame(width: 100)
                }

                Text("→")
                    .font(.subheadline)
                    .foregroundStyle(WorkshopPalette.brandPurple.opacity(0.5))

                if let hint = pv.hint {
                    Text(hint)
                        .font(.caption)
                        .foregroundStyle(.orange)
                } else {
                    Text(pv.surface)
                        .font(.subheadline.weight(.semibold))
                        .foregroundStyle(WorkshopPalette.brandPurple)
                }

                Spacer()
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 8)
            .frame(minHeight: 42)
            .background(WorkshopPalette.previewStripBg, in: RoundedRectangle(cornerRadius: 8))

            if draft.mode != .alias {
                VStack(alignment: .leading, spacing: 3) {
                    Toggle("保留原词语义", isOn: $draft.restoreContext)
                        .toggleStyle(.checkbox)
                        .font(.subheadline.weight(.medium))
                        .onChange(of: draft.restoreContext) { dismissFocus() }
                    Text(semanticCaption(for: pv))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .padding(.leading, 20)
                }
            }

            // 核心校验反馈（仅存在错误或提示时显示）
            if let v = validation {
                if !v.errors.isEmpty {
                    VStack(alignment: .leading, spacing: 3) {
                        ForEach(v.errors) { e in
                            Label(e.message, systemImage: "exclamationmark.triangle.fill")
                                .font(.caption)
                                .foregroundStyle(.red)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                    }
                } else if !v.warnings.isEmpty {
                    VStack(alignment: .leading, spacing: 3) {
                        ForEach(v.warnings) { w in
                            Label(w.message, systemImage: "info.circle.fill")
                                .font(.caption)
                                .foregroundStyle(.orange)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                    }
                }
            }
        }
    }

    private func semanticCaption(for pv: (source: String, surface: String, semantic: String?, hint: String?)) -> String {
        if !draft.restoreContext {
            return "AI 将直接按衍生词理解后续输入。"
        }
        if pv.hint == nil && !pv.source.isEmpty && pv.source != "AB" && pv.source != "A" {
            return "AI 将按“\(pv.source)”理解后续输入。"
        }
        return "AI 将按原词理解后续输入。"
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

// MARK: - 「试用规则 ↗」快捷体验框

private struct TryRulesSheet: View {
    let rules: [WorkshopRule]
    let onClose: () -> Void
    @State private var inputText: String = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack {
                Text("试用规则")
                    .font(.headline)
                Spacer()
                Button(action: onClose) {
                    Image(systemName: "xmark")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
            }

            Text("切换到 Suzu 输入法后，直接在下方输入框里试打你配置的拼音。")
                .font(.callout)
                .foregroundStyle(.secondary)

            TextField("在这里试打拼音…", text: $inputText)
                .textFieldStyle(.roundedBorder)
                .font(.title3)

            if !rules.isEmpty {
                VStack(alignment: .leading, spacing: 6) {
                    Text("当前已启用规则")
                        .font(.caption.weight(.medium))
                        .foregroundStyle(.secondary)
                    ForEach(rules) { r in
                        HStack {
                            Text(r.displayTitle).font(.callout.weight(.medium))
                            Spacer()
                            Text(r.formulaDisplayString)
                                .font(.callout.weight(.semibold))
                                .foregroundStyle(WorkshopPalette.brandPurple)
                        }
                    }
                }
                .padding(12)
                .background(WorkshopPalette.previewCardBg, in: RoundedRectangle(cornerRadius: 10))
            }

            HStack {
                Spacer()
                Button("完成", action: onClose)
                    .buttonStyle(.borderedProminent)
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(22)
        .frame(width: 420)
    }
}
