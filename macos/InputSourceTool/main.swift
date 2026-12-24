// suzu-input-source：输入源的注册、启用、回读和切换。放在 Suzu.app/Contents/Helpers/ 下，不包成 .app，
// 运行时不会向 LaunchServices 登记，Dock 里不出现图标。安装包 postinstall 和设置引导都调用它。
// 输入源的注册、启用和切换参考鼠须管 InputSource.swift：已有启用的输入模式就不再改动。
// 是否启用只看系统的启用列表（TISCreateInputSourceList(nil, false)），并在新进程里回读，本进程读到的是缓存。
// 输入模式的 kTISPropertyInputSourceIsEnabled 不可信：Info.plist 带 tsInputModeDefaultStateKey 时它恒为 true。
// macOS 26.5 起 TISEnableInputSource 对输入模式返回 noErr 却不写启用列表（rime/squirrel#1212），这里如实记录结果。
// 安装包不下载模型。首次安装结束时打开设置引导，由引导完成添加输入法、辅助功能和下载模型。
// prebuild-index 在换上新版之前建好它的词库索引（见 IndexPrebuilder）。
// replace 把工具所在的 Suzu.app 换到目标位置，和旧的一步互换，中间没有空档（见 BundleReplacer）。
// install-launcher 把设置启动器复制到 /Applications（不可写时用 ~/Applications），没有输入框聚焦时也能从 Spotlight 打开设置。
import Carbon
import CoreServices
import Foundation
import os

exit(InstallerTasks.run(Array(CommandLine.arguments.dropFirst())))

enum InstallerTasks {
    /// 返回进程退出码。postinstall 只记录退出码，不让安装失败。
    static func run(_ arguments: [String]) -> Int32 {
        switch arguments.first {
        case "install": return InputSourceInstaller().install()
        case "finish": return InputSourceInstaller().finish()
        case "enabled": return InputSourceInstaller.isListedAsEnabled(modeID: InputSourceInstaller().modeID) ? 0 : 1
        case "select-if-requested": return InputSourceInstaller().selectIfRequestedByInstaller() ? 0 : 1
        case "install-launcher": return LauncherInstaller().install()
        case "prebuild-index": return prebuildIndex()
        case "replace" where arguments.count == 2: return BundleReplacer.replace(arguments[1])
        default:
            fputs("用法：suzu-input-source install | finish | enabled | select-if-requested | install-launcher | prebuild-index | replace <Suzu.app>\n", stderr)
            return 2
        }
    }

    private static let logger = Logger(subsystem: "izumiii.suzu.settings", category: "installer")

    private static func prebuildIndex() -> Int32 {
        let installer = InputSourceInstaller(), begin = Date()
        let failure = IndexPrebuilder.run(bundleURL: installer.bundleURL, userDataDir: InputSourceInstaller.userDataDir)
        log("prebuild index: \(failure ?? "ready") after \(Int(Date().timeIntervalSince(begin) * 1000)) ms")
        return failure == nil ? 0 : 1
    }

    /// 安装脚本里的输出进 /var/log/install.log，设置引导里的进统一日志。
    static func log(_ message: String) {
        print("Suzu installer: \(message)")
        fflush(stdout)
        logger.notice("\(message, privacy: .public)")
    }
}

// MARK: - 输入源

struct InputSourceInstaller {
    /// 安装前 Suzu 不在启用列表里（首次安装，或用户移除后重装）。只有这种情况才打开引导、切换输入法。
    static let firstEnableMarker = ".installer-first-enable"
    /// 首次安装时留给设置引导：用户添加输入法后切换到 Suzu，只用一次。
    static let selectMarker = ".installer-select"

