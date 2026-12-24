import Foundation

/// 设置 App 与更新程序之间的约定
enum UpdateHandoffChecks {
    private struct Failure: LocalizedError {
        let detail: String
        var errorDescription: String? { detail }
    }

    private static func check(_ condition: Bool, _ detail: String) throws {
        if !condition { throw Failure(detail: detail) }
    }

    static func run(in root: URL) throws {
        let fm = FileManager.default
        let home = URL(fileURLWithPath: "/Users/test")
        let app = home.appendingPathComponent("Library/Input Methods/Suzu.app")
        try check(UpdateHandoff.suzuApp(containing: UpdateHandoff.settingsApp(in: app)).path == app.path, "Settings app location")
        try check(UpdateHandoff.isInstalledForCurrentUser(app, home: home), "User install")
        for other in ["/Library/Input Methods/Suzu.app", "/Users/other/Library/Input Methods/Suzu.app", "/tmp/build/Suzu.app"] {
            try check(!UpdateHandoff.isInstalledForCurrentUser(URL(fileURLWithPath: other), home: home), "Not a user install: \(other)")
        }

        let request = UpdateHandoff.Request(package: URL(fileURLWithPath: "/a b/Suzu.pkg"), app: app, version: "2.4.0")
        try check(UpdateHandoff.Request(arguments: ["SuzuUpdater"] + request.arguments) == request, "Arguments round trip")
        try check(UpdateHandoff.Request(arguments: ["SuzuUpdater", "--package", "/a.pkg", "--app"]) == nil, "Incomplete arguments")

        // 换新时留下的旧应用包：还在用的留着，别的进程留下的删掉
        let kept = root.appendingPathComponent(".running")
        for pid in ["31", "314"] { try fm.createDirectory(at: kept.appendingPathComponent("\(pid)/Suzu.app"), withIntermediateDirectories: true) }
        RunningBundle.cleanup(in: root, executable: kept.path + "/314/Suzu.app/Contents/MacOS/Suzu")
        try check(try fm.contentsOfDirectory(atPath: kept.path) == ["314"], "Keep the bundle in use")
        RunningBundle.cleanup(in: root, executable: "/Applications/Suzu.app/Contents/MacOS/Suzu")
        try check(try fm.contentsOfDirectory(atPath: kept.path).isEmpty, "Remove bundles left by other processes")

        let child = Process()
        child.executableURL = URL(fileURLWithPath: "/usr/bin/true")
        try child.run()
        child.waitUntilExit()
        try check(UpdateHandoff.allAlive([]) && UpdateHandoff.allAlive([getpid()]), "Processes kept")
        try check(!UpdateHandoff.allAlive([getpid(), child.processIdentifier]), "A process was replaced")

        try check(UpdateHandoff.progress(fromInstallerLine: "installer:%97.750000") == 97.75, "Progress line")
        try check(UpdateHandoff.progress(fromInstallerLine: "installer:%120") == 100, "Progress is capped")
        for line in ["installer:PHASE:Preparing", "installer:STATUS:", "installer:%", ""] {
            try check(UpdateHandoff.progress(fromInstallerLine: line) == nil, "Not a progress line: \(line)")
        }

        let fake = root.appendingPathComponent("Suzu.app"), caches = root.appendingPathComponent("Caches")
        let helper = fake.appendingPathComponent("Contents/Helpers/SuzuUpdater.app")
        try check(UpdateHandoff.installedVersion(of: fake) == nil, "No version without Info.plist")
        try fm.createDirectory(at: helper, withIntermediateDirectories: true)
        for version in ["2.3.0", "2.4.0"] {   // 第二次读到的必须是新版本，暂存的副本也要换新
            try PropertyListSerialization.data(fromPropertyList: ["CFBundleShortVersionString": version], format: .xml, options: 0)
                .write(to: fake.appendingPathComponent("Contents/Info.plist"))
            try Data(version.utf8).write(to: helper.appendingPathComponent("marker"))
            try check(UpdateHandoff.installedVersion(of: fake) == version, "Installed version \(version)")
            let staged = try UpdateHandoff.stageUpdater(from: fake, caches: caches)
            try check(try String(contentsOf: staged.appendingPathComponent("marker"), encoding: .utf8) == version, "Staged updater \(version)")
        }
    }
}
