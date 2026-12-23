import Foundation

/// 前端订阅的所有通知。停用前端时一起取消，否则换下的旧版还会继续响应。
@MainActor
enum Subscriptions {
    private static var tokens: [(center: NotificationCenter, token: any NSObjectProtocol)] = []

    static func add(_ center: NotificationCenter, forName name: Notification.Name, object: Any?, queue: OperationQueue?,
                    using block: @escaping @Sendable (Notification) -> Void) {
        tokens.append((center, center.addObserver(forName: name, object: object, queue: queue, using: block)))
    }

    static func removeAll() {
        for (center, token) in tokens { center.removeObserver(token) }
        tokens = []
    }
}