    static var userDataDir: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("Suzu", isDirectory: true)
    }

    let bundleURL: URL
    let modeID: String
    let helperURL: URL
    private let firstEnableURL: URL
    private let selectURL: URL
    /// 设置程序看过联合推理介绍后留下的标记（SetupGuideView 的 InferenceIntro）
    private let introURL: URL

    init() {
        // 本工具在 Suzu.app/Contents/Helpers/ 里，设置应用在它旁边。
        let executable = URL(fileURLWithPath: CommandLine.arguments[0]).resolvingSymlinksInPath()
        let helpers = executable.deletingLastPathComponent()
        helperURL = helpers.appendingPathComponent("SuzuSettings.app")
        bundleURL = helpers.deletingLastPathComponent().deletingLastPathComponent()
        // 输入模式取 Suzu.app 声明的第一个可见模式。
        let info = Bundle(url: bundleURL)?.infoDictionary
        let modes = (info?["ComponentInputModeDict"] as? [String: Any])?["tsVisibleInputModeOrderedArrayKey"] as? [String]
        modeID = modes?.first ?? "izumiii.suzu.inputmethod.Suzu.Hans"
        let userDataDir = Self.userDataDir
        firstEnableURL = userDataDir.appendingPathComponent(Self.firstEnableMarker)
        selectURL = userDataDir.appendingPathComponent(Self.selectMarker)
        introURL = userDataDir.appendingPathComponent(".intro-inference-seen")
    }

    /// 注册 Suzu.app。Suzu 还不在启用列表里时尝试启用，并留下标记供后面的步骤使用。
    func install() -> Int32 {
        remove(firstEnableURL)
        remove(selectURL)
        guard bundleURL.pathExtension == "app",
              FileManager.default.fileExists(atPath: bundleURL.appendingPathComponent("Contents/Info.plist").path) else {
            InstallerTasks.log("Suzu.app not found at \(bundleURL.path)")
            return 1
        }
        let clearedCaches = clearSandboxCaches()
        if isEnabledInFreshProcess() {
            InstallerTasks.log("\(modeID) is already in the enabled list; keeping the user's input sources")
            // 重新注册让系统发出变化通知，正在运行的沙盒应用才会重建刚清掉的缓存
            if clearedCaches { register() }
            return 0
        }
        register()
        // 刚替换完 Suzu.app 时系统在重建输入源缓存，已启用的 Suzu 会有一小会儿查不到。
        // 注册后再等一等，仍然没有才按首次安装处理，否则升级会切走用户正在用的输入法。
        if waitFor({ isEnabledInFreshProcess() }, seconds: 3) {
            InstallerTasks.log("\(modeID) is in the enabled list after registration; keeping the user's input sources")
            return 0
        }
        touch(firstEnableURL)
        guard waitFor({ Self.source(id: modeID) != nil }) else {
            InstallerTasks.log("\(modeID) did not appear after registration")
            return 1
        }
        // 输入模式只能在所属输入法启用后启用，先启用输入法本身。
        for id in [parentID, modeID] {
            if let source = Self.source(id: id) {
                InstallerTasks.log("enable \(id): \(TISEnableInputSource(source))")
            }
        }
        if waitFor({ isEnabledInFreshProcess() }, seconds: 10) {
            InstallerTasks.log("\(modeID) enabled")
            return 0
        }
        InstallerTasks.log("macOS did not add \(modeID) to the enabled list; the setup guide will ask the user to add it")
        return 1
    }

    private func register() {
        let status = TISRegisterInputSource(bundleURL as CFURL)
        InstallerTasks.log("register \(bundleURL.path): \(status)")
    }

    /// 清掉沙盒应用里没有 Suzu 的输入源缓存，要在注册之前做。返回是否清掉了。
    private func clearSandboxCaches() -> Bool {
        guard let root = SandboxInputSourceCache.root else { return false }
        let result = SandboxInputSourceCache.removeStale(in: root, appPath: bundleURL.path)
        InstallerTasks.log("cleared stale input source caches of \(result.removed.count) sandboxed apps, \(result.failed) failed")
        return !result.removed.isEmpty
    }

    /// 安装的最后一步。首次安装时切换到 Suzu（已启用时）并打开设置引导；升级时什么都不做。
    func finish() -> Int32 {
        guard FileManager.default.fileExists(atPath: firstEnableURL.path) else {
            InstallerTasks.log("upgrade; keeping the current input source")
            // 还没看过联合推理介绍的老用户，升级后打开一次设置，设置会停在引导的推理模式这一步
            if !FileManager.default.fileExists(atPath: introURL.path),
               ProcessInfo.processInfo.environment["COMMAND_LINE_INSTALL"] == nil {
                openSettings(arguments: [])
            }
            return 0
        }
        remove(firstEnableURL)
        touch(selectURL)
        if isEnabledInFreshProcess() {
            selectIfRequestedByInstaller()
        }
        if ProcessInfo.processInfo.environment["COMMAND_LINE_INSTALL"] != nil {
            InstallerTasks.log("command line install; not opening the setup guide")
            return 0
        }
        openSettings(arguments: ["--setup"])
        return 0
    }

    private func openSettings(arguments: [String]) {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/open")
        process.arguments = ["-n", helperURL.path] + (arguments.isEmpty ? [] : ["--args"] + arguments)
        do {
            try process.run()
            process.waitUntilExit()
            InstallerTasks.log("opened the setup guide \(arguments): \(process.terminationStatus)")
        } catch {
            InstallerTasks.log("could not open the setup guide: \(error.localizedDescription)")
        }
    }

    /// 首次安装留下标记时切到 Suzu，标记只用一次。返回是否切过去了。
    @discardableResult
    func selectIfRequestedByInstaller() -> Bool {
        guard FileManager.default.fileExists(atPath: selectURL.path) else { return false }
        remove(selectURL)
        guard let source = Self.source(id: modeID) else { return false }
        InstallerTasks.log("select \(modeID): \(TISSelectInputSource(source))")
        if waitFor({ Self.currentSourceID() == modeID }) {
            InstallerTasks.log("\(modeID) selected")
            return true
        }
        InstallerTasks.log("current input source is still \(Self.currentSourceID() ?? "unknown")")
        return false
    }

    /// 输入法本身的 ID，即去掉模式后缀的部分。
    var parentID: String { modeID.components(separatedBy: ".").dropLast().joined(separator: ".") }

    static func source(id: String) -> TISInputSource? {
        let query = [kTISPropertyInputSourceID as String: id] as CFDictionary
        return (TISCreateInputSourceList(query, true)?.takeRetainedValue() as? [TISInputSource])?.first
    }

    /// 系统的启用列表里有没有这个输入模式。菜单栏和系统设置都按这份列表显示。
    static func isListedAsEnabled(modeID: String) -> Bool {
        let list = TISCreateInputSourceList(nil, false)?.takeRetainedValue() as? [TISInputSource] ?? []
        return list.contains { source in
            guard let raw = TISGetInputSourceProperty(source, kTISPropertyInputSourceID) else { return false }
            return Unmanaged<CFString>.fromOpaque(raw).takeUnretainedValue() as String == modeID
        }
    }

    /// 起一个新进程回读启用列表。
    func isEnabledInFreshProcess() -> Bool {
        let process = Process()
        process.executableURL = URL(fileURLWithPath: CommandLine.arguments[0]).resolvingSymlinksInPath()
        process.arguments = ["enabled"]
        process.standardOutput = FileHandle.nullDevice
        guard (try? process.run()) != nil else { return false }
        process.waitUntilExit()
        return process.terminationStatus == 0
    }

    static func currentSourceID() -> String? {
        guard let source = TISCopyCurrentKeyboardInputSource()?.takeRetainedValue(),
              let raw = TISGetInputSourceProperty(source, kTISPropertyInputSourceID) else { return nil }
        return Unmanaged<CFString>.fromOpaque(raw).takeUnretainedValue() as String
    }

    private func touch(_ url: URL) {
        try? FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? Data().write(to: url)
    }

    private func remove(_ url: URL) {
        try? FileManager.default.removeItem(at: url)
    }

    /// 等条件成立，有上限，期间让出运行循环，系统的输入源通知能送达。
    private func waitFor(_ condition: () -> Bool, seconds: TimeInterval = 5) -> Bool {
        let deadline = Date().addingTimeInterval(seconds)
        while Date() < deadline {
            if condition() { return true }
            RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        }
        return condition()
    }
}

