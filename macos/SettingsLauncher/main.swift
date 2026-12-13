// Suzu 设置的启动器。安装时复制到 /Applications（不可写时用 ~/Applications），名为“Suzu 设置.app”，
// 让 Spotlight、启动台和 suzu:// 链接在没有输入框聚焦时也能打开设置。
// 设置应用本身留在 Suzu.app/Contents/Helpers/：它按相对路径加载输入核心的动态库和内置方案，搬出来就打不开。
// 启动器只找到它、转交参数，然后退出。LSUIElement 为 true，Dock 里不出现图标。
//
// 链接：suzu://settings 打开设置，suzu://setup 打开使用引导。
import AppKit

@MainActor
final class LauncherDelegate: NSObject, NSApplicationDelegate {
    private var handledURL = false

    func applicationDidFinishLaunching(_ notification: Notification) {
        // 通过链接启动时，系统在启动完成后才送来链接，稍等一下再按普通启动处理。
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) {
            if !self.handledURL { Self.openSettings(arguments: []) }
        }
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        handledURL = true
        let wantsSetup = urls.contains { url in
            [url.host, url.path.trimmingCharacters(in: CharacterSet(charactersIn: "/"))].contains("setup")
        }
        Self.openSettings(arguments: wantsSetup ? ["--setup"] : [])
    }

    static func settingsAppURL() -> URL? {
        let fm = FileManager.default
        let bases = [fm.homeDirectoryForCurrentUser.appendingPathComponent("Library/Input Methods"),
                     URL(fileURLWithPath: "/Library/Input Methods")]
        return bases
            .map { $0.appendingPathComponent("Suzu.app/Contents/Helpers/SuzuSettings.app", isDirectory: true) }
            .first { fm.fileExists(atPath: $0.appendingPathComponent("Contents/Info.plist").path) }
    }

    static func openSettings(arguments: [String]) {
        guard let url = settingsAppURL() else {
            NSApp.setActivationPolicy(.regular)
            NSApp.activate(ignoringOtherApps: true)
            let alert = NSAlert()
            alert.messageText = "未找到 Suzu 输入法"
            alert.informativeText = "Suzu 设置随输入法一起安装。请重新安装 Suzu 输入法。"
            alert.runModal()
            NSApp.terminate(nil)
            return
        }
        let config = NSWorkspace.OpenConfiguration()
        config.activates = true
        config.arguments = arguments
        NSWorkspace.shared.openApplication(at: url, configuration: config) { _, error in
            if let error { NSLog("Suzu settings launcher: \(error.localizedDescription)") }
            DispatchQueue.main.async { NSApp.terminate(nil) }
        }
    }
}

MainActor.assumeIsolated {
    let app = NSApplication.shared
    let delegate = LauncherDelegate()
    app.delegate = delegate
    withExtendedLifetime(delegate) { app.run() }
}
