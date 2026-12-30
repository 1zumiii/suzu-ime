import Foundation

/// 经蓝牙发给已配对设备的 WebDAV 设置（ime-303）。各平台的字段名相同。含密码，只在内存里经过
struct OfflineOffer: Codable, Equatable, Sendable {
    var service: String
    var address: String
    var account: String
    var password: String
    var code: String
    var allows_http = false

    var text: String { (try? JSONEncoder().encode(self)).map { String(decoding: $0, as: UTF8.self) } ?? "" }

    /// 内容不全时返回 nil
    static func parse(_ text: String) -> OfflineOffer? {
        guard let v = try? JSONDecoder().decode(OfflineOffer.self, from: Data(text.utf8)),
              !v.code.isEmpty, RemoteAddress.normalize(v.address) != nil else { return nil }
        return v
    }

    var draft: OfflineDraft { OfflineDraft(service: service, address: address, account: account, password: password, allowsHTTP: allows_http) }
}

extension OfflineActions {
    enum Offer: Equatable, Sendable {
        case ready(OfflineOffer)
        case failed(String)
    }

    /// 本机正在用的设置，发给另一台设备
    func offer() -> Offer {
        guard let s = RemoteService.load(from: userDataDir), let base = s.base, let password = secrets.read(s.secretKey) else {
            return .failed(String(localized: "本机没有存 WebDAV 的地址或密码"))
        }
        guard !RemoteAddress.isLoopback(base) else { return .failed(String(localized: "这个地址只有本机能用，请先在设置里换成局域网地址")) }
        guard let code = try? core.code(), !code.isEmpty else { return .failed(OfflineText.core(OfflineCore.Failure(status: .busy))) }
        return .ready(OfflineOffer(service: s.service, address: s.address, account: s.account, password: password, code: code, allows_http: s.allowsHTTP))
    }

    /// 本机已经在用另一个同步时，先不加入，免得两边的内容混在一起
    func conflicts(with offer: OfflineOffer) -> Bool {
        guard let s = try? core.state(), s.joined, s.phase != .moved else { return false }
        return (try? core.code()) != offer.code
    }
}

extension RemoteAddress {
    static func isLoopback(_ u: URL) -> Bool {
        let host = u.host()?.lowercased() ?? ""
        return host == "localhost" || reach(ip: host) == .loopback
    }
}
