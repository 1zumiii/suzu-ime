import CryptoKit
import Foundation
import Security

/// 可用的一种服务，由适配器声明
struct RemoteAdapter: Decodable, Identifiable, Equatable, Sendable {
    struct Field: Decodable, Equatable, Sendable {
        let kind: String                     // url、account、password 或 text
        let key: String
        let label: String
        let preset: String
        let help_url: String
    }

    let id: String
    let name: String
    let fields: [Field]

    func field(_ kind: String) -> Field? { fields.first { $0.kind == kind } }

    /// 没有编进适配器时为空，界面上就没有 WebDAV 同步
    static let all: [RemoteAdapter] = {
        let s = suzu_remote_adapters()
        defer { suzu_remote_free(s) }
        return (try? JSONDecoder().decode([RemoteAdapter].self, from: Data(String(cString: s).utf8))) ?? []
    }()
}

/// 本机用的服务，不含密码。存在 suzu_sync 里，不随设置备份和配置同步带走
struct RemoteService: Codable, Equatable, Sendable {
    var service: String
    var address: String                      // 用户确认过的地址，不含同步用的文件夹
    var account: String
    var allowsHTTP = false                   // 允许用 http 连内网。每台设备各自确认

    var base: URL? { RemoteAddress.normalize(address) }
    var root: URL? { base.map(RemoteAddress.root) }

    /// 换了服务器或账号就不同，搬运时据此丢掉旧的下载记录。写进本机文件，所以取哈希
    var identity: String {
        SHA256.hash(data: Data("\(root?.absoluteString ?? address)\n\(account)".utf8)).prefix(16).map { String(format: "%02x", $0) }.joined()
    }

    /// 密码按来源和账号存，换了其中一样就要重新填
    var secretKey: String { "\(base.map(RemoteAddress.origin) ?? address) \(account)" }

    static func file(in userDataDir: URL) -> URL { userDataDir.appendingPathComponent("suzu_sync/offline_remote.json") }

    static func load(from userDataDir: URL) -> RemoteService? {
        guard let data = try? Data(contentsOf: file(in: userDataDir)) else { return nil }
        return try? JSONDecoder().decode(RemoteService.self, from: data)
    }

    func save(to userDataDir: URL) throws {
        let url = Self.file(in: userDataDir)
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try JSONEncoder().encode(self).write(to: url, options: .atomic)
        try FileManager.default.setAttributes([.posixPermissions: 0o600], ofItemAtPath: url.path)
    }

    static func remove(from userDataDir: URL) { try? FileManager.default.removeItem(at: file(in: userDataDir)) }
}

/// WebDAV 密码的存放处。要等另一个进程回答，在后台线程调用
protocol SecretStore: Sendable {
    func read(_ key: String) -> String?
    func write(_ key: String, _ value: String) -> Bool
    func remove(_ key: String)
}

/// 与 PasswordKeeper/main.m 里的一致，改了要重编译它
@objc private protocol SuzuPasswordKeeper {
    @objc(read:reply:) func read(_ account: String, reply: @escaping (Int32, String?) -> Void)
    @objc(write:value:reply:) func write(_ account: String, value: String, reply: @escaping (Int32) -> Void)
    @objc(remove:reply:) func remove(_ account: String, reply: @escaping (Int32) -> Void)
}

/// 登录钥匙串，经 PasswordKeeper 存取。为什么不直接用钥匙串，见 PasswordKeeper/main.m
struct KeychainSecrets: SecretStore {
    func read(_ key: String) -> String? {
        var value: String?
        ask { $0.read(key) { value = $0 == errSecSuccess ? $1 : nil } }
        return value
    }

    func write(_ key: String, _ value: String) -> Bool {
        var ok = false
        ask { $0.write(key, value: value) { ok = $0 == errSecSuccess } }
        return ok
    }

    func remove(_ key: String) { ask { $0.remove(key) { _ in } } }

    /// 等它回答后才返回。没有答应时不会调用 reply
    private func ask(_ body: (any SuzuPasswordKeeper) -> Void) {
        let c = NSXPCConnection(serviceName: "izumiii.suzu.password-keeper")
        c.remoteObjectInterface = NSXPCInterface(with: (any SuzuPasswordKeeper).self)
        c.resume()
        defer { c.invalidate() }
        if let keeper = c.synchronousRemoteObjectProxyWithErrorHandler({ _ in }) as? any SuzuPasswordKeeper { body(keeper) }
    }
}
