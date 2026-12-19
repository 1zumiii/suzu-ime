import CryptoKit
import Foundation

/// 官方作者验真：只信内容指纹（内置官方包）或 Ed25519 公钥签名，绝不信任包内自称的 author/verified 字符串。
enum ThemeVerification {
    /// 未来填入官方 Ed25519 公钥（Raw 32 bytes Base64），即可对外部 ZIP 包离线验签。
    static let officialPublicKeyBase64: String? = "5IdJBExt2HtCR6Ua21qovgh4j5sNs4YjdrxnnbhMz30="
    static let officialAuthorName = "1zumiii"

    /// 对规范化后的外观设置（去除本机文件名与随机 ID）与所有引用图片计算确定性 SHA-256。
    static func contentDigest(settings: AppearanceSettings, in dir: URL) -> String? {
        var hasher = SHA256()
        var normalized = settings.clamped()
        normalized.otherBasicStyle = nil

        var fileDigests: [(role: String, hex: String)] = []
        func hashFile(_ name: String, role: String) -> String {
            guard !name.isEmpty,
                  let url = SkinImages.url(name, in: dir),
                  let data = try? Data(contentsOf: url, options: .mappedIfSafe) else {
                return ""
            }
            let d = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
            fileDigests.append((role, d))
            return role
        }

        normalized.backgroundImage = hashFile(normalized.backgroundImage, role: "01-background")
        normalized.backgroundSource = hashFile(normalized.backgroundSource, role: "01-background-original")
        normalized.widgetImage = hashFile(normalized.widgetImage, role: "02-widget")
        normalized.widgetSource = hashFile(normalized.widgetSource, role: "02-widget-original")
        normalized.frameImage = hashFile(normalized.frameImage, role: "03-frame")
        normalized.frameSource = hashFile(normalized.frameSource, role: "03-frame-original")
        for key in normalized.framePieces.keys.sorted() {
            if let n = normalized.framePieces[key] {
                normalized.framePieces[key] = hashFile(n, role: "03-\(key)")
            }
        }
        for key in normalized.framePieceSources.keys.sorted() {
            if let n = normalized.framePieceSources[key] {
                normalized.framePieceSources[key] = hashFile(n, role: "03-\(key)-original")
            }
        }

        let encoder = JSONEncoder()
        encoder.outputFormatting = [.sortedKeys]
        guard let json = try? encoder.encode(normalized) else { return nil }
        hasher.update(data: Data("suzu-theme-v1\n".utf8))
        hasher.update(data: json)
        for (role, hex) in fileDigests.sorted(by: { $0.role < $1.role }) {
            hasher.update(data: Data("\n\(role):\(hex)".utf8))
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
    }

    static func computeOfficialBundleDigests() -> Set<String> {
        var set: Set<String> = []
        let fm = FileManager.default
        for preset in ThemePreset.all {
            guard let url = preset.url else { continue }
            let temp = fm.temporaryDirectory.appendingPathComponent("suzu-verify-\(UUID().uuidString)", isDirectory: true)
            defer { try? fm.removeItem(at: temp) }
            guard let contents = try? ThemeArchive.read(url) else { continue }
            do {
                try contents.install(in: temp, settings: contents.settings)
                if let digest = contentDigest(settings: contents.settings, in: temp) {
                    set.insert(digest)
                }
            } catch {
                continue
            }
        }
        return set
    }

    static func verifySignature(_ signatureBase64: String, digestHex: String) -> Bool {
        guard let pubB64 = officialPublicKeyBase64,
              let pubData = Data(base64Encoded: pubB64),
              let sigData = Data(base64Encoded: signatureBase64),
              let pubKey = try? Curve25519.Signing.PublicKey(rawRepresentation: pubData) else {
            return false
        }
        return pubKey.isValidSignature(sigData, for: Data(digestHex.utf8))
    }
}
