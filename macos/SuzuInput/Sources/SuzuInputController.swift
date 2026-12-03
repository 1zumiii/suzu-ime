// IMK 控制器骨架：每个宿主输入会话一个实例，各持有一个 Suzu 会话。
// T4（ime-108）在这里补键码转换、预编辑、上屏与候选窗。当前所有按键交还宿主。
import AppKit
import InputMethodKit

@objc(SuzuInputController)
final class SuzuInputController: IMKInputController {
    private var session: SessionHandle?

    override init!(server: IMKServer!, delegate: Any!, client inputClient: Any!) {
        super.init(server: server, delegate: delegate, client: inputClient)
        // IMK 在主线程上创建控制器、回调各方法
        let core = MainActor.assumeIsolated { SuzuApp.core }
        session = core?.makeSession()
    }

    override func activateServer(_ sender: Any!) {
        super.activateServer(sender)
        let appID = (sender as? IMKTextInput)?.bundleIdentifier()
        _ = session?.activate(appID: appID, secureInput: IsSecureEventInputEnabled())
    }

    override func deactivateServer(_ sender: Any!) {
        _ = session?.deactivate()
        super.deactivateServer(sender)
    }

    override func recognizedEvents(_ sender: Any!) -> Int {
        Int(NSEvent.EventTypeMask.keyDown.union(.flagsChanged).rawValue)
    }

    override func handle(_ event: NSEvent!, client sender: Any!) -> Bool {
        // 待 T4：把 macOS 键码转成 Rime keysym，调用 processKey，按快照上屏、更新预编辑与候选窗
        false
    }
}

/// 进程级状态：一个核心实例，供所有控制器共用。
@MainActor
enum SuzuApp {
    static var core: CoreHandle?
}
