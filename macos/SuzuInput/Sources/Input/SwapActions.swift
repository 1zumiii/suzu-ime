import AppKit
import InputMethodKit

/// 光标换词在输入会话里的几步：发起、列出候选、替换、作废
extension SuzuInputController {
    /// 发起一次换词。旧的换词先作废，列着的换词面板跟着收起（光标移到别处、改主意不换了都会走到这里）
    func scheduleSwap() {
        dismissSwap()
        guard SuzuApp.cursorSwapEnabled, !secure, SuzuApp.active === self, !CursorSwapper.unsupported(appID) else {
            return
        }
        syncCursorSwap()
        swapper.schedule(observer: caretObserver) { [weak self] offer in
            guard let self, SuzuApp.active === self, !self.secure, self.snapshot?.composing != true,
                  let host = self.host else { self?.swapper.cancel(); return }
            self.showSwap(offer, on: host)
        }
    }

    func showSwap(_ offer: CursorSwapper.Offer, on client: IMKTextInput) {
        guard let rect = offer.anchor, rect.size != .zero,
              PanelPlacement.screenIndex(for: rect, frames: NSScreen.screens.map(\.frame)) != nil else {
            swapper.cancel()
            return
        }
        _ = anchor.report(rect)
        SuzuApp.panel.show(page: swapper.page(offer), message: nil, anchor: rect,
                           hostLevel: Int(client.windowLevel())) { [weak self] action in
            guard let self, case .select(let index) = action, self.host != nil else { return }
            self.chooseSwap(index)
            SuzuApp.panel.hide()
        }
    }

    /// 原文已选中而宿主不让辅助功能写入时，按平时上屏的方式替换选区
    func chooseSwap(_ index: Int, typed: String? = nil) {
        let current = activation
        swapper.choose(index, typed: typed, observer: caretObserver) { [weak self] word in
            guard let self, SuzuApp.active === self, self.activation == current, !self.secure,
                  self.snapshot?.composing != true, let host = self.host else { return false }
            host.insertText(word, replacementRange: NSRange(location: NSNotFound, length: NSNotFound))
            self.reader?.invalidate()
            return true
        }
    }

    /// 换词面板收下了这个键。Qt 5 的应用（如微信）只看按键期间有没有上屏或组字，都没有就照样把键写进文字，
    /// 所以当场送一次空的组字。Firefox 不漏键，空组字反而会多触发一次组字结束
    func keepKey(_ offer: CursorSwapper.Offer) {
        guard !offer.writable, !CursorSwapper.isFirefox(appID) else { return }
        host?.setMarkedText("", selectionRange: NSRange(location: 0, length: 0),
                            replacementRange: NSRange(location: NSNotFound, length: NSNotFound))
    }

    /// 作废换词；列着换词面板时一并收起。正在组字（有输入候选）时面板属于输入候选，不动它
    func dismissSwap() {
        let shown = swapper.offer != nil
        swapper.cancel()
        if shown, candidates == nil { SuzuApp.panel.hide() }
    }
}
