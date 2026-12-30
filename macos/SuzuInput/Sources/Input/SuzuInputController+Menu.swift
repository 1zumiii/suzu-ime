import AppKit

/// 输入法菜单，以及点菜单项后做的事
extension SuzuInputController {
    /// 决定菜单内容的状态，没变就沿用上次的菜单
    struct MenuState: Equatable {
        var ready: Bool, ascii: Bool, traditional: Bool, asciiPunct: Bool
        var update: String?
        var ai: Int32?, stalled: Bool
        var core: Bool, canSync: Bool, hasUserData: Bool
    }
    /// 系统几乎每按一键就来要一次菜单，状态没变就不重建
    func menu() -> NSMenu? {
        let status = SuzuApp.core?.aiStatus()
        let state = MenuState(
            ready: session != nil,
            ascii: session?.getOption("ascii_mode") ?? snapshot?.asciiMode ?? false,
            traditional: session?.getOption("traditionalization") ?? false,
            asciiPunct: session?.getOption("ascii_punct") ?? snapshot?.asciiPunct ?? false,
            update: UpdateNotifier.shared.availableRelease?.version.description,
            ai: status?.state, stalled: status?.trip_reason == Int32(SUZU_TRIP_STALLED.rawValue),
            core: SuzuApp.core != nil, canSync: SuzuApp.core != nil && SuzuApp.core?.isDeploying != true,
            hasUserData: SuzuApp.userDataURL != nil)
        if state != menuState || builtMenu == nil {
            builtMenu = makeMenu(state, status)
            menuState = state
        }
        return builtMenu
    }

