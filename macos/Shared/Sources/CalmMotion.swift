import AppKit

/// 系统打开低电量模式或“减弱动态效果”时，候选窗停下动画，只显示静止画面。
/// 默认不跟随：不知情的用户会以为主题坏了。开关是本机的使用习惯，不写进外观，换主题、导出主题包都不受影响。
enum CalmMotion {
    /// 用户目录里有这个文件就跟随
    static let marker = "motion_follow_system.enabled"

    static func followsSystem(in dir: URL = AppearanceSettings.defaultUserDataDir) -> Bool {
        FileManager.default.fileExists(atPath: dir.appendingPathComponent(marker).path)
    }

    static func setFollowsSystem(_ on: Bool, in dir: URL) throws {
        guard on != followsSystem(in: dir) else { return }
        let url = dir.appendingPathComponent(marker)
        if on {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            try Data().write(to: url)
        } else {
            try FileManager.default.removeItem(at: url)
        }
    }

    /// 系统现在是否要求少动
    @MainActor static var systemAsks: Bool {
        ProcessInfo.processInfo.isLowPowerModeEnabled || NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
    }

    @MainActor static func holdsStill(in dir: URL = AppearanceSettings.defaultUserDataDir, systemAsks: Bool = systemAsks) -> Bool {
        systemAsks && followsSystem(in: dir)
    }
}
