import AppKit
import SwiftUI

// MARK: - App 入口与自检

@MainActor
final class SettingsAppDelegate: NSObject, NSApplicationDelegate {
    private var window: NSWindow?

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        installMainMenu(on: NSApp)
        let store = SettingsStore()
        let hosting = NSHostingController(rootView: SettingsRootView(store: store))
        let win = NSWindow(contentViewController: hosting)
        Self.dress(win)
        win.setContentSize(NSSize(width: 1180, height: 760))
        win.contentMinSize = NSSize(width: 720, height: 520)
        win.center()
        self.window = win
        win.contentView?.layoutSubtreeIfNeeded()
        SettingsScrollbars.shared.start(in: win)
        win.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    /// 窗口的样子，布局自检画图时也用
    static func dress(_ win: NSWindow) {
        win.title = String(localized: "Suzu 设置")
        win.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
        win.titlebarAppearsTransparent = true
        win.titlebarSeparatorStyle = .none
        win.backgroundColor = StudioLook.panelNSColor
    }

    static let showGuide = Notification.Name("SuzuSettings.showGuide")
    static let showAbout = Notification.Name("SuzuSettings.showAbout")

    @objc private func openGuide(_ sender: Any?) {
        window?.makeKeyAndOrderFront(nil)
        NotificationCenter.default.post(name: Self.showGuide, object: nil)
    }

    @objc private func openAbout(_ sender: Any?) {
        window?.makeKeyAndOrderFront(nil)
        NotificationCenter.default.post(name: Self.showAbout, object: nil)
    }

