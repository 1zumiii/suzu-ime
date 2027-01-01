import AppKit
import Carbon

/// 语音输入的按键：单独的修饰键（分左右），或 F 键、组合键。按住说话，松开结束
struct VoiceKey: Codable, Equatable, Sendable {
    var code: UInt16
    var modifiers: UInt = 0
    var label: String

    static let standard = VoiceKey(code: UInt16(kVK_RightOption), label: "右 ⌥ Option")
    static let modifierMask: NSEvent.ModifierFlags = [.shift, .control, .option, .command]

    static let modifierKeys: [(code: UInt16, flag: NSEvent.ModifierFlags, label: String)] = [
        (UInt16(kVK_Option), .option, "左 ⌥ Option"), (UInt16(kVK_RightOption), .option, "右 ⌥ Option"),
        (UInt16(kVK_Control), .control, "左 ⌃ Control"), (UInt16(kVK_RightControl), .control, "右 ⌃ Control"),
        (UInt16(kVK_Shift), .shift, "左 ⇧ Shift"), (UInt16(kVK_RightShift), .shift, "右 ⇧ Shift"),
        (UInt16(kVK_Command), .command, "左 ⌘ Command"), (UInt16(kVK_RightCommand), .command, "右 ⌘ Command"),
    ]

    /// 是单独的修饰键时，它对应的标志
    var ownFlag: NSEvent.ModifierFlags? { Self.modifierKeys.first { $0.code == code }?.flag }
    var flags: NSEvent.ModifierFlags { .init(rawValue: modifiers).intersection(Self.modifierMask) }
}

/// 语音输入用到的文件。设置程序下载，输入法读取
enum VoiceFiles {
    struct Part: Sendable {
        let name: String
        let size: Int64
        let sha256: String
        let packedSize: Int64
        var remote: String { "models/\(name).gz" }
    }

    static let repo = "TelegramMessenger/TinyASR"
    static let revision = "e536ec4abc61625b162a37275b9bdb6b23c1cc5d"
    /// 校验值是压缩包的
    static let speech = Part(name: "zh.tzf", size: 49_852_403,
                             sha256: "533cd1ccf30fc6f4e0308dfa81f80f0323bacc51a927c1850a24e7a8e176bb59", packedSize: 37_248_428)
    static let pauses = Part(name: "silero_vad.onnx", size: 2_204_103,
                             sha256: "4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13", packedSize: 1_936_861)
    static let parts = [speech, pauses]

    /// 纠错用的 PG200，与打字共用
    private static let languageSize: Int64 = 52_811_488
    private static let vocabSize: Int64 = 20_573

    static func directory(in user: URL) -> URL { user.appendingPathComponent("voice", isDirectory: true) }
    static func file(_ part: Part, in user: URL) -> URL { directory(in: user).appendingPathComponent(part.name) }
    static func missing(in user: URL) -> [Part] { parts.filter { size(file($0, in: user)) != $0.size } }

    /// 依次找模型库、单模型下载和用户自己放的那份，都没有时为 nil
    static func languageModel(in user: URL) -> (weights: URL, vocab: URL)? {
        let library = user.appendingPathComponent("pleroma", isDirectory: true)
        var places = [(library.appendingPathComponent("suzu-uer6-pg200.q8_0.gguf"), library.appendingPathComponent("suzu-uer.vocab.txt"))]
        let singles = user.appendingPathComponent(".suzu-models", isDirectory: true)
        let names = (try? FileManager.default.contentsOfDirectory(atPath: singles.path)) ?? []
        for folder in names.filter({ $0.hasPrefix("PG200-") }).map({ singles.appendingPathComponent($0, isDirectory: true) }) + [user] {
            places.append((folder.appendingPathComponent("suzu.gguf"), folder.appendingPathComponent("suzu.vocab.txt")))
        }
        return places.first { size($0.0) == languageSize && size($0.1) == vocabSize }.map { (weights: $0.0, vocab: $0.1) }
    }

    static func isReady(in user: URL) -> Bool { missing(in: user).isEmpty && languageModel(in: user) != nil }

    /// 语音进程。没有 Rust 时构建的包里没有它
    static func helper(in app: URL) -> URL? {
        let url = app.appendingPathComponent("Contents/Helpers/suzu-voice")
        return FileManager.default.isExecutableFile(atPath: url.path) ? url : nil
    }

    private static func size(_ url: URL) -> Int64? {
        let found = try? FileManager.default.attributesOfItem(atPath: url.resolvingSymlinksInPath().path)
        return (found?[.size] as? NSNumber)?.int64Value
    }
}
