import CryptoKit
import Foundation

/// 官方作者验真：只信 App 内置公钥对外观包指纹的签名，绝不信任包内自称的作者或认证字段。
///
/// 外观包指纹（v1，三端与画廊脚本共用同一算法，不依赖任何一端的 JSON 编码）：
///   每行“包内路径 + 空格 + 该文件 SHA-256 十六进制”，文件为 appearance.json、它引用的 skins/ 图片，以及包里自带的 scenes/ 场景和模型，
///   按路径排序；第一行是 `suzu-theme-sig-v1`，各行以换行结尾，对整段 UTF-8 文本取 SHA-256。
/// 签名是官方 Ed25519 私钥对指纹十六进制串 UTF-8 字节的签名，放在包内 signature.txt（Base64），不计入指纹。
///
/// 导入时在内存里验一次，指纹、签名和本地文件哈希记进 meta.json；之后只复核本地文件是否被改过。
enum ThemeVerification {
    static let officialPublicKeyBase64: String? = "5IdJBExt2HtCR6Ua21qovgh4j5sNs4YjdrxnnbhMz30="
    static let officialAuthorName = "1zumiii"
    static let signatureFileName = "signature.txt"
    static let digestVersion = "suzu-theme-sig-v1"

    /// 签名规范定下之前收入画廊的官方外观（内置预设与首批画廊外观），按旧算法 contentDigest 得到的指纹。
    /// 冻结，只用来认出升级前已在本机的这几份；认出后改记文件哈希，以后不再依赖旧算法
    static let legacyOfficialDigests: Set<String> = [
        "4186547b1c6810c5e8d6c1d0393ee1f0fc41750ec2ab0e1daa170c51157bd93f",   // 星夜初雪
        "6fbea0cec03ac5f1fca915c78a3a7bdd20c599cc9608730308a4463e74084c46",   // 樱下小憩
        "6da1d1ed3932a363931cf014404db30bfe600d8ab64b10e851dc52961b05bc9e",   // Octopet（旧版星夜初雪）
        "a6750d343f0717ac4d4889887049f30faee7816cd7071de10825e5bda87d400f",   // 青岚夜班
        "a697db4e2e078fd1a5542f05a7dd1538a31f4de2c4e7e3b31314ee598dd6a711",   // 奶油画室
    ]

    static func sha256Hex(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    /// 外观包指纹：files 是包内路径到内容（appearance.json 与引用的图片）
    static func packageDigest(files: [String: Data]) -> String {
        var text = digestVersion + "\n"
        for path in files.keys.sorted() {
            text += path + " " + sha256Hex(files[path]!) + "\n"
        }
        return sha256Hex(Data(text.utf8))
    }

    /// 画廊文件夹里除 meta.json 外全部文件的哈希（相对路径到 SHA-256），用来复核本地文件没被改过
    static func folderHashes(_ dir: URL) -> [String: String]? {
        let fm = FileManager.default
        guard let walker = fm.enumerator(at: dir, includingPropertiesForKeys: [.isRegularFileKey],
                                         options: [.skipsHiddenFiles]) else { return nil }
        var out: [String: String] = [:]
        let base = dir.standardizedFileURL.path + "/"
        for case let url as URL in walker {
            guard (try? url.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true else { continue }
            let rel = String(url.standardizedFileURL.path.dropFirst(base.count))
            if rel == GalleryThemeMeta.fileName { continue }
            guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else { return nil }
            out[rel] = sha256Hex(data)
        }
        return out
    }

    /// 旧算法：对规范化后的外观设置与所有引用图片计算 SHA-256。依赖 Swift 的 JSON 编码，只用于认出
    /// legacyOfficialDigests 里的旧外观，以及在画廊里认出同一外观的重复副本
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
            fileDigests.append((role, sha256Hex(data)))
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
        guard var json = try? encoder.encode(normalized) else { return nil }
        // 场景和翻页箭头的设置是后来加的：没改过的外观去掉这些键，算出的指纹与以前相同，才能认出旧外观
        for unused in [#""sceneCustomColors":false,"sceneLight":1,"sceneShadow":1,"sceneSpeed":1,"sceneTheme":"","#,
                       #""pagerColorHex":"\#(normalized.labelColorHex)","pagerFontSize":14,"pagerFontWeight":500,"pagerSpacing":2,"#] {
            if let at = json.range(of: Data(unused.utf8)) { json.removeSubrange(at) }
        }
        hasher.update(data: Data("suzu-theme-v1\n".utf8))
        hasher.update(data: json)
        for (role, hex) in fileDigests.sorted(by: { $0.role < $1.role }) {
            hasher.update(data: Data("\n\(role):\(hex)".utf8))
        }
        return hasher.finalize().map { String(format: "%02x", $0) }.joined()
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

    /// 去掉控制字符与格式字符（含 U+202E 这类方向控制符），截取前 40 个字符
    static func sanitizedAuthor(_ raw: String) -> String {
        let kept = raw.unicodeScalars.filter { s in
            switch s.properties.generalCategory {
            case .control, .format: return false
            default: return true
            }
        }
        return String(String(String.UnicodeScalarView(kept)).trimmingCharacters(in: .whitespacesAndNewlines).prefix(40))
    }
}