    func installMainMenu(on app: NSApplication) {
        let bar = NSMenu()
        func submenu(_ title: String) -> NSMenu {
            let menu = NSMenu(title: title)
            bar.addItem(withTitle: title, action: nil, keyEquivalent: "").submenu = menu
            return menu
        }

        let application = submenu("Suzu 设置")
        application.addItem(withTitle: "关于 Suzu 设置", action: #selector(openAbout(_:)), keyEquivalent: "").target = self
        application.addItem(.separator())
        let services = NSMenu(title: "服务")
        application.addItem(withTitle: services.title, action: nil, keyEquivalent: "").submenu = services
        application.addItem(.separator())
        application.addItem(withTitle: "隐藏 Suzu 设置", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
        application.addItem(withTitle: "隐藏其他", action: #selector(NSApplication.hideOtherApplications(_:)), keyEquivalent: "h")
            .keyEquivalentModifierMask = [.command, .option]
        application.addItem(withTitle: "全部显示", action: #selector(NSApplication.unhideAllApplications(_:)), keyEquivalent: "")
        application.addItem(.separator())
        application.addItem(withTitle: "退出 Suzu 设置", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q").target = app

        // 由当前第一响应者处理编辑和窗口命令，保留文本框各自的撤销栈。
        let edit = submenu("编辑")
        edit.addItem(withTitle: "撤销", action: Selector(("undo:")), keyEquivalent: "z")
        edit.addItem(withTitle: "重做", action: Selector(("redo:")), keyEquivalent: "z")
            .keyEquivalentModifierMask = [.command, .shift]
        edit.addItem(.separator())
        edit.addItem(withTitle: "剪切", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        edit.addItem(withTitle: "复制", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        edit.addItem(withTitle: "粘贴", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        edit.addItem(withTitle: "全选", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")

        let windows = submenu("窗口")
        windows.addItem(withTitle: "关闭窗口", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        windows.addItem(withTitle: "最小化", action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
        windows.addItem(withTitle: "缩放", action: #selector(NSWindow.performZoom(_:)), keyEquivalent: "")
        windows.addItem(withTitle: "进入全屏幕", action: #selector(NSWindow.toggleFullScreen(_:)), keyEquivalent: "f")
            .keyEquivalentModifierMask = [.command, .control]

        let help = submenu("帮助")
        help.addItem(withTitle: "使用引导", action: #selector(openGuide(_:)), keyEquivalent: "?").target = self
        app.mainMenu = bar
        app.servicesMenu = services
        app.windowsMenu = windows
        app.helpMenu = help
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}


@main
@MainActor
struct SuzuSettingsMain {
    /// 命令行和检查也会画图，要连上窗口服务。先声明成后台程序，程序坞里就不会冒出图标
    private static func hideFromDock() {
        guard let first = CommandLine.arguments.dropFirst().first,
              first == "theme" || ["--check-", "--render-", "--gallery-", "--theme-digest"].contains(where: first.hasPrefix),
              let info = CFBundleGetInfoDictionary(CFBundleGetMainBundle()) else { return }
        unsafeBitCast(info, to: NSMutableDictionary.self)["LSUIElement"] = "1"
    }

    static func main() {
        hideFromDock()
        if CommandLine.arguments.dropFirst().first == "theme" {
            exit(ThemeCommand.main(Array(CommandLine.arguments.dropFirst(2))))
        }
        // 输入法进程在后台启动，做完一次自动同步就退出。不建立界面
        if CommandLine.arguments.count == 3, CommandLine.arguments[1] == "--sync-offline" {
            exit(OfflineActions(userDataDir: URL(fileURLWithPath: CommandLine.arguments[2])).background().rawValue)
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--check-settings"),
           idx + 1 < CommandLine.arguments.count {
            exit(runSelfCheck(dirPath: CommandLine.arguments[idx + 1]))
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--check-layout"), idx + 1 < CommandLine.arguments.count {
            // 第二个参数是存图的文件夹，用来看各个面板展开后的样子
            exit(InspectorLayoutCheck.main(CommandLine.arguments[idx + 1], images: CommandLine.arguments.dropFirst(idx + 2).first))
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--render-update-preview"),
           idx + 1 < CommandLine.arguments.count {
            exit(renderUpdatePreview(to: CommandLine.arguments[idx + 1]))
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--render-offline"), idx + 1 < CommandLine.arguments.count {
            exit(OfflinePreview.main(CommandLine.arguments[idx + 1]))
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--gallery-sync"),
           idx + 2 < CommandLine.arguments.count {
            let catalog = CommandLine.arguments[idx + 1], dir = CommandLine.arguments[idx + 2]
            Task { @MainActor in exit(await runGallerySync(catalog: catalog, userDataDir: dir)) }
            RunLoop.main.run()
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--gallery-bench"), idx + 1 < CommandLine.arguments.count {
            exit(MainActor.assumeIsolated { runGalleryBench(userDataDir: CommandLine.arguments[idx + 1]) })
        }
        if let idx = CommandLine.arguments.firstIndex(of: "--theme-digest"),
           idx + 1 < CommandLine.arguments.count {
            let url = URL(fileURLWithPath: CommandLine.arguments[idx + 1])
            let temp = FileManager.default.temporaryDirectory
                .appendingPathComponent("suzu-digest-\(UUID().uuidString)", isDirectory: true)
            defer { try? FileManager.default.removeItem(at: temp) }
            do {
                let contents = try ThemeArchive.read(url)
                try contents.install(in: temp, settings: contents.settings)
                guard let digest = ThemeVerification.contentDigest(settings: contents.settings, in: temp) else {
                    fputs("Failed to compute content digest\n", stderr)
                    exit(1)
                }
                // 第一行是外观包指纹（签名用），第二行是旧算法指纹（只用来认出本机旧外观）
                print(contents.packageDigest ?? "")
                print(digest)
                exit(0)
            } catch {
                fputs("Error: \(error.localizedDescription)\n", stderr)
                exit(1)
            }
        }

        SettingsScrollbars.useOverlayStyle()
        let app = NSApplication.shared
        let delegate = SettingsAppDelegate()
        app.delegate = delegate
        withExtendedLifetime(delegate) {
            app.run()
        }
    }
}
