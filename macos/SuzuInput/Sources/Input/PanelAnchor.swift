import AppKit

/// 候选框对着哪里显示。应用偶尔漏报一次光标时沿用上一次的位置，从不上报的（一些游戏）放到窗口左下角
struct PanelAnchor {
    /// 本次组字里应用报过的位置
    private(set) var current: NSRect?
    /// 这次激活以来最近报过的位置。刚开始组字就漏报时先用它，候选框不会突然跳到角落
    private var last: NSRect?
    /// 本次组字定下的替代位置，中途不再变
    private var substitute: NSRect?
    private var missed = false

    /// 记下应用这次报的位置，返回可用的位置。报过带大小的，就不再理会宽高为 0 的
    mutating func report(_ rect: NSRect?) -> NSRect? {
        if let rect, rect.size != .zero || (Self.isPoint(current) && Self.isPoint(last)) {
            current = rect
            last = rect
        }
        return current
    }

    /// 本次组字还没有可用的位置时用
    mutating func standIn(_ find: () -> NSRect?) -> NSRect? {
        missed = true
        if let last { return last }
        if substitute == nil { substitute = find() }
        return substitute
    }

    /// 组字结束。整次都没报过位置时，更早的那个多半属于别的输入框，不再沿用
    mutating func end() {
        if missed, current == nil { last = nil }
        current = nil
        substitute = nil
        missed = false
    }

    /// 光标可能去了别处
    mutating func moved() { last = nil }

    private static func isPoint(_ rect: NSRect?) -> Bool { rect.map { $0.size == .zero } ?? true }
}

/// 应用窗口的位置。只读窗口的边框和层级，不需要屏幕录制或辅助功能权限，也不会弹窗询问
enum HostWindow {
    struct Info {
        let pid: pid_t
        let level: Int
        let frame: NSRect
    }

    /// windows 从前到后排列。优先取与输入框同一层级的，略过太小的浮窗
    static func pick(_ windows: [Info], pid: pid_t, level: Int) -> NSRect? {
        let own = windows.filter { $0.pid == pid && $0.frame.width >= 100 && $0.frame.height >= 40 }
        return (own.first { $0.level == level } ?? own.first)?.frame
    }

    /// 窗口在屏幕内那部分的左下角。高度让出一行，候选框往上弹时不压住贴着底边的输入框
    static func corner(of window: NSRect, screens: [NSRect]) -> NSRect? {
        let shown = screens.map { $0.intersection(window) }.filter { !$0.isEmpty }
        guard let part = shown.max(by: { $0.width * $0.height < $1.width * $1.height }) else { return nil }
        return NSRect(x: part.minX + 8, y: part.minY, width: 1, height: min(40, part.height))
    }

    /// 当前桌面上的窗口，坐标换成左下角为原点
    static func onScreen() -> [Info] {
        let top = NSScreen.screens.first?.frame.maxY ?? 0
        let options: CGWindowListOption = [.optionOnScreenOnly, .excludeDesktopElements]
        let list = CGWindowListCopyWindowInfo(options, kCGNullWindowID) as? [[String: Any]] ?? []
        return list.compactMap { item in
            guard let pid = item[kCGWindowOwnerPID as String] as? Int, let level = item[kCGWindowLayer as String] as? Int,
                  let bounds = item[kCGWindowBounds as String] as? NSDictionary,
                  let box = CGRect(dictionaryRepresentation: bounds) else { return nil }
            return Info(pid: pid_t(pid), level: level,
                        frame: NSRect(x: box.minX, y: top - box.maxY, width: box.width, height: box.height))
        }
    }

    /// appID 是输入框所在的应用。聚焦搜索这类浮窗不在最前，按应用标识找；有的游戏没有标识，取最前的应用
    @MainActor
    static func corner(app appID: String?, level: Int) -> NSRect? {
        let front = NSWorkspace.shared.frontmostApplication
        let named = appID.flatMap { $0.isEmpty || $0 == front?.bundleIdentifier ? nil : NSRunningApplication.runningApplications(withBundleIdentifier: $0).first }
        guard let app = named ?? front, let window = pick(onScreen(), pid: app.processIdentifier, level: level) else { return nil }
        return corner(of: window, screens: NSScreen.screens.map(\.frame))
    }
}
