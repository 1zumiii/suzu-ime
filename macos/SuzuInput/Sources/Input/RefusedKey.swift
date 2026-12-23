import AppKit
import Carbon

/// 组字中核心不处理、要交给应用的键。应用会拿它改选区或文字时，要先结束拼音：否则应用全选后退格仍归核心，
/// 写回剩下的拼音会把选中的已上屏文字一起替换掉；移走光标后，拼音会留在原处又在新位置重写一遍。
/// 分类与 Windows 的 KeyFlow::OnRefusedChord 对应，多了 Mac 的行首行尾、按词删除和 Control 编辑键。
enum RefusedKey {
    case keep             // 复制、保存等不动文字和选区：拼音留着，交给应用
    case cancelThenPass   // 取消拼音，再交给应用
    case cancelOnly       // 撤销、往回删：正在打的拼音就是要去掉的内容，取消它就够了，不再动已上屏的字

    static func of(_ code: UInt16, flags: NSEvent.ModifierFlags, unmodified: String?) -> RefusedKey {
        let mods = flags.intersection([.command, .control, .option])
        guard !mods.isEmpty else { return .keep }
        switch Int(code) {
        case kVK_Delete: return mods == .command || mods == .option ? .cancelOnly : .keep
        case kVK_ForwardDelete, kVK_LeftArrow, kVK_RightArrow, kVK_UpArrow, kVK_DownArrow, kVK_Home, kVK_End: return .cancelThenPass
        default: break
        }
        let key = unmodified?.lowercased() ?? ""
        if mods.contains(.command) {
            switch key {
            case "z" where mods == .command: return flags.contains(.shift) ? .cancelThenPass : .cancelOnly
            case "a", "x", "y": return mods == .command ? .cancelThenPass : .keep
            case "v": return mods.contains(.control) ? .keep : .cancelThenPass     // Option+Shift+Command+V：粘贴并匹配样式
            default: return .keep
            }
        }
        if mods == .control {        // 系统文本框的 Emacs 编辑键
            return key == "h" ? .cancelOnly : !key.isEmpty && "abefknopvy".contains(key) ? .cancelThenPass : .keep
        }
        // Option 加字符键输入的是特殊字符，会替换掉正在显示的拼音
        let types = key.unicodeScalars.count == 1 && key.unicodeScalars.allSatisfy { $0.value > 0x20 && $0.value != 0x7f }
        return mods == .option && types ? .cancelThenPass : .keep
    }
}
