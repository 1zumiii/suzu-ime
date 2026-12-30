import Foundation

/// 可以单独关闭的一类内容，取值与核心一致
enum OfflinePart: String, CaseIterable, Sendable {
    case userdb, cold, recent, mapping

    var title: String {
        switch self {
        case .userdb: String(localized: "词频")
        case .cold: String(localized: "小黑屋")
        case .recent: String(localized: "最近用词")
        case .mapping: String(localized: "候选映射")
        }
    }
}

/// 核心给出的离线同步状态，字段见 suzu_core.h 的 suzu_sync_offline_status_json
struct OfflineState: Equatable, Sendable {
    enum Phase: String, Sendable { case ok, partial, waiting, moved }

    struct Device: Identifiable, Equatable, Sendable {
        let slot: String
        let isSelf: Bool
        let name: String
        let platform: String
        let uploaded: Date?
        let trouble: String                  // damaged、newer、rollback、content 或空
        let unmerged: [OfflinePart]
        let old: Bool                        // 换同步码之前的

        var id: String { "\(old) \(slot)" }
    }

    var joined = false
    var broken = false                       // 记录读不出来
    var phase = Phase.waiting
    var oldSpaces = 0
    var movedBy = ""
    var error = ""
    var checked: Date?
    var on: Set<OfflinePart> = []
    var devices: [Device] = []

    init() {}

    init(_ o: [String: Any]) {
        func date(_ v: Any?) -> Date? {
            guard let ms = (v as? NSNumber)?.doubleValue, ms > 0 else { return nil }
            return Date(timeIntervalSince1970: ms / 1000)
        }
        joined = o["joined"] as? Bool ?? false
        broken = o["broken"] as? Bool ?? false
        phase = Phase(rawValue: o["state"] as? String ?? "") ?? .waiting
        oldSpaces = (o["old_spaces"] as? NSNumber)?.intValue ?? 0
        movedBy = o["moved_by"] as? String ?? ""
        error = o["error"] as? String ?? ""
        checked = date(o["last_check_ms"])
        on = Set(OfflinePart.allCases.filter { o[$0.rawValue] as? Bool ?? false })
        devices = (o["devices"] as? [[String: Any]] ?? []).map {
            Device(slot: $0["slot"] as? String ?? "", isSelf: $0["self"] as? Bool ?? false, name: $0["name"] as? String ?? "",
                   platform: $0["platform"] as? String ?? "", uploaded: date($0["time_ms"]), trouble: $0["trouble"] as? String ?? "",
                   unmerged: ($0["unmerged"] as? [String] ?? []).compactMap(OfflinePart.init), old: $0["old"] as? Bool ?? false)
        }
    }

    /// 现在还在一起同步的设备，本机在最前
    var current: [Device] { devices.filter { !$0.old } }
}

// MARK: - 给用户看的文字

enum OfflineText {
    static func title(_ s: OfflineState) -> String {
        switch s.phase {
        case .ok: String(localized: "同步正常")
        case .partial: String(localized: "部分完成")
        case .waiting: String(localized: "等待上传")
        case .moved: String(localized: "需要重新加入")
        }
    }

    static func detail(_ s: OfflineState, auto: Bool = false, now: Date = Date()) -> String {
        switch s.phase {
        case .moved:
            return s.movedBy.isEmpty ? String(localized: "同步码已在另一台设备上更换") : String(localized: "同步码已在“\(s.movedBy)”上更换")
        case .partial:
            guard let d = s.current.first(where: { !$0.trouble.isEmpty }) else { break }
            return String(localized: "“\(name(d))”：\(trouble(d))")
        case .waiting:
            guard s.error.isEmpty else { return reason(s.error) }
            return auto ? String(localized: "本机有新内容，稍后自动上传") : String(localized: "本机有新内容，点“立即同步”上传")
        case .ok:
            break
        }
        return lastCheck(s, now: now)
    }

    static func lastCheck(_ s: OfflineState, now: Date = Date()) -> String {
        guard let checked = s.checked else { return String(localized: "还没有同步过") }
        return String(localized: "上次检查：\(ago(checked, now: now))")
    }

    static func ago(_ date: Date, now: Date = Date()) -> String {
        if now.timeIntervalSince(date) < 60 { return String(localized: "刚刚") }
        return RelativeDateTimeFormatter().localizedString(for: date, relativeTo: now)
    }

    static func name(_ d: OfflineState.Device) -> String { d.name.isEmpty ? String(localized: "未知设备") : d.name }

    static func uploaded(_ d: OfflineState.Device, now: Date = Date()) -> String {
        d.uploaded.map { String(localized: "最近上传：\(ago($0, now: now))") } ?? String(localized: "还没有上传过")
    }

    static func trouble(_ d: OfflineState.Device) -> String {
        switch d.trouble {
        case "": ""
        case "newer": String(localized: "它的版本较新，请更新本机的 Suzu")
        case "rollback": String(localized: "服务器给出了较早的内容，请在它上面再同步一次")
        case "damaged": String(localized: "内容不完整，请在它上面再同步一次")
        default: String(localized: "有内容读不了，请把两台设备都更新到最新版本")
        }
    }

    /// 远端错误的代号换成说明。核心给的原因本来就是一句话，照原样显示
    static func reason(_ code: String) -> String {
        switch code {
        case "auth": String(localized: "账号或密码不对")
        case "forbidden": String(localized: "这个账号不能读写该文件夹")
        case "unsupported": String(localized: "不支持该服务器的登录方式")
        case "not_found": String(localized: "服务器上没有这个文件夹，请检查地址")
        case "bad_address": String(localized: "这个地址不是 WebDAV 服务，请检查地址")
        case "untrusted": String(localized: "服务器的证书不可信，或地址已经变更")
        case "network": String(localized: "连不上服务器，请检查网络和地址")
        case "full": String(localized: "网盘空间已满")
        case "busy": String(localized: "服务器限制了访问次数，请半小时后再试")
        case "cancelled": String(localized: "上次同步已取消")
        case "interrupted": String(localized: "Suzu 刚刚重新启动，请再同步一次")
        case "other": String(localized: "服务器出错，请稍后再试")
        default: code
        }
    }

    static func probe(_ p: OfflineProbe) -> String {
        if p.step == "list" || !["other", "forbidden"].contains(p.error) { return reason(p.error) }
        return p.step == "write" ? String(localized: "能登录，但不能写入文件") : String(localized: "能写入文件，但读回的内容不对")
    }

    /// 删掉这些设备的文件会失去什么。本机关掉的类别和读不了的内容都没有合并过
    static func loss(_ devices: [OfflineState.Device]) -> String {
        devices.map { d in
            let what = d.trouble.isEmpty || d.trouble == "rollback" ? d.unmerged.map(\.title).joined(separator: "、") : String(localized: "全部内容")
            return "“\(name(d))”：\(what.isEmpty ? String(localized: "全部内容") : what)"
        }.joined(separator: "\n")
    }

    static func core(_ error: any Error) -> String {
        switch (error as? OfflineCore.Failure)?.status {
        case .invalid: String(localized: "同步码不对或已经更换，请核对后再试")
        case .busy: String(localized: "正在同步，请稍后再试")
        case .io: String(localized: "读写不了本机的同步记录")
        case nil: String(localized: "未连接到 Suzu 输入法进程，请先切换到 Suzu 输入法后再试。")
        default: String(localized: "没有完成，请稍后再试")
        }
    }
}
