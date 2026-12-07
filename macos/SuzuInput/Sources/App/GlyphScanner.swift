import CoreText
import Foundation
import os

/// 找出本机字体画不出的字，写成用户目录的 glyph_missing.txt（input-core 的字形守卫读取，含这些字的候选不再显示）。
/// 清单不存在或 macOS 版本变了才扫，在后台低优先级线程里跑，不阻塞启动。
/// 判断方法与扫描范围同 macos/squirrel/glyph_scan.swift 与 Android 的 GlyphScan.kt：
/// 从 PingFang SC 出发让 CoreText 选回退字体，回退到 LastResort 或取不到字形的算画不出。
enum GlyphScanner {
    static let fileName = "glyph_missing.txt"

    private static let ranges: [ClosedRange<UInt32>] = [
        0x2600...0x27BF, 0x2B00...0x2BFF,  // 杂项符号、装饰符号、箭头补充
        0x3400...0x4DBF, 0x4E00...0x9FFF,  // 扩展 A、基本区
        0xF900...0xFAFF,                   // 兼容汉字
        0x1F000...0x1FAFF,                 // 表情与符号
        0x20000...0x323AF,                 // 扩展 B 到 H、I，兼容汉字补充
    ]

    static func startIfNeeded(userDataDir: URL) {
        let url = userDataDir.appendingPathComponent(fileName)
        let tag = "macOS \(ProcessInfo.processInfo.operatingSystemVersionString)，"
        if let head = try? String(contentsOf: url, encoding: .utf8).prefix(200), head.contains(tag) { return }
        DispatchQueue.global(qos: .background).async {
            scan(to: url, tag: tag)
        }
    }

    private nonisolated static func drawable(_ cp: UInt32, base: CTFont) -> Bool {
        guard let sc = Unicode.Scalar(cp) else { return false }
        let s = String(Character(sc))
        var units = Array(s.utf16)
        let font = CTFontCreateForString(base, s as CFString, CFRange(location: 0, length: units.count))
        if (CTFontCopyPostScriptName(font) as String) == "LastResort" { return false }
        var glyphs = [CGGlyph](repeating: 0, count: units.count)
        return CTFontGetGlyphsForCharacters(font, &units, &glyphs, units.count)
    }

    private nonisolated static func scan(to url: URL, tag: String) {
        let t0 = Date()
        let base = CTFontCreateWithName("PingFang SC" as CFString, 16, nil)
        var lines: [String] = []
        var total = 0
        for r in ranges {
            var start: UInt32?
            var cp = r.lowerBound
            while true {
                let miss = !drawable(cp, base: base)
                if miss {
                    total += 1
                    if start == nil { start = cp }
                }
                if !miss || cp == r.upperBound, let s = start {
                    let end = miss ? cp : cp - 1
                    lines.append(s == end ? String(s, radix: 16, uppercase: true)
                        : "\(String(s, radix: 16, uppercase: true))-\(String(end, radix: 16, uppercase: true))")
                    start = nil
                }
                if cp == r.upperBound { break }
                cp += 1
            }
        }
        let header = "# 本机字体画不出的字（\(tag)\(ISO8601DateFormatter().string(from: Date()))），由 Suzu 生成\n"
        let log = Logger(subsystem: Bundle.main.bundleIdentifier ?? "Suzu", category: "glyph")
        do {
            try (header + lines.joined(separator: "\n") + "\n").write(to: url, atomically: true, encoding: .utf8)
            log.info("glyph scan: \(total) missing in \(lines.count) ranges, \(Date().timeIntervalSince(t0), format: .fixed(precision: 1)) s")
        } catch {
            log.error("glyph scan write failed: \(error.localizedDescription)")
        }
    }
}
