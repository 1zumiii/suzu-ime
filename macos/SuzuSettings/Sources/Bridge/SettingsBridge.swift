import Foundation

enum SettingFieldType: String, Decodable {
    case bool
    case int
    case float
    case key
    /// 下拉框：值是选项下标，选项文字在 options 里
    case choice
}

enum SettingValue: Equatable, Codable {
    case bool(Bool)
    case number(Double)
    case string(String)

    init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if let b = try? container.decode(Bool.self) {
            self = .bool(b)
        } else if let n = try? container.decode(Double.self) {
            self = .number(n)
        } else if let s = try? container.decode(String.self) {
            self = .string(s)
        } else {
            throw DecodingError.typeMismatch(
                SettingValue.self,
                DecodingError.Context(codingPath: decoder.codingPath, debugDescription: "Expected bool, number or string")
            )
        }
    }

    func encode(to encoder: Encoder) throws {
        var container = encoder.singleValueContainer()
        switch self {
        case .bool(let b): try container.encode(b)
        case .number(let n): try container.encode(n)
        case .string(let s): try container.encode(s)
        }
    }

    var boolValue: Bool {
        if case .bool(let b) = self { return b }
        if case .number(let n) = self { return n != 0 }
        return false
    }

    var doubleValue: Double {
        if case .number(let n) = self { return n }
        if case .bool(let b) = self { return b ? 1 : 0 }
        return 0
    }

    var stringValue: String {
        if case .string(let s) = self { return s }
        return ""
    }
}

struct SettingField: Identifiable, Decodable {
    let key: String
    let group: String
    let type: SettingFieldType
    let label: String
    let help: String
    let defaultValue: SettingValue
    let min: Double?
    let max: Double?
    let step: Double?
    let safe: Bool?
    let options: [String]?
    /// 有它时设置值是这里的字符串，与 options 一一对应；没有时设置值是下标
    let values: [String]?
    /// 各选项的说明，设置页按当前选项显示
    let optionHelp: [String]?
    /// 输入工具的触发词示例
    let keys: [String]?
    /// 跟设备走的字段：设置备份与设备同步不带
    let device: Bool?

    var id: String { key }
    static let fuzzyPreferenceKey = "llm_rerank/unified/fp"
    static let mixedModeKey = "llm_rerank/mixed_mode"
    static let shuangpinKey = "suzu_shuangpin/scheme"
    /// 形码方案（五笔等）的标识，空为不用。选了它就不看双拼方案，双拼方案只管其中的临时拼音怎么打
    static let codeSchemeKey = "suzu_table/scheme"
    /// 形码的各项设置都以它开头
    static let codePrefix = "suzu_table/"
    static let phrasesKey = "suzu_personal/phrases"
    /// 双拼时输入码显示按键字母：换编码显示规则，双拼下要重新部署
    static let shuangpinRawPreeditKey = "suzu_shuangpin/raw_preedit"
    static let mixedAmbiguousKey = "llm_rerank/mixed_ambiguous"
    /// 混输模式“大小写”的下标；增强英文识别只在这一档生效
    static let mixedModeBoth = 2
    /// 输入工具的开关列在“快捷键与工具”页，不在“输入功能”页
    static let toolsGroup = "输入工具"
    var isFuzzyPair: Bool { key.hasPrefix("suzu_fuzzy/") }
    var helpText: String { help }

    /// 输入功能和快捷键页的设置项。
    var isSafe: Bool { safe ?? false }
    var isDeviceOnly: Bool { device ?? false }

    enum CodingKeys: String, CodingKey {
        case key, group, type, label, help
        case defaultValue = "default"
        case min, max, step, safe, options, values, device, keys
        case optionHelp = "option_help"
    }
}

enum SettingsBridgeError: LocalizedError {
    case coreFailed(SuzuStatus)
    case validationFailed([String: String])
    case invalidJSON(String)

    var errorDescription: String? {
        switch self {
        case .coreFailed(let status):
            return String(localized: "设置核心调用失败（错误码 \(status.rawValue)）")
        case .validationFailed(let errs):
            return errs.values.sorted().joined(separator: "；")
        case .invalidJSON(let msg):
            return String(localized: "设置数据解析失败：\(msg)")
        }
    }
}

