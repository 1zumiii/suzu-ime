// Suzu 更新程序。设置 App 下载完安装包后启动它，自己退出；它把安装包装回用户目录，显示进度，装完再打开设置。
// 从缓存目录里的副本运行（见 UpdateHandoff.stageUpdater），安装时替换 Suzu.app 不影响它。
// 失败时现有的 Suzu 仍可使用，由用户决定是否改用系统安装器。
import AppKit

@MainActor
final class UpdaterDelegate: NSObject, NSApplicationDelegate {
    private let request: UpdateHandoff.Request
    private var window: NSWindow?
    private let bar = NSProgressIndicator()
    private let running = UpdateHandoff.inputMethodProcesses()   // 更新前正在运行的输入法进程

    init(request: UpdateHandoff.Request) {
        self.request = request
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        showWindow()
        let package = request.package
        Task {
            let succeeded = await Self.install(package) { value in
                Task { @MainActor in self.show(progress: value) }
            }
            finish(succeeded: succeeded && UpdateHandoff.installedVersion(of: request.app) == request.version)
        }
    }

    /// 安装途中不让退出，否则看不到结果
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }

    private func showWindow() {
        let icon = NSImageView(image: NSApp.applicationIconImage)
        let label = NSTextField(labelWithString: "正在更新到 Suzu \(request.version)…")
        label.font = .systemFont(ofSize: 13, weight: .semibold)
        bar.isIndeterminate = true
        bar.maxValue = 100
        bar.startAnimation(nil)
        let column = NSStackView(views: [label, bar])
        column.orientation = .vertical
        column.alignment = .leading
        column.spacing = 10
        let row = NSStackView(views: [icon, column])
        row.spacing = 14
        row.edgeInsets = NSEdgeInsets(top: 20, left: 20, bottom: 20, right: 24)
        NSLayoutConstraint.activate([
            icon.widthAnchor.constraint(equalToConstant: 48),
            icon.heightAnchor.constraint(equalToConstant: 48),
            bar.widthAnchor.constraint(equalToConstant: 260),
        ])
        let window = NSWindow(contentRect: NSRect(origin: .zero, size: row.fittingSize),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.title = "Suzu 更新"
        window.contentView = row
        window.isReleasedWhenClosed = false
        window.center()
        window.makeKeyAndOrderFront(nil)
        self.window = window
        NSApp.activate(ignoringOtherApps: true)
    }

    private func show(progress: Double) {
        if bar.isIndeterminate {
            bar.stopAnimation(nil)
            bar.isIndeterminate = false
        }
        bar.doubleValue = max(bar.doubleValue, progress)
    }

    private func finish(succeeded: Bool) {
        window?.close()
        if succeeded {
            openSettings(arguments: ["--updated"] + (UpdateHandoff.allAlive(running) ? [] : [UpdateHandoff.restartedFlag]))
            return
        }
        let alert = NSAlert()
        alert.messageText = "更新没有完成"
        alert.informativeText = "你可以继续使用现在的 Suzu，或者用系统安装器重试。"
        alert.addButton(withTitle: "打开安装器")
        alert.addButton(withTitle: "以后再说")
        if alert.runModal() == .alertFirstButtonReturn {
            NSWorkspace.shared.open(request.package)
            NSApp.terminate(nil)
        } else {
            openSettings(arguments: [])
        }
    }

    private func openSettings(arguments: [String]) {
        let config = NSWorkspace.OpenConfiguration()
        config.activates = true
        config.arguments = arguments
        NSWorkspace.shared.openApplication(at: UpdateHandoff.settingsApp(in: request.app), configuration: config) { _, _ in
            Task { @MainActor in NSApp.terminate(nil) }
        }
    }

    /// 装到当前用户的目录，不要管理员授权。详细日志在 /var/log/install.log。
    nonisolated private static func install(_ package: URL, progress: @escaping @Sendable (Double) -> Void) async -> Bool {
        await withCheckedContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                let process = Process()
                let output = Pipe()
                process.executableURL = URL(fileURLWithPath: "/usr/sbin/installer")
                process.arguments = ["-pkg", package.path, "-target", "CurrentUserHomeDirectory", "-verboseR"]
                process.standardOutput = output
                process.standardError = FileHandle.nullDevice
                do { try process.run() } catch {
                    continuation.resume(returning: false)
                    return
                }
                var pending = Data()
                while case let chunk = output.fileHandleForReading.availableData, !chunk.isEmpty {
                    pending.append(chunk)
                    while let end = pending.firstIndex(of: 0x0a) {
                        let line = String(decoding: pending[pending.startIndex..<end], as: UTF8.self)
                        pending.removeSubrange(pending.startIndex...end)
                        if let value = UpdateHandoff.progress(fromInstallerLine: line) { progress(value) }
                    }
                }
                process.waitUntilExit()
                continuation.resume(returning: process.terminationStatus == 0)
            }
        }
    }
}

guard let request = UpdateHandoff.Request(arguments: CommandLine.arguments) else {
    FileHandle.standardError.write(Data("usage: SuzuUpdater --package <pkg> --app <Suzu.app> --version <version>\n".utf8))
    exit(64)
}
let app = NSApplication.shared
let delegate = UpdaterDelegate(request: request)
app.delegate = delegate
app.setActivationPolicy(.accessory)
app.run()
