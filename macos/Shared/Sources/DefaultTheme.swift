import Foundation

/// 新用户的默认外观：方寸画廊的“奶油画室”，外观包随设置程序内置（assets/default-theme）。
/// 输入法启动时，用户目录里既没有外观设置，也没有 Rime 的 installation.yaml，说明从没用过 Suzu，留下标记。
/// 设置程序打开时看到标记（或目录仍是全新的），按画廊下载的流程装上内置外观包并应用。
/// 老用户的目录里早有 installation.yaml，不会被标记，外观不变。
enum DefaultTheme {
    /// 内置外观包与画廊索引项的资源名（cream-studio.zip、cream-studio.json）
    static let resourceName = "cream-studio"
    static let pendingMarker = ".default-theme-pending"

    private static func exists(_ dir: URL, _ name: String) -> Bool {
        FileManager.default.fileExists(atPath: dir.appendingPathComponent(name).path)
    }

    /// 从没用过 Suzu：没有外观设置，Rime 也没在这里部署过
    static func isNewUser(_ dir: URL) -> Bool {
        !exists(dir, AppearanceSettings.fileName) && !exists(dir, "installation.yaml")
    }

    /// 输入法在启动核心之前调用（核心启动后就有 installation.yaml 了）
    static func markIfNewUser(_ dir: URL) {
        guard isNewUser(dir) else { return }
        FileManager.default.createFile(atPath: dir.appendingPathComponent(pendingMarker).path, contents: nil)
    }

    /// 设置程序启动时调用：要装默认外观时返回 true。已经有外观设置时清掉标记，不再处理；
    /// 装失败时标记还在，下次打开设置再试
    static func isPending(_ dir: URL) -> Bool {
        let marker = dir.appendingPathComponent(pendingMarker)
        if exists(dir, AppearanceSettings.fileName) {
            try? FileManager.default.removeItem(at: marker)
            return false
        }
        return exists(dir, pendingMarker) || isNewUser(dir)
    }
}