enum SettingsBridge {
    static let deployNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.deploy")
    static let syncNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.sync")
    static let settingsChangedNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.settingsChanged")
    static let emojiFileName = "emoji_custom.txt"
    static let formulaFileName = "suzu_variants.yaml"
    private static let emojiHeader = "# 候选映射：每行“键<Tab>候选”，候选可以是表情或任意文字，多个用空格隔开。键全是小写字母时按拼音匹配输入，否则按词匹配候选。\n"

    static var defaultUserDataDir: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Suzu", isDirectory: true)
    }

    /// 形码方案在两个目录的 tables 里找；没有内置数据时（单独运行）只列用户目录里的
    static func describeFields(userDataDir: URL = defaultUserDataDir, sharedDataDir: URL? = DictStore.locateSharedData()) throws -> [SettingField] {
        var ptr: UnsafeMutablePointer<CChar>?
        let status = suzu_settings_describe_all_json(userDataDir.path, sharedDataDir?.path ?? "", &ptr)
        guard status == SUZU_OK, let ptr else {
            throw SettingsBridgeError.coreFailed(status)
        }
        defer { suzu_string_free(ptr) }
        let data = Data(String(cString: ptr).utf8)
        do {
            return try JSONDecoder().decode([SettingField].self, from: data)
        } catch {
            throw SettingsBridgeError.invalidJSON(error.localizedDescription)
        }
    }

    static func readValues(userDataDir: URL) throws -> [String: SettingValue] {
        try FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        var ptr: UnsafeMutablePointer<CChar>?
        let status = userDataDir.path.withCString { suzu_settings_read_json($0, &ptr) }
        guard status == SUZU_OK, let ptr else {
            throw SettingsBridgeError.coreFailed(status)
        }
        defer { suzu_string_free(ptr) }
        let data = Data(String(cString: ptr).utf8)
        do {
            return try JSONDecoder().decode([String: SettingValue].self, from: data)
        } catch {
            throw SettingsBridgeError.invalidJSON(error.localizedDescription)
        }
    }

    static func writeChanges(userDataDir: URL, changes: [String: SettingValue?]) throws {
        try FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        var payload: [String: Any] = [:]
        for (k, v) in changes {
            if let v {
                switch v {
                case .bool(let b): payload[k] = b
                case .number(let n): payload[k] = n
                case .string(let s): payload[k] = s
                }
            } else {
                payload[k] = NSNull()
            }
        }
        let jsonData = try JSONSerialization.data(withJSONObject: payload, options: [.sortedKeys])
        guard let jsonString = String(data: jsonData, encoding: .utf8) else {
            throw SettingsBridgeError.invalidJSON(String(localized: "无法编码 JSON"))
        }

        var errPtr: UnsafeMutablePointer<CChar>?
        let status = userDataDir.path.withCString { dirC in
            jsonString.withCString { bodyC in
                suzu_settings_write_json(dirC, bodyC, &errPtr)
            }
        }
        defer { if let errPtr { suzu_string_free(errPtr) } }

        if status == SUZU_E_VALIDATION {
            if let errPtr,
               let errData = String(cString: errPtr).data(using: .utf8),
               let dict = try? JSONDecoder().decode([String: String].self, from: errData) {
                throw SettingsBridgeError.validationFailed(dict)
            }
            throw SettingsBridgeError.validationFailed(["_": String(localized: "参数校验未通过")])
        }
        guard status == SUZU_OK else {
            throw SettingsBridgeError.coreFailed(status)
        }
    }

    static func notifyDeploy(fuzzyPairsChanged: Bool = false, rebuildIndex: Bool = false) {
        DistributedNotificationCenter.default().postNotificationName(
            deployNotification,
            object: nil,
            userInfo: ["fuzzyPairsChanged": fuzzyPairsChanged, "rebuildIndex": rebuildIndex],
            deliverImmediately: true
        )
    }

    static func notifySettingsChanged() {
        DistributedNotificationCenter.default().postNotificationName(
            settingsChangedNotification,
            object: nil,
            userInfo: nil,
            deliverImmediately: true
        )
    }

    static func notifySync() {
        DistributedNotificationCenter.default().postNotificationName(
            syncNotification,
            object: nil,
            userInfo: nil,
            deliverImmediately: true
        )
    }

    // MARK: - 候选映射（emoji_custom.txt，与 suzu_settings.py 格式一致）

    struct EmojiEntry: Identifiable, Equatable {
        let id: UUID
        var key: String
        var candidates: String

        init(id: UUID = UUID(), key: String = "", candidates: String = "") {
            self.id = id
            self.key = key
            self.candidates = candidates
        }
    }

    static func normalizeEmojiKey(_ raw: String) -> String? {
        let s = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !s.isEmpty, !s.contains("\t"), !s.contains("\n"), !s.contains("\r") else { return nil }
        let letters = s.replacingOccurrences(of: "'", with: "").replacingOccurrences(of: " ", with: "")
        if !letters.isEmpty, letters.unicodeScalars.allSatisfy({
            ($0.value >= 0x41 && $0.value <= 0x5A) || ($0.value >= 0x61 && $0.value <= 0x7A)
        }) {
            return letters.lowercased()
        }
        return s
    }

    static func normalizeEmojiCandidates(_ raw: String) -> String? {
        guard !raw.contains("\t") else { return nil }
        let parts = raw.components(separatedBy: .whitespacesAndNewlines).filter { !$0.isEmpty }
        guard !parts.isEmpty else { return nil }
        return parts.joined(separator: " ")
    }

    static func loadEmojiEntries(userDataDir: URL) -> [EmojiEntry] {
        let url = userDataDir.appendingPathComponent(emojiFileName, isDirectory: false)
        guard let text = try? String(contentsOf: url, encoding: .utf8) else { return [] }
        var out: [EmojiEntry] = []
        for rawLine in text.components(separatedBy: .newlines) {
            let trimmed = rawLine.trimmingCharacters(in: .whitespacesAndNewlines)
            if trimmed.isEmpty || trimmed.hasPrefix("#") { continue }
            let cols = rawLine.split(separator: "\t", maxSplits: 1, omittingEmptySubsequences: false)
            guard cols.count == 2 else { continue }
            let k = String(cols[0]).trimmingCharacters(in: .whitespacesAndNewlines)
            let v = String(cols[1]).trimmingCharacters(in: .whitespacesAndNewlines)
            if !k.isEmpty && !v.isEmpty {
                out.append(EmojiEntry(key: k, candidates: v))
            }
        }
        return out
    }

    static func saveEmojiEntries(userDataDir: URL, entries: [EmojiEntry]) throws -> Int {
        try FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        var lines: [String] = []
        for entry in entries {
            let rk = entry.key.trimmingCharacters(in: .whitespacesAndNewlines)
            let rv = entry.candidates.trimmingCharacters(in: .whitespacesAndNewlines)
            if rk.isEmpty && rv.isEmpty { continue }
            guard let k = normalizeEmojiKey(entry.key),
                  let v = normalizeEmojiCandidates(entry.candidates) else {
                throw SettingsBridgeError.validationFailed(["emoji": String(localized: "每一行都要有键和候选，且不能含 Tab 或换行")])
            }
            lines.append("\(k)\t\(v)\n")
        }
        let body = emojiHeader + lines.joined()
        let url = userDataDir.appendingPathComponent(emojiFileName, isDirectory: false)
        try body.write(to: url, atomically: true, encoding: .utf8)
        return lines.count
    }

    // MARK: - 造词工坊（suzu_variants.yaml，校验与预览直接复用核心逻辑）

    struct FormulaDiagnostic: Identifiable, Decodable, Equatable {
        let line: Int
        let code: String
        let message: String
        var id: String { "\(line)-\(code)-\(message)" }
    }

    struct FormulaPreviewItem: Identifiable, Decodable, Equatable {
        let rule_id: String
        let kind: String
        let spelling: String
        let compact_spelling: String
        let surface: String
        let semantic: String
        let has_conflict: Bool
        let conflict_note: String
        var id: String { "\(rule_id)-\(spelling)-\(surface)-\(semantic)" }
    }

    struct FormulaStats: Decodable, Equatable {
        let compiled_items: Int
        let inverse_rules: Int
    }

    struct FormulaValidationResult: Decodable, Equatable {
        let ok: Bool
        let errors: [FormulaDiagnostic]
        let warnings: [FormulaDiagnostic]
        let previews: [FormulaPreviewItem]
        let stats: FormulaStats
    }

    static func validateFormulaYaml(_ yaml: String) throws -> FormulaValidationResult {
        var ptr: UnsafeMutablePointer<CChar>?
        let status = yaml.withCString { cstr in
            suzu_formula_validate_json(cstr, &ptr)
        }
        guard status == SUZU_OK, let ptr else {
            throw SettingsBridgeError.coreFailed(status)
        }
        defer { suzu_string_free(ptr) }
        let json = String(cString: ptr)
        guard let data = json.data(using: .utf8) else {
            throw SettingsBridgeError.invalidJSON("UTF-8 编码失败")
        }
        return try JSONDecoder().decode(FormulaValidationResult.self, from: data)
    }

    static func loadFormulaYaml(userDataDir: URL) -> String {
        let url = userDataDir.appendingPathComponent(formulaFileName, isDirectory: false)
        return (try? String(contentsOf: url, encoding: .utf8)) ?? ""
    }

    static func saveFormulaYaml(userDataDir: URL, text: String) throws -> FormulaValidationResult {
        let check = try validateFormulaYaml(text)
        guard check.ok else {
            let msg = check.errors.map { e in
                e.line > 0 ? "第 \(e.line) 行：\(e.message)" : e.message
            }.joined(separator: "；")
            throw SettingsBridgeError.validationFailed(["formula": msg])
        }
        try FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        let url = userDataDir.appendingPathComponent(formulaFileName, isDirectory: false)
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            if FileManager.default.fileExists(atPath: url.path) {
                try FileManager.default.removeItem(at: url)
            }
            return check
        }
        try text.write(to: url, atomically: true, encoding: .utf8)
        return check
    }

    // MARK: - 状态与诊断

    struct StatusInfo: Equatable {
        let userDataDir: URL
        let logDir: URL
        let modelExists: Bool
        let modelSizeMB: Double?
        let modelIsSymlink: Bool
        let vocabExists: Bool
        let breakerTripped: Bool
        let emojiCount: Int
    }

    static func inspectStatus(userDataDir: URL) -> StatusInfo {
        let fm = FileManager.default
        let selectedFiles = ModelLibrary(userDataDir: userDataDir).selectedFiles
        let breakerURL = userDataDir.appendingPathComponent("suzu_ai_breaker.txt")
        let logDir = userDataDir.appendingPathComponent("logs")

        var modelExists = false
        var modelSizeMB: Double?
        var modelIsSymlink = false
        if let modelURL = selectedFiles?.weights,
           let size = ModelLibrary.Files.fileSize(modelURL) {
            modelIsSymlink = (try? fm.destinationOfSymbolicLink(atPath: modelURL.path)) != nil
            modelExists = true
            modelSizeMB = (Double(size) / 100_000.0).rounded() / 10
        }

        let vocabExists = selectedFiles.map { (ModelLibrary.Files.fileSize($0.vocab) ?? 0) > 0 } ?? false
        var breakerTripped = false
        if let text = try? String(contentsOf: breakerURL, encoding: .utf8),
           text.contains("tripped=1") || text.contains("tripped: 1") {
            breakerTripped = true
        }
        let emojiCount = loadEmojiEntries(userDataDir: userDataDir).count
        return StatusInfo(
            userDataDir: userDataDir,
            logDir: logDir,
            modelExists: modelExists,
            modelSizeMB: modelSizeMB,
            modelIsSymlink: modelIsSymlink,
            vocabExists: vocabExists,
            breakerTripped: breakerTripped,
            emojiCount: emojiCount
        )
    }
}
