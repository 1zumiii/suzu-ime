import Foundation

/// 编辑之后光标前文字的内存推算，不读宿主。读到的宿主快照只覆盖光标前最多 limit 个 UTF-16 单元。
enum HostTextEstimate {
    /// 上屏：文字插在光标处（有选区时替换选区，快照本来就只到选区开头）。
    static func commit(_ before: String, _ text: String, limit: Int) -> String {
        var result = before + text
        while result.utf16.count > limit, !result.isEmpty { result.removeFirst() }
        return result
    }

    /// 普通退格，选区已收拢：删掉最后一个字。最后一个字由多个码位组成（组合表情、附加符号等）时，
    /// 各应用一次删掉多少不一致，返回 nil 表示无法推算。
    static func deleteBackward(_ before: String) -> String? {
        guard let last = before.last else { return before }
        guard last.unicodeScalars.count == 1 else { return nil }
        return String(before.dropLast())
    }
}
