import AppKit
import SwiftUI

// MARK: - App 入口与自检

@MainActor
final class SettingsAppDelegate: NSObject, NSApplicationDelegate {
    private var window: NSWindow?

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        let store = SettingsStore()
        let hosting = NSHostingController(rootView: SettingsRootView(store: store))
        let win = NSWindow(contentViewController: hosting)
        win.title = String(localized: "Suzu 设置")
        win.styleMask = [.titled, .closable, .miniaturizable, .resizable, .fullSizeContentView]
        win.titlebarAppearsTransparent = false
        win.toolbarStyle = .unified
        win.setContentSize(NSSize(width: 878, height: 688))
        win.contentMinSize = NSSize(width: 720, height: 520)
        win.center()
        win.makeKeyAndOrderFront(nil)
        self.window = win
        NSApp.activate(ignoringOtherApps: true)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        true
    }
}


@main
@MainActor
struct SuzuSettingsMain {
    static func main() {
        if let idx = CommandLine.arguments.firstIndex(of: "--check-settings"),
           idx + 1 < CommandLine.arguments.count {
            exit(runSelfCheck(dirPath: CommandLine.arguments[idx + 1]))
        }

        let app = NSApplication.shared
        let delegate = SettingsAppDelegate()
        app.delegate = delegate
        withExtendedLifetime(delegate) {
            app.run()
        }
    }
}
