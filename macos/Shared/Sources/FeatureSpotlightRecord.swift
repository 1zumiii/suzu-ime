import Foundation

/// 新功能介绍看过没有。标记是用户目录里的一个小文件，内容是看过的那次介绍的编号。
/// 设置程序与安装工具共用：安装包升级时据此决定要不要打开一次设置（见 suzu-input-source finish）
enum FeatureSpotlightRecord {
    /// 这一版要介绍的功能。换成新编号，所有老用户会再看到一次，内容在 FeatureSpotlight.current。没有要介绍的就设为 nil
    static let current: String? = "henosis"
    private static let marker = ".spotlight-seen"

    static func needsShow(userDataDir: URL) -> Bool {
        guard let current else { return false }
        let seen = try? String(contentsOf: userDataDir.appendingPathComponent(marker), encoding: .utf8)
        return seen?.trimmingCharacters(in: .whitespacesAndNewlines) != current
    }

    static func markSeen(userDataDir: URL) {
        guard let current, needsShow(userDataDir: userDataDir) else { return }
        try? FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        try? Data(current.utf8).write(to: userDataDir.appendingPathComponent(marker), options: .atomic)
    }
}
