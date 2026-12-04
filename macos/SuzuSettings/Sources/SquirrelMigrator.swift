import Foundation

struct SquirrelInspection: Sendable {
    let rimeDirExists: Bool
    let hasUserDB: Bool
    let userDBEntryCount: Int
    let habitFiles: [String]
    let hasModel: Bool
    let hasVocab: Bool
    let targetHasModel: Bool
    let targetHasUserDB: Bool

    var hasAnythingToMigrate: Bool {
        hasUserDB || !habitFiles.isEmpty || hasModel
    }
}

struct SquirrelMigrationOptions: Sendable {
    var copyUserDB: Bool = true
    var copyHabits: Bool = true
    var linkModel: Bool = true
}

struct SquirrelMigrationReport: Sendable {
    var migrated: [String] = []
    var skipped: [String] = []
    var errors: [String] = []

    var succeeded: Bool { errors.isEmpty }
}

/// 受控的鼠须管首次迁移工具：
/// - 源目录（默认为 ~/Library/Rime）严格只读，绝不修改鼠须管文件；
/// - 用户词频（rime_ice.userdb）采用只读快照复制（排除 LOCK），不与鼠须管共用同一 userdb；
/// - 模型权重和语法模型复制进 Suzu 目录，迁移后可以卸载鼠须管；
/// - 不迁移第三方 Lua 或魔改 yaml，保留随时切回鼠须管的能力。
enum SquirrelMigrator {
    static let defaultRimeDir: URL = FileManager.default.homeDirectoryForCurrentUser
        .appendingPathComponent("Library/Rime", isDirectory: true)

    static let habitFileNames = [
        "recent_pairs.tsv",
        "recent_choices.tsv",
        "recent_words.tsv",
        "custom_phrase.txt",
    ]

    private static let ignoredUserDBFiles: Set<String> = ["LOCK", "LOG", "LOG.old", ".DS_Store"]

    static func inspect(rimeDir: URL = defaultRimeDir, suzuDir: URL) -> SquirrelInspection {
        let fm = FileManager.default
        var isDir: ObjCBool = false
        let rimeExists = fm.fileExists(atPath: rimeDir.path, isDirectory: &isDir) && isDir.boolValue
        guard rimeExists else {
            return SquirrelInspection(
                rimeDirExists: false,
                hasUserDB: false,
                userDBEntryCount: 0,
                habitFiles: [],
                hasModel: false,
                hasVocab: false,
                targetHasModel: fm.fileExists(atPath: suzuDir.appendingPathComponent("suzu.gguf").path),
                targetHasUserDB: fm.fileExists(atPath: suzuDir.appendingPathComponent("rime_ice.userdb").path)
            )
        }

        let userDBDir = rimeDir.appendingPathComponent("rime_ice.userdb", isDirectory: true)
        var userDBFiles = 0
        if let items = try? fm.contentsOfDirectory(atPath: userDBDir.path) {
            userDBFiles = items.filter { !ignoredUserDBFiles.contains($0) && $0 != "lost" }.count
        }

        let foundHabits = habitFileNames.filter { name in
            let p = rimeDir.appendingPathComponent(name).path
            return fm.fileExists(atPath: p)
        }

        let hasModel = ["suzu.gguf", "wanxiang-lts-zh-hans.gram"].contains {
            fm.fileExists(atPath: rimeDir.appendingPathComponent($0).path)
        }
        let hasVocab = fm.fileExists(atPath: rimeDir.appendingPathComponent("suzu.vocab.txt").path)
        let targetHasModel = fm.fileExists(atPath: suzuDir.appendingPathComponent("suzu.gguf").path)
        let targetHasUserDB = fm.fileExists(atPath: suzuDir.appendingPathComponent("rime_ice.userdb").path)

        return SquirrelInspection(
            rimeDirExists: true,
            hasUserDB: userDBFiles > 0,
            userDBEntryCount: userDBFiles,
            habitFiles: foundHabits,
            hasModel: hasModel,
            hasVocab: hasVocab,
            targetHasModel: targetHasModel,
            targetHasUserDB: targetHasUserDB
        )
    }

    static func migrate(
        rimeDir: URL = defaultRimeDir,
        suzuDir: URL,
        options: SquirrelMigrationOptions
    ) -> SquirrelMigrationReport {
        let fm = FileManager.default
        var report = SquirrelMigrationReport()
        do {
            try fm.createDirectory(at: suzuDir, withIntermediateDirectories: true)
        } catch {
            report.errors.append(String(localized: "无法创建 Suzu 用户目录：\(error.localizedDescription)"))
            return report
        }

        let stamp = timestampSuffix()

        if options.copyUserDB {
            migrateUserDB(fm: fm, rimeDir: rimeDir, suzuDir: suzuDir, stamp: stamp, report: &report)
        }
        if options.copyHabits {
            migrateHabits(fm: fm, rimeDir: rimeDir, suzuDir: suzuDir, stamp: stamp, report: &report)
        }
        if options.linkModel {
            migrateModelFiles(fm: fm, rimeDir: rimeDir, suzuDir: suzuDir, report: &report)
        }
        return report
    }

