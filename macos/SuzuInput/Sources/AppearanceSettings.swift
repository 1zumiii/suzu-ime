import AppKit
import Foundation

struct AppearanceSettings: Codable, Equatable, Sendable {
    static let changedNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.appearanceChanged")
    static let fileName = "appearance.json"

    // 字体：空字符串表示 macOS 系统默认字体（与鼠须管默认一致）
    var fontFamily: String = ""
    var fontSize: Double = 17
    var labelFontSize: Double = 12
    var boldHighlight: Bool = false

    // 配色（#RRGGBB）
    var panelBackgroundHex: String = "#FFFFFF"
    var highlightBackgroundHex: String = "#7E55B4"
    var textColorHex: String = "#424242"
    var highlightTextColorHex: String = "#FFFFFF"
    var labelColorHex: String = "#7A7A7A"
    var commentColorHex: String = "#999999"

    // 尺寸与布局
    var cornerRadius: Double = 7
    var itemHeight: Double = 25
    var itemPaddingX: Double = 12
    var itemSpacing: Double = 3
    var panelPaddingX: Double = 5
    var panelPaddingY: Double = 3
    var showPagination: Bool = true

    static let suzuDefault = AppearanceSettings()

    static let wechatDefault: AppearanceSettings = {
        var s = AppearanceSettings()
        s.highlightBackgroundHex = "#00B175"
        s.cornerRadius = 5
        s.itemHeight = 24
        s.itemSpacing = 2
        s.panelPaddingX = 4
        s.panelPaddingY = 2
        s.showPagination = false
        return s
    }()

    static let lightMinimal: AppearanceSettings = {
        var s = AppearanceSettings()
        s.panelBackgroundHex = "#FBFBFB"
        s.highlightBackgroundHex = "#0A84FF"
        s.textColorHex = "#1D1D1F"
        s.highlightTextColorHex = "#FFFFFF"
        s.labelColorHex = "#86868B"
        s.commentColorHex = "#86868B"
        s.cornerRadius = 7
        return s
    }()

    static let darkMinimal: AppearanceSettings = {
        var s = AppearanceSettings()
        s.panelBackgroundHex = "#242528"
        s.highlightBackgroundHex = "#00B175"
        s.textColorHex = "#EAECEF"
        s.highlightTextColorHex = "#FFFFFF"
        s.labelColorHex = "#9A9FA8"
        s.commentColorHex = "#8E949E"
        s.cornerRadius = 7
        return s
    }()

    static var defaultUserDataDir: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Suzu", isDirectory: true)
    }

    static func fileURL(in userDataDir: URL = defaultUserDataDir) -> URL {
        userDataDir.appendingPathComponent(fileName, isDirectory: false)
    }

    static func load(from userDataDir: URL = defaultUserDataDir) -> AppearanceSettings {
        let url = fileURL(in: userDataDir)
        guard let data = try? Data(contentsOf: url),
              let decoded = try? JSONDecoder().decode(AppearanceSettings.self, from: data) else {
            return .suzuDefault
        }
        return decoded.clamped()
    }

    func save(to userDataDir: URL = defaultUserDataDir) throws {
        try FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        let data = try encoder.encode(clamped())
        try data.write(to: Self.fileURL(in: userDataDir), options: .atomic)
    }

    func prettyJSON() -> String {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        guard let data = try? encoder.encode(clamped()),
              let str = String(data: data, encoding: .utf8) else {
            return "{}"
        }
        return str
    }

    static func notifyChanged() {
        DistributedNotificationCenter.default().postNotificationName(
            changedNotification,
            object: nil,
            userInfo: nil,
            deliverImmediately: true
        )
    }

    func clamped() -> AppearanceSettings {
        var c = self
        c.fontSize = min(max(c.fontSize, 11), 28)
        c.labelFontSize = min(max(c.labelFontSize, 9), 20)
        c.cornerRadius = min(max(c.cornerRadius, 0), 16)
        c.itemHeight = min(max(c.itemHeight, 18), 44)
        c.itemPaddingX = min(max(c.itemPaddingX, 4), 28)
        c.itemSpacing = min(max(c.itemSpacing, 0), 16)
        c.panelPaddingX = min(max(c.panelPaddingX, 0), 16)
        c.panelPaddingY = min(max(c.panelPaddingY, 0), 14)
        return c
    }

    func resolvedTextFont(bold: Bool = false) -> NSFont {
        let size = CGFloat(fontSize)
        let trimmed = fontFamily.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            return NSFont.systemFont(ofSize: size, weight: bold ? .medium : .regular)
        }
        if let base = NSFont(name: trimmed, size: size) {
            if bold {
                return NSFontManager.shared.convert(base, toHaveTrait: .boldFontMask)
            }
            return base
        }
        let desc = NSFontDescriptor(fontAttributes: [.family: trimmed])
        if let familyFont = NSFont(descriptor: desc, size: size) {
            return bold ? NSFontManager.shared.convert(familyFont, toHaveTrait: .boldFontMask) : familyFont
        }
        return NSFont.systemFont(ofSize: size, weight: bold ? .medium : .regular)
    }

    func resolvedLabelFont() -> NSFont {
        let size = CGFloat(labelFontSize)
        let trimmed = fontFamily.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            return NSFont.systemFont(ofSize: size)
        }
        if let base = NSFont(name: trimmed, size: size) {
            return base
        }
        let desc = NSFontDescriptor(fontAttributes: [.family: trimmed])
        return NSFont(descriptor: desc, size: size) ?? NSFont.systemFont(ofSize: size)
    }

    static func nsColor(hex: String, fallback: NSColor) -> NSColor {
        let cleaned = hex.trimmingCharacters(in: .whitespacesAndNewlines)
            .replacingOccurrences(of: "#", with: "")
        guard cleaned.count == 6, let rgb = UInt32(cleaned, radix: 16) else { return fallback }
        let r = CGFloat((rgb >> 16) & 0xFF) / 255.0
        let g = CGFloat((rgb >> 8) & 0xFF) / 255.0
        let b = CGFloat(rgb & 0xFF) / 255.0
        return NSColor(srgbRed: r, green: g, blue: b, alpha: 1.0)
    }

    static func hexString(from nsColor: NSColor) -> String {
        guard let srgb = nsColor.usingColorSpace(.sRGB) else { return "#FFFFFF" }
        let r = Int((min(max(srgb.redComponent, 0), 1) * 255).rounded())
        let g = Int((min(max(srgb.greenComponent, 0), 1) * 255).rounded())
        let b = Int((min(max(srgb.blueComponent, 0), 1) * 255).rounded())
        return String(format: "#%02X%02X%02X", r, g, b)
    }
}
