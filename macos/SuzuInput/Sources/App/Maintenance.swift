import Foundation

extension SuzuApp {
    private static var fuzzyDeployTask: Task<Void, Never>?

    // 在输入法进程合并连续勾选，设置窗口关闭后仍能部署。上一次部署未结束时保留最后一次请求。
    static func scheduleFuzzyDeploy() {
        fuzzyDeployTask?.cancel()
        fuzzyDeployTask = Task { @MainActor in
            try? await Task.sleep(for: .milliseconds(600))
            while !Task.isCancelled, let core {
                if !core.isDeploying {
                    let status = core.deploy(fullCheck: true)
                    if status == SUZU_OK { return }
                    if status != SUZU_E_NOT_READY {
                        reportUpdateFailure(nil)
                        return
                    }
                }
                try? await Task.sleep(for: .milliseconds(300))
            }
        }
    }

    static func notifyUpdateFinished() {
        DistributedNotificationCenter.default().postNotificationName(
            Notification.Name("izumiii.suzu.inputmethod.Suzu.updateFinished"),
            object: nil, userInfo: nil, deliverImmediately: true
        )
    }

    static func reportUpdateFailure(_ detail: String?) {
        active?.showNotice(detail ?? "更改未生效，请检查日志", duration: 4)
        DistributedNotificationCenter.default().postNotificationName(
            Notification.Name("izumiii.suzu.inputmethod.Suzu.updateFailed"),
            object: nil, userInfo: nil, deliverImmediately: true
        )
    }

    static func requestDeploy(fullCheck: Bool = true) {
        guard let core else { return }
        if core.deploy(fullCheck: fullCheck) != SUZU_OK { reportUpdateFailure(nil) }
    }
}