    private static func migrateUserDB(
        fm: FileManager,
        rimeDir: URL,
        suzuDir: URL,
        stamp: String,
        report: inout SquirrelMigrationReport
    ) {
        let src = rimeDir.appendingPathComponent("rime_ice.userdb", isDirectory: true)
        var isDir: ObjCBool = false
        guard fm.fileExists(atPath: src.path, isDirectory: &isDir), isDir.boolValue else {
            report.skipped.append(String(localized: "未找到鼠须管用户词库（rime_ice.userdb）"))
            return
        }

        let staging = suzuDir.appendingPathComponent(".rime_ice.userdb.migrate-\(stamp)", isDirectory: true)
        let dst = suzuDir.appendingPathComponent("rime_ice.userdb", isDirectory: true)
        defer { try? fm.removeItem(at: staging) }

        do {
            try fm.createDirectory(at: staging, withIntermediateDirectories: true)
            let entries = try fm.contentsOfDirectory(atPath: src.path)
            var copied = 0
            for name in entries {
                if ignoredUserDBFiles.contains(name) || name == "lost" { continue }
                let srcItem = src.appendingPathComponent(name)
                var itemIsDir: ObjCBool = false
                if fm.fileExists(atPath: srcItem.path, isDirectory: &itemIsDir), itemIsDir.boolValue { continue }
                try fm.copyItem(at: srcItem, to: staging.appendingPathComponent(name))
                copied += 1
            }
            guard copied > 0 else {
                report.skipped.append(String(localized: "鼠须管用户词库为空，已跳过"))
                return
            }
            if fm.fileExists(atPath: dst.path) {
                let backup = suzuDir.appendingPathComponent("rime_ice.userdb.bak-\(stamp)", isDirectory: true)
                try fm.moveItem(at: dst, to: backup)
            }
            try fm.moveItem(at: staging, to: dst)
            report.migrated.append(String(localized: "已复制用户词频（rime_ice.userdb，共 \(copied) 个数据文件）"))
        } catch {
            report.errors.append(String(localized: "复制用户词频失败：\(error.localizedDescription)"))
        }
    }

    private static func migrateHabits(
        fm: FileManager,
        rimeDir: URL,
        suzuDir: URL,
        stamp: String,
        report: inout SquirrelMigrationReport
    ) {
        var copiedNames: [String] = []
        for name in habitFileNames {
            let src = rimeDir.appendingPathComponent(name)
            guard fm.fileExists(atPath: src.path) else { continue }
            let dst = suzuDir.appendingPathComponent(name)
            do {
                if fm.fileExists(atPath: dst.path) {
                    let backup = suzuDir.appendingPathComponent("\(name).bak-\(stamp)")
                    try fm.moveItem(at: dst, to: backup)
                }
                try fm.copyItem(at: src, to: dst)
                copiedNames.append(name)
            } catch {
                report.errors.append(String(localized: "复制 \(name) 失败：\(error.localizedDescription)"))
            }
        }
        if !copiedNames.isEmpty {
            report.migrated.append(String(localized: "已复制个人习惯与短语（\(copiedNames.joined(separator: "、"))）"))
        } else {
            report.skipped.append(String(localized: "未找到可迁移的个人习惯文件"))
        }
    }

    /// 模型文件复制进 Suzu 目录，删掉鼠须管后仍可使用。之前留下的指向鼠须管的软链换成实体文件。
    static let modelFileNames = ["suzu.gguf", "suzu.vocab.txt", "wanxiang-lts-zh-hans.gram"]

    private static func migrateModelFiles(
        fm: FileManager,
        rimeDir: URL,
        suzuDir: URL,
        report: inout SquirrelMigrationReport
    ) {
        var copied: [String] = []
        for name in modelFileNames {
            let src = rimeDir.appendingPathComponent(name)
            guard fm.fileExists(atPath: src.path) else { continue }
            let dst = suzuDir.appendingPathComponent(name)
            let isLink = (try? fm.destinationOfSymbolicLink(atPath: dst.path)) != nil
            if !isLink && fm.fileExists(atPath: dst.path) {
                report.skipped.append(String(localized: "Suzu 目录已有 \(name)，保持原文件不变"))
                continue
            }
            let staging = suzuDir.appendingPathComponent(".\(name).migrate-\(UUID().uuidString)")
            do {
                try fm.copyItem(at: src.resolvingSymlinksInPath(), to: staging)
                if isLink { try fm.removeItem(at: dst) }
                try fm.moveItem(at: staging, to: dst)
                copied.append(name)
            } catch {
                try? fm.removeItem(at: staging)
                report.errors.append(String(localized: "复制 \(name) 失败：\(error.localizedDescription)"))
            }
        }
        if !copied.isEmpty {
            report.migrated.append(String(localized: "已复制模型文件（\(copied.joined(separator: "、"))）"))
        } else if !fm.fileExists(atPath: rimeDir.appendingPathComponent("suzu.gguf").path) {
            report.skipped.append(String(localized: "鼠须管目录未找到 suzu.gguf"))
        }
    }

    private static func timestampSuffix() -> String {
        let fmt = DateFormatter()
        fmt.dateFormat = "yyyyMMdd-HHmmss"
        return fmt.string(from: Date())
    }
}