    private func makeMenu(_ state: MenuState, _ status: SuzuAiStatus?) -> NSMenu? {
        let menu = NSMenu()
        menu.autoenablesItems = false

        if let version = state.update {
            let updateItem = NSMenuItem(
                title: "有新版本 v\(version)…",
                action: #selector(openUpdate),
                keyEquivalent: ""
            )
            updateItem.target = self
            menu.addItem(updateItem)
            menu.addItem(NSMenuItem.separator())
        }

        let modeItem = NSMenuItem(
            title: state.ascii ? "切换为中文输入" : "切换为英文输入",
            action: #selector(toggleAsciiMode),
            keyEquivalent: ""
        )
        modeItem.target = self
        modeItem.isEnabled = state.ready
        menu.addItem(modeItem)

        let simpItem = NSMenuItem(
            title: state.traditional ? "切换为简体中文" : "切换为繁体中文",
            action: #selector(toggleTraditionalization),
            keyEquivalent: ""
        )
        simpItem.target = self
        simpItem.isEnabled = state.ready
        menu.addItem(simpItem)

        let punctItem = NSMenuItem(
            title: state.asciiPunct ? "切换为中文标点" : "切换为英文标点",
            action: #selector(toggleAsciiPunct),
            keyEquivalent: ""
        )
        punctItem.target = self
        punctItem.isEnabled = state.ready
        menu.addItem(punctItem)

        menu.addItem(NSMenuItem.separator())

        let aiStatusTitle = Self.aiStatusLabel(status)
        let statusItem = NSMenuItem(title: aiStatusTitle, action: nil, keyEquivalent: "")
        statusItem.isEnabled = false
        menu.addItem(statusItem)

        if let status {
            if status.state == Int32(SUZU_AI_TRIPPED.rawValue) {
                let stalled = state.stalled
                let restoreItem = NSMenuItem(
                    title: stalled ? "AI 推理无响应" : "恢复 AI 重排",
                    action: #selector(restoreAI),
                    keyEquivalent: ""
                )
                restoreItem.target = self
                restoreItem.isEnabled = !stalled
                menu.addItem(restoreItem)
            } else {
                let disabled = status.state == Int32(SUZU_AI_DISABLED.rawValue)
                let toggleAIItem = NSMenuItem(
                    title: disabled ? "开启 AI 重排" : "关闭 AI 重排",
                    action: #selector(toggleAI),
                    keyEquivalent: ""
                )
                toggleAIItem.target = self
                toggleAIItem.isEnabled = state.core
                menu.addItem(toggleAIItem)
            }
        }

        menu.addItem(NSMenuItem.separator())

        let settingsItem = NSMenuItem(title: "Suzu 设置…", action: #selector(openSettings), keyEquivalent: "")
        settingsItem.target = self
        menu.addItem(settingsItem)

        menu.addItem(NSMenuItem.separator())

        let syncItem = NSMenuItem(title: "同步用户数据", action: #selector(triggerSync), keyEquivalent: "")
        syncItem.target = self
        syncItem.isEnabled = state.canSync
        menu.addItem(syncItem)

        let dirItem = NSMenuItem(title: "打开用户数据目录", action: #selector(openUserDataDir), keyEquivalent: "")
        dirItem.target = self
        dirItem.isEnabled = state.hasUserData
        menu.addItem(dirItem)

        // IMK throws on an empty menu while building the menus dictionary, then drops the client
        // connection and deactivates the server. Return nil, as IMKInputController does by default.
        return menu.items.isEmpty ? nil : menu
    }

    private static func aiStatusLabel(_ status: SuzuAiStatus?) -> String {
        guard let status else { return "AI 重排：未初始化" }
        switch status.state {
        case Int32(SUZU_AI_READY.rawValue): return "AI 重排：已就绪"
        case Int32(SUZU_AI_LOADING.rawValue): return "AI 重排：加载中"
        case Int32(SUZU_AI_NO_MODEL.rawValue): return "AI 重排：未找到模型"
        case Int32(SUZU_AI_DISABLED.rawValue): return "AI 重排：已关闭"
        case Int32(SUZU_AI_BUSY.rawValue): return "AI 重排：忙时暂停"
        case Int32(SUZU_AI_TRIPPED.rawValue):
            let stalled = status.trip_reason == Int32(SUZU_TRIP_STALLED.rawValue)
            return stalled ? "AI 重排：推理无响应" : "AI 重排：出错，已暂停"
        default: return "AI 重排：未知状态"
        }
    }

    @objc private func toggleAsciiMode() {
        MainActor.assumeIsolated {
            guard let session else { return }
            let nextVal = !(session.getOption("ascii_mode") ?? snapshot?.asciiMode ?? false)
            if let next = session.setOption("ascii_mode", value: nextVal), let host {
                apply(next, to: host)
            }
            Self.focusHint.switched(app: appID, ascii: nextVal, now: ProcessInfo.processInfo.systemUptime)
            syncEnglishMode(nextVal)   // 点开菜单时可能已没有输入框，不经过 apply
            showNotice(nextVal ? "英文模式" : "中文模式", duration: 1.0)
        }
    }

    @objc private func toggleTraditionalization() {
        MainActor.assumeIsolated {
            guard let session else { return }
            let nextVal = !(session.getOption("traditionalization") ?? false)
            if let next = session.setOption("traditionalization", value: nextVal), let host {
                apply(next, to: host)
            }
            showNotice(nextVal ? "繁体中文" : "简体中文", duration: 1.0)
        }
    }

    @objc private func toggleAsciiPunct() {
        MainActor.assumeIsolated {
            guard let session else { return }
            let nextVal = !(session.getOption("ascii_punct") ?? snapshot?.asciiPunct ?? false)
            if let next = session.setOption("ascii_punct", value: nextVal), let host {
                apply(next, to: host)
            }
            showNotice(nextVal ? "英文标点" : "中文标点", duration: 1.0)
        }
    }

    @objc private func toggleAI() {
        MainActor.assumeIsolated {
            guard let core = SuzuApp.core, let status = core.aiStatus() else { return }
            let enable = status.state == Int32(SUZU_AI_DISABLED.rawValue)
            _ = core.setAIEnabled(enable)
            if let session, let next = session.setOption("ai_rerank", value: enable), let host {
                apply(next, to: host)
            }
            showNotice(enable ? "AI 重排已开启" : "AI 重排已关闭", duration: 1.2)
        }
    }

    @objc private func restoreAI() {
        MainActor.assumeIsolated {
            SuzuApp.core?.resetAI()
            showNotice("已恢复 AI 重排", duration: 1.2)
        }
    }

    @objc private func openUpdate() {
        MainActor.assumeIsolated { SuzuApp.openSettingsApp(showUpdate: true) }
    }

    @objc private func openSettings() {
        MainActor.assumeIsolated { SuzuApp.openSettingsApp() }
    }

    @objc private func triggerSync() {
        MainActor.assumeIsolated { SuzuApp.requestSync() }
    }

    @objc private func openUserDataDir() {
        MainActor.assumeIsolated {
            if let url = SuzuApp.userDataURL {
                NSWorkspace.shared.open(url)
            }
        }
    }
}
