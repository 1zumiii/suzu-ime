import AppKit

/// 英文状态开关、顶边光条与十分钟无活动切回中文的校验
enum MenuBarIconChecks {
    static func run() throws {
        try MainActor.assumeIsolated {
            // 默认全部关闭，读写往返正确
            let defaults = MacInputPrefs()
            try FrontendChecks.check(!defaults.englishTopGlow && !defaults.englishFocusHint && !defaults.englishIdleRevert, "All English helpers default off")
            let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("suzu-prefs-\(UUID().uuidString)")
            defer { try? FileManager.default.removeItem(at: tmp) }
            try FrontendChecks.check(MacInputPrefs.load(from: tmp) == defaults, "Missing prefs file falls back to defaults")
            var custom = MacInputPrefs(englishTopGlow: true, englishFocusHint: false, englishIdleRevert: true)
            custom.windowScale = 0.85
            custom.save(to: tmp, notify: false)
            try FrontendChecks.check(MacInputPrefs.load(from: tmp) == custom, "Saved prefs round-trip cleanly")

            // 顶边光条仅在开关打开、当前为 Suzu 且停在英文时显示
            try FrontendChecks.check(!MenuBarIcon.shouldShow(enabled: false, ours: true, ascii: true), "Hidden when disabled")
            try FrontendChecks.check(!MenuBarIcon.shouldShow(enabled: true, ours: false, ascii: true), "Hidden on other IME in English")
            try FrontendChecks.check(!MenuBarIcon.shouldShow(enabled: true, ours: true, ascii: false), "Hidden on Suzu in Chinese")
            try FrontendChecks.check(MenuBarIcon.shouldShow(enabled: true, ours: true, ascii: true), "Visible when enabled on Suzu in English")

            // 十分钟无活动自动切回中文判定
            let t0 = Date(timeIntervalSinceReferenceDate: 10_000)
            try FrontendChecks.check(!EnglishIdleTimer.isExpired(enabled: false, ascii: true, lastActivity: t0, now: t0.addingTimeInterval(700)), "Disabled timer never expires")
            try FrontendChecks.check(!EnglishIdleTimer.isExpired(enabled: true, ascii: false, lastActivity: t0, now: t0.addingTimeInterval(700)), "Chinese mode never expires")
            try FrontendChecks.check(!EnglishIdleTimer.isExpired(enabled: true, ascii: true, lastActivity: t0, now: t0.addingTimeInterval(599)), "Not expired before 10 minutes")
            try FrontendChecks.check(EnglishIdleTimer.isExpired(enabled: true, ascii: true, lastActivity: t0, now: t0.addingTimeInterval(600)), "Expires at 10 minutes of inactivity")

            let screen = NSRect(x: 0, y: 0, width: 1512, height: 982)
            let withBar = MenuBarIcon.barFrame(screenFrame: screen, visibleFrame: NSRect(x: 0, y: 0, width: 1512, height: 944), height: 2.5)
            try FrontendChecks.check(withBar == NSRect(x: 0, y: 941.5, width: 1512, height: 2.5), "Sticks below the menu bar")
            let hiddenBar = MenuBarIcon.barFrame(screenFrame: screen, visibleFrame: screen, height: 2.5)
            try FrontendChecks.check(hiddenBar == NSRect(x: 0, y: 979.5, width: 1512, height: 2.5), "Sticks to screen top when menu bar is hidden")

            for dark in [true, false] {
                let image = MenuBarIcon.glowImage(width: 200, height: 6, dark: dark)
                try FrontendChecks.check(!image.isTemplate, "Glow keeps its purple color")
                let pixels = try bitmap(image)
                guard let centerTop = pixels.colorAt(x: 100, y: 0), let edge = pixels.colorAt(x: 0, y: 0) else {
                    throw FrontendChecks.Failure(detail: "Unreadable glow")
                }
                try FrontendChecks.check(edge.alphaComponent < 0.05, "Horizontal edge fades out")
                try FrontendChecks.check(centerTop.alphaComponent > 0.6 && centerTop.blueComponent > centerTop.redComponent && centerTop.redComponent > centerTop.greenComponent, "Center core is purple")
            }
        }
    }

    @MainActor
    private static func bitmap(_ image: NSImage) throws -> NSBitmapImageRep {
        let w = Int(image.size.width), h = Int(image.size.height)
        guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: w, pixelsHigh: h, bitsPerSample: 8, samplesPerPixel: 4,
                                         hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0),
              let context = NSGraphicsContext(bitmapImageRep: rep) else { throw FrontendChecks.Failure(detail: "No bitmap") }
        NSGraphicsContext.saveGraphicsState()
        defer { NSGraphicsContext.restoreGraphicsState() }
        NSGraphicsContext.current = context
        image.draw(in: NSRect(x: 0, y: 0, width: w, height: h))
        return rep
    }
}
