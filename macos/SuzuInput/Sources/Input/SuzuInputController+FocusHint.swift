import AppKit
import InputMethodKit

extension SuzuInputController {
    /// 中英文在所有输入框之间共用，换到别处容易忘了还停在英文。激活时和焦点落进输入框时各看一次。
    /// 没有辅助功能权限时不知道焦点在哪，不提示
    func scheduleFocusHint() {
        guard MacInputPrefs.load().englishFocusHint, session?.getOption("ascii_mode") == true else { return }
        let current = activation
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(FocusHint.settle))
            guard let self, SuzuApp.active === self, self.activation == current, !self.updatePrivacy(), let host = self.host,
                  MacInputPrefs.load().englishFocusHint,
                  // 取不到光标多半不在输入框里，不像按键切换那样退到鼠标旁边
                  let caret = self.caretRect(in: host), caret.size != .zero,
                  Self.focusHint.claim(app: self.appID, ascii: self.session?.getOption("ascii_mode") == true,
                                       focused: self.reader?.fieldIsEditable == true,
                                       busy: self.isComposing || self.statusMessage != nil || self.swapper.offer != nil,
                                       typed: self.typed, now: ProcessInfo.processInfo.systemUptime) else { return }
            self.showNotice("英", duration: 0.9)
        }
    }

    /// 同步英文状态到顶边光条和十分钟闲置计时器
    func syncEnglishMode(_ ascii: Bool) {
        MenuBarIcon.shared.show(ascii: ascii)
        EnglishIdleTimer.shared.update(ascii: ascii)
    }

    /// 按键活动：英文模式若已闲置满十分钟则先切回中文，再刷新活动时间
    func noteEnglishActivity() {
        if EnglishIdleTimer.shared.noteActivity() {
            revertEnglishFromIdle()
        }
    }

    /// 英文模式十分钟无活动，自动切回中文
    func revertEnglishFromIdle() {
        guard let session, session.getOption("ascii_mode") == true else {
            syncEnglishMode(false)
            return
        }
        if let next = session.setOption("ascii_mode", value: false), let host {
            apply(next, to: host)
        }
        Self.focusHint.switched(app: appID, ascii: false, now: ProcessInfo.processInfo.systemUptime)
        syncEnglishMode(false)
    }

    /// 光标在屏幕上的位置。应用没给或给的不在任何屏幕上时为 nil。两种问法都只得到宽高为 0 的位置时也返回它
    func caretRect(in client: IMKTextInput) -> NSRect? {
        let displays = NSScreen.screens.map(\.frame)
        func onScreen(_ rect: NSRect) -> NSRect? { PanelPlacement.screenIndex(for: rect, frames: displays) != nil ? rect : nil }
        var line = NSRect.zero
        _ = client.attributes(forCharacterIndex: 0, lineHeightRectangle: &line)
        let first = onScreen(line)
        if let first, first.size != .zero { return first }
        let marked = client.markedRange()
        let index = marked.location != NSNotFound ? marked.location : client.selectedRange().location
        guard index != NSNotFound else { return first }
        let second = onScreen(client.firstRect(forCharacterRange: NSRange(location: index, length: 0), actualRange: nil))
        if let second, second.size != .zero { return second }
        return first ?? second
    }
}