// MARK: - 换入新版

/// 系统安装器升级时先删旧包再放新包，中间有一秒多 Suzu 不在原处。这时只要有程序读输入法列表，
/// 系统就把 Suzu 从菜单栏的显示名单里去掉，放回来也不补：菜单里没有 Suzu 和 ABC，要移除再添加才恢复。
/// 所以安装包把新版放在旁边，由这里和旧版互换。
enum BundleReplacer {
    static func replace(_ target: String) -> Int32 {
        let source = InputSourceInstaller().bundleURL.path, fm = FileManager.default
        try? fm.createDirectory(atPath: (target as NSString).deletingLastPathComponent, withIntermediateDirectories: true)
        let upgrade = fm.fileExists(atPath: target)
        guard renamex_np(source, target, UInt32(upgrade ? RENAME_SWAP : RENAME_EXCL)) == 0 else {
            InstallerTasks.log("could not replace \(target): \(String(cString: strerror(errno)))")
            return 1
        }
        if upgrade { try? fm.removeItem(atPath: source) }   // 互换后这里是旧版
        InstallerTasks.log("\(upgrade ? "replaced" : "placed") \(target)")
        return 0
    }
}

// MARK: - 设置启动器

/// 把 Helpers/SuzuSettingsLauncher.app 复制成“Suzu 设置.app”。只替换自己装的那份（按包 ID 认），不动用户的同名应用。
struct LauncherInstaller {
    static let appName = "Suzu 设置.app"

