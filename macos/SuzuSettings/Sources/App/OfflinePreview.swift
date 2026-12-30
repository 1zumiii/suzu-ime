import AppKit
import SwiftUI

/// 把 WebDAV 同步的几种状态画成 PNG（--render-offline <文件夹>），不连输入法，也不读钥匙串
@MainActor
enum OfflinePreview {
    static func main(_ folder: String) -> Int32 {
        let dir = URL(fileURLWithPath: folder)
        let now = Date()
        func ms(_ ago: Double) -> Double { (now.timeIntervalSince1970 - ago) * 1000 }
        func device(_ slot: String, _ name: String, _ platform: String, ago: Double, own: Bool = false, trouble: String = "") -> [String: Any] {
            ["slot": slot, "self": own, "name": name, "platform": platform, "time_ms": ms(ago), "trouble": trouble, "unmerged": [String](), "old": false]
        }
        let devices = [device("a", "书房的 Mac", "macos", ago: 300, own: true), device("b", "公司电脑", "windows", ago: 86400), device("c", "手机", "android", ago: 7200)]
        func state(_ phase: String, _ more: [String: Any] = [:]) -> OfflineState {
            var o: [String: Any] = ["joined": true, "state": phase, "last_check_ms": ms(300), "userdb": true, "cold": true, "recent": true, "mapping": true, "devices": devices]
            o.merge(more) { $1 }
            return OfflineState(o)
        }
        let service = RemoteService(service: "webdav", address: "https://cloud.example.com/dav/", account: "someone@example.com")
        let home = OfflineStore(preview: state("ok"), service: RemoteService(service: "webdav", address: "http://192.168.1.20:5244/dav/", account: "suzu", allowsHTTP: true))
        let states: [(String, OfflineStore)] = [
            ("off", OfflineStore(preview: OfflineState(["joined": false]), service: nil)),
            ("on", OfflineStore(preview: state("ok"), service: service)),
            ("working", OfflineStore(preview: state("waiting"), service: service, working: .sync)),
            ("error", OfflineStore(preview: state("waiting", ["error": "auth"]), service: service)),
            ("partial", OfflineStore(preview: state("partial", ["devices": [devices[0], device("b", "公司电脑", "windows", ago: 86400, trouble: "newer")]]), service: service)),
            ("moved", OfflineStore(preview: state("moved", ["moved_by": "公司电脑"]), service: service)),
        ]
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            for dark in [false, true] {
                let tail = dark ? "dark" : "light"
                for (name, store) in states {
                    try draw(SettingsForm { OfflineSection(store: store, open: name == "on" || name == "partial") }, width: 640, dark, dir.appendingPathComponent("\(name)-\(tail).png"))
                }
                try draw(OfflineSetupSheet(store: states[0].1, mode: .create), width: 480, dark, dir.appendingPathComponent("create-\(tail).png"))
                try draw(OfflineSetupSheet(store: states[0].1, mode: .join), width: 480, dark, dir.appendingPathComponent("join-\(tail).png"))
                try draw(OfflineSetupSheet(store: states[1].1, mode: .edit), width: 480, dark, dir.appendingPathComponent("edit-\(tail).png"))
                try draw(OfflineSetupSheet(store: home, mode: .edit), width: 480, dark, dir.appendingPathComponent("edit-home-\(tail).png"))
                let offer = OfflineOffer(service: "webdav", address: "http://192.168.1.20:5244/dav/", account: "suzu", password: "password", code: "K7M2Q-9XPTD-4HWRA-B6N3E-Y8CFJ", allows_http: true)
                try draw(OfflineSetupSheet(store: states[0].1, mode: .offered(.init(from: "书房的 Mac", offer: offer))), width: 480, dark, dir.appendingPathComponent("offered-\(tail).png"))
                try draw(OfflineCodeSheet(store: states[1].1), width: 440, dark, dir.appendingPathComponent("code-\(tail).png"))
            }
            return 0
        } catch {
            fputs("\(error.localizedDescription)\n", stderr)
            return 1
        }
    }

    private static func draw(_ view: some View, width: CGFloat, _ dark: Bool, _ url: URL) throws {
        let win = NSWindow(contentRect: NSRect(x: -9000, y: -9000, width: width, height: 640), styleMask: [.borderless], backing: .buffered, defer: false)
        win.isReleasedWhenClosed = false
        win.alphaValue = 0
        win.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
        let host = NSHostingView(rootView: view.frame(width: width).background(Color(nsColor: .windowBackgroundColor)))
        win.contentView = host
        defer { win.close() }
        func settle() {
            let end = Date().addingTimeInterval(0.3)
            while Date() < end { RunLoop.main.run(mode: .default, before: Date().addingTimeInterval(0.02)) }
            host.layoutSubtreeIfNeeded()
        }
        settle()
        win.setContentSize(NSSize(width: width, height: min(640, max(120, host.fittingSize.height))))
        settle()
        guard let rep = host.bitmapImageRepForCachingDisplay(in: host.bounds) else { throw CocoaError(.fileWriteUnknown) }
        host.cacheDisplay(in: host.bounds, to: rep)
        guard let png = rep.representation(using: .png, properties: [:]) else { throw CocoaError(.fileWriteUnknown) }
        try png.write(to: url)
    }
}
