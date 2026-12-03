import AppKit
import Carbon

struct InlineComposition: Equatable {
    let text: String
    let caret: Int
    let selected: NSRange

    init(text: String, caret: Int, selectedStart: Int, selectedEnd: Int) {
        self.text = text
        let length = text.utf16.count
        self.caret = min(max(caret, 0), length)
        let start = min(max(selectedStart, 0), length)
        selected = NSRange(location: start, length: min(max(selectedEnd, start), length) - start)
    }

    // Rime may insert display spaces into spelling. Converted text has no safe 1:1 mapping.
    func rawCaret(at utf16Offset: Int, in rawInput: String) -> Int32? {
        guard (0...text.utf16.count).contains(utf16Offset) else { return nil }
        var rawScalars = rawInput.unicodeScalars.makeIterator()
        var next = rawScalars.next()
        var bytes = 0
        var utf16 = 0
        var offset: Int?
        for scalar in text.unicodeScalars {
            if utf16 == utf16Offset { offset = bytes }
            utf16 += scalar.utf16.count
            if scalar == next {
                bytes += scalar.utf8.count
                next = rawScalars.next()
            } else if scalar != " " {
                return nil
            }
        }
        guard next == nil else { return nil }
        if utf16 == utf16Offset { offset = bytes }
        return offset.flatMap { Int32(exactly: $0) }
    }
}

/// Applies each Core action once, with IMK's UTF-16 positions relative to marked text.
@MainActor
final class InlinePresenter {
    typealias Mark = (Any, NSRange, NSRange) -> Void
    typealias Style = (Int, NSRange) -> [NSAttributedString.Key: Any]?

    private(set) var marked: InlineComposition?
    private static let insertionRange = NSRange(location: NSNotFound, length: 0)

    func apply(commit: String?, composition: InlineComposition, insert: (Any, NSRange) -> Void, mark: Mark,
               style: Style? = nil) {
        if let commit {
            marked = nil
            insert(commit, Self.insertionRange)
        }
        guard !composition.text.isEmpty else {
            clear(mark: mark)
            return
        }
        guard marked != composition else { return }
        marked = composition
        let fullRange = NSRange(location: 0, length: composition.text.utf16.count)
        let baseAttrs = style?(Int(kTSMHiliteSelectedRawText), fullRange) ?? [
            .underlineStyle: NSUnderlineStyle.single.rawValue,
        ]
        let text = NSMutableAttributedString(string: composition.text, attributes: baseAttrs)
        if composition.selected.length > 0 && composition.selected.length < fullRange.length {
            let selAttrs = style?(Int(kTSMHiliteSelectedConvertedText), composition.selected) ?? [
                .underlineStyle: NSUnderlineStyle.thick.rawValue,
            ]
            text.addAttributes(selAttrs, range: composition.selected)
        }
        mark(text, NSRange(location: composition.caret, length: 0), Self.insertionRange)
    }

    func clear(mark: Mark) {
        guard marked != nil else { return }
        marked = nil
        mark("", NSRange(location: 0, length: 0), Self.insertionRange)
    }
}
