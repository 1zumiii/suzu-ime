import AppKit
import InputMethodKit

/// 上屏诊断（ime-231）：Electron 等宿主里偶发上屏多出前缀字母。只在用户目录有 input_log.enabled 时记，只写数字与应用标识，不写文字。
/// inline_diag.tsv 每行：毫秒时间戳、应用、上屏字数、前端记着的未上屏字数、宿主未上屏区间起点、长度、
/// 上屏前选区起点、长度、上屏后立即读的选区起点、多写字数、100 ms 后读的选区起点、100 ms 后的多写字数。
/// 多写字数 = 上屏后选区起点 −（宿主有未上屏区间时取它的起点，否则取上屏前选区起点）− 上屏字数，正常为 0；读不到时为 -9999。
@MainActor
enum InlineDiag {
    private static var checkedAt: TimeInterval = -1000
    private static var enabled = false
    private static let maxBytes: UInt64 = 1 << 20

    private static func isEnabled() -> Bool {
        let now = ProcessInfo.processInfo.systemUptime
        if now - checkedAt > 60 {
            checkedAt = now
            enabled = FileManager.default.fileExists(
                atPath: AppearanceSettings.defaultUserDataDir.appendingPathComponent("input_log.enabled").path)
        }
        return enabled
    }

    /// 代替 client.insertText 交给 InlinePresenter：不开诊断时原样上屏
    static func insert(_ client: IMKTextInput, appID: String?, frontMarked: Int) -> (Any, NSRange) -> Void {
        return { text, range in
            guard isEnabled() else {
                client.insertText(text, replacementRange: range)
                return
            }
            let marked = client.markedRange()
            let before = client.selectedRange()
            client.insertText(text, replacementRange: range)
            let after = client.selectedRange()
            let length = (text as? String)?.utf16.count ?? (text as? NSAttributedString)?.length ?? -1
            let base = marked.location != NSNotFound && marked.length > 0 ? marked.location : before.location
            func extra(_ sel: NSRange) -> Int {
                sel.location == NSNotFound || base == NSNotFound || length < 0 ? -9999 : sel.location - base - length
            }
            func num(_ v: Int) -> String { v == NSNotFound ? "-1" : String(v) }
            let head: [String] = [
                String(Int(Date().timeIntervalSince1970 * 1000)), appID ?? "-", String(length), String(frontMarked),
                num(marked.location), num(marked.length), num(before.location), num(before.length),
                num(after.location), String(extra(after)),
            ]
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) {
                let later = client.selectedRange()
                write((head + [num(later.location), String(extra(later))]).joined(separator: "\t") + "\n")
            }
        }
    }

    private static func write(_ line: String) {
        let url = AppearanceSettings.defaultUserDataDir.appendingPathComponent("inline_diag.tsv")
        let fm = FileManager.default
        if let size = (try? fm.attributesOfItem(atPath: url.path)[.size]) as? UInt64, size > maxBytes {
            let old = url.appendingPathExtension("old")
            try? fm.removeItem(at: old)
            try? fm.moveItem(at: url, to: old)
        }
        guard let data = line.data(using: .utf8) else { return }
        if let handle = try? FileHandle(forWritingTo: url) {
            defer { try? handle.close() }
            _ = try? handle.seekToEnd()
            try? handle.write(contentsOf: data)
        } else {
            try? data.write(to: url)
        }
    }
}
