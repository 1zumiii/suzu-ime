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

    /// 每次应用快照记一行到内存环（不落盘）：时间、事件类型、键码（字母数字键记 -2，不记是哪个）、Rime 原始输入长度、预编辑长度、上屏长度、候选数、handled。
    /// 上屏字数多于前端记着的未上屏字数时，把环整个写进 inline_diag_ring.tsv，用来看多出来的字是哪一步进了输入
    private static var ring: [String] = []

    private static func note(_ next: Snapshot) {
        let ev = NSApp.currentEvent
        var code = -1
        if let ev {
            switch ev.type {
            case .keyDown, .keyUp:
                let ch = ev.charactersIgnoringModifiers ?? ""
                code = ch.count == 1 && ch.unicodeScalars.allSatisfy({ CharacterSet.alphanumerics.contains($0) }) ? -2 : Int(ev.keyCode)
            case .flagsChanged: code = Int(ev.keyCode)
            default: code = -3
            }
        }
        let row = [String(Int(Date().timeIntervalSince1970 * 1000)), String(ev.map { Int($0.type.rawValue) } ?? -1), String(code),
                   String(next.rawInput?.utf16.count ?? -1), String(next.preedit.utf16.count),
                   String(next.commitText?.utf16.count ?? -1), String(next.candidateCount), next.handled ? "1" : "0"]
        ring.append(row.joined(separator: "\t"))
        if ring.count > 60 { ring.removeFirst(ring.count - 60) }
    }

    /// 代替 client.insertText 交给 InlinePresenter：不开诊断时原样上屏
    static func insert(_ client: IMKTextInput, appID: String?, frontMarked: Int, next: Snapshot) -> (Any, NSRange) -> Void {
        if isEnabled() { note(next) }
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
            if length > frontMarked {
                write(["# \(head[0]) \(appID ?? "-") commit=\(length) marked=\(frontMarked)"] + ring, to: "inline_diag_ring.tsv")
                ring.removeAll()
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) {
                let later = client.selectedRange()
                write((head + [num(later.location), String(extra(later))]).joined(separator: "\t") + "\n")
            }
        }
    }

    private static func write(_ lines: [String], to name: String) {
        write(lines.joined(separator: "\n") + "\n", to: name)
    }

    private static func write(_ line: String, to name: String = "inline_diag.tsv") {
        let url = AppearanceSettings.defaultUserDataDir.appendingPathComponent(name)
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