    func install() -> Int32 {
        let fm = FileManager.default
        let executable = URL(fileURLWithPath: CommandLine.arguments[0]).resolvingSymlinksInPath()
        let source = executable.deletingLastPathComponent().appendingPathComponent("SuzuSettingsLauncher.app")
        guard let launcherID = Bundle(url: source)?.bundleIdentifier else {
            InstallerTasks.log("settings launcher not found at \(source.path)")
            return 1
        }
        let system = URL(fileURLWithPath: "/Applications", isDirectory: true)
        let user = fm.homeDirectoryForCurrentUser.appendingPathComponent("Applications", isDirectory: true)
        // 已经装过就留在原处；首次优先 /Applications，不可写（非管理员）时放 ~/Applications。
        let candidates = [system, user].filter { dir in
            let target = dir.appendingPathComponent(Self.appName)
            return Self.isOurs(target, id: launcherID)
        } + [system, user].filter { fm.isWritableFile(atPath: $0.path) || $0 == user }
        for dir in candidates {
            let target = dir.appendingPathComponent(Self.appName)
            if fm.fileExists(atPath: target.path), !Self.isOurs(target, id: launcherID) {
                InstallerTasks.log("\(target.path) belongs to another app; skipping")
                continue
            }
            do {
                try place(source, at: target)
                for other in [system, user] where other != dir {
                    let stale = other.appendingPathComponent(Self.appName)
                    if Self.isOurs(stale, id: launcherID) { try? fm.removeItem(at: stale) }
                }
                InstallerTasks.log("settings launcher at \(target.path): \(LSRegisterURL(target as CFURL, true))")
                return 0
            } catch {
                InstallerTasks.log("could not place the settings launcher at \(target.path): \(error.localizedDescription)")
            }
        }
        return 1
    }

    static func isOurs(_ url: URL, id: String) -> Bool {
        Bundle(url: url)?.bundleIdentifier == id
    }

    /// 先复制到同目录的临时名，再换入，换入失败时旧的那份不受影响。
    private func place(_ source: URL, at target: URL) throws {
        let fm = FileManager.default
        try fm.createDirectory(at: target.deletingLastPathComponent(), withIntermediateDirectories: true)
        let staging = target.deletingLastPathComponent().appendingPathComponent(".Suzu-settings-launcher.new.app")
        try? fm.removeItem(at: staging)
        try fm.copyItem(at: source, to: staging)
        if fm.fileExists(atPath: target.path) {
            _ = try fm.replaceItemAt(target, withItemAt: staging)
        } else {
            try fm.moveItem(at: staging, to: target)
        }
    }
}
