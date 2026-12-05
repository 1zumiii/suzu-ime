import AppKit
import InputMethodKit
import os

/// 光标换词：不在打字时，用户用鼠标或方向键把光标移到已输入的文字上，候选窗列出可替换的同音词，
/// 按数字键或点击替换对应的一段。查词和打分在核心里（suzu_core_cursor_swap），这里只读写宿主文字。
/// 替换前核对光标没动、原文还在原处；宿主不支持按范围替换时什么也不改。
@MainActor
final class CursorSwapper {
    struct Offer {
        let caret: Int                       // 列出候选时的光标位置（宿主文档的 UTF-16 下标）
        let options: [CoreHandle.SwapOption]
        let ranges: [NSRange]                // 各候选在宿主文档里的替换范围
        let originals: [String]              // 各候选替换掉的原文
    }

    private static let readBefore = 40
    private static let readAfter = 24
    private static let delayMs = 120

    private(set) var offer: Offer?
    private(set) var pendingCaret: Int?
    private var token = 0
    private static let log = Logger(subsystem: "izumiii.suzu.inputmethod.Suzu", category: "cursor-swap")

    /// 作废进行中的查询和已列出的候选
    func cancel() {
        token += 1
        pendingCaret = nil
        if offer != nil { offer = nil }
        SuzuApp.core?.cancelCursorSwap()
    }

    /// 光标移动后稍等宿主更新选区，再读光标附近的文字去查；查到可列的候选时回调 show
    func schedule(client: IMKTextInput, show: @escaping @MainActor (Offer) -> Void) {
        cancel()
        guard SuzuApp.cursorSwapEnabled, let core = SuzuApp.core else {
            Self.log.info("skip: disabled or no core")
            return
        }
        let current = token
        nonisolated(unsafe) let host = client
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(Self.delayMs))
            guard let self, self.token == current else { return }
            let selection = host.selectedRange()
            guard selection.location != NSNotFound, selection.length == 0 else {
                Self.log.info("skip: selection \(selection.location) len \(selection.length)")
                return
            }
            let caret = selection.location
            self.pendingCaret = caret
            let total = host.length()
            let start = max(0, caret - Self.readBefore)
            let end = total > 0 ? min(total, caret + Self.readAfter) : caret + Self.readAfter
            guard var before = host.attributedSubstring(from: NSRange(location: start, length: caret - start))?.string
            else {
                Self.log.info("skip: host returned no text before caret \(caret) (length \(total))")
                return
            }
            var after = end > caret ? host.attributedSubstring(from: NSRange(location: caret, length: end - caret))?.string ?? "" : ""
            // 读取范围可能切开代理对：去掉开头、结尾不完整的字
            if let first = before.utf16.first, UTF16.isTrailSurrogate(first) { before = String(before.dropFirst()) }
            if let last = after.utf16.last, UTF16.isLeadSurrogate(last) { after = String(after.dropLast()) }
            let text = before + after
            let cursor = before.unicodeScalars.count
            let base = caret - before.utf16.count
            guard text.unicodeScalars.contains(where: { (0x4E00...0x9FFF).contains($0.value) }) else {
                Self.log.info("skip: no Han text near caret (\(text.utf16.count) units)")
                return
            }
            DispatchQueue.global(qos: .userInitiated).async {
                let t0 = Date()
                let options = core.cursorSwap(text: text, cursor: cursor)
                let ms = Int(Date().timeIntervalSince(t0) * 1000)
                Task { @MainActor [weak self] in
                    Self.log.info("core: \(options?.count ?? -1) options in \(ms) ms")
                    guard let self, self.token == current, let options, !options.isEmpty,
                          host.selectedRange().location == caret else { return }
                    self.pendingCaret = nil
                    let scalars = Array(text.unicodeScalars)
                    func utf16(_ n: Int) -> Int { scalars.prefix(n).reduce(0) { $0 + $1.utf16.count } }
                    var ranges: [NSRange] = []
                    var originals: [String] = []
                    for o in options {
                        guard o.start >= 0, o.end <= scalars.count, o.start < o.end else { return }
                        let s = utf16(o.start)
                        ranges.append(NSRange(location: base + s, length: utf16(o.end) - s))
                        originals.append(String(String.UnicodeScalarView(scalars[o.start..<o.end])))
                    }
                    let offer = Offer(caret: caret, options: options, ranges: ranges, originals: originals)
                    self.offer = offer
                    show(offer)
                }
            }
        }
    }

    /// 候选窗内容：替换范围不全相同时在注释里标出各自替换的原文
    func page(_ offer: Offer) -> CandidatePage {
        let mixed = Set(offer.ranges.map { "\($0.location):\($0.length)" }).count > 1
        let rows = offer.options.indices.map { i in
            CandidatePage.Row(text: offer.options[i].text, comment: mixed ? "替 \(offer.originals[i])" : nil,
                              label: "\(i + 1)")
        }
        return CandidatePage(rows: rows, highlighted: 0, number: 0, last: true)
    }

    /// 替换第 i 个候选。光标动过或原文已不在原处时不替换，返回 false
    @discardableResult
    func choose(_ i: Int, client: IMKTextInput) -> Bool {
        guard let offer, i >= 0, i < offer.options.count else { return false }
        cancel()
        let range = offer.ranges[i]
        guard client.selectedRange().location == offer.caret,
              client.attributedSubstring(from: range)?.string == offer.originals[i] else {
            Self.log.info("choose: host text changed, not replaced")
            return false
        }
        client.insertText(offer.options[i].text, replacementRange: range)
        return true
    }

    /// 键盘上的数字 1～9 对应的下标；不是时返回 nil
    static func digitIndex(_ event: NSEvent) -> Int? {
        guard event.type == .keyDown,
              event.modifierFlags.intersection([.command, .control, .option, .shift]).isEmpty,
              let ch = event.charactersIgnoringModifiers, ch.count == 1, let d = Int(ch), d >= 1 else { return nil }
        return d - 1
    }

    /// 只移动光标的键：方向键、Home、End、Page Up、Page Down
    static func movesCaret(_ event: NSEvent) -> Bool {
        event.type == .keyDown && [123, 124, 125, 126, 115, 119, 116, 121].contains(event.keyCode)
    }
}
