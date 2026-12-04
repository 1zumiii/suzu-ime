import CryptoKit
import Foundation

struct CatalogModel: Decodable, Identifiable, Sendable {
    let id: String
    let title: String
    let repo: String
    let revision: String
    let file: String
    let sha256: String
    let size: Int64
    let vocab_sha256: String
    let vocab_size: Int64

    var directoryName: String { "\(id)-\(revision)" }
    var sizeText: String {
        ByteCountFormatter.string(fromByteCount: size + vocab_size, countStyle: .file)
    }

    var isValid: Bool {
        id.range(of: #"^[A-Za-z0-9_-]+$"#, options: .regularExpression) != nil
            && repo.range(of: #"^IzumiThe3rd/[A-Za-z0-9_-]+$"#, options: .regularExpression) != nil
            && file.range(of: #"^[A-Za-z0-9_.-]+\.gguf$"#, options: .regularExpression) != nil
            && Self.isHex(revision, count: 40)
            && Self.isHex(sha256, count: 64) && Self.isHex(vocab_sha256, count: 64)
            && (1...10_000_000_000).contains(size) && (1...10_000_000).contains(vocab_size)
    }

    private static func isHex(_ value: String, count: Int) -> Bool {
        value.utf8.count == count && value.utf8.allSatisfy { (48...57).contains($0) || (97...102).contains($0) }
    }
}

struct ModelLibrary: Sendable {
    private struct Catalog: Decodable {
        let schema: Int
        let models: [CatalogModel]
    }

    struct Files {
        let weights: URL
        let vocab: URL

        init(directory: URL) {
            weights = directory.appendingPathComponent("suzu.gguf")
            vocab = directory.appendingPathComponent("suzu.vocab.txt")
        }

        var isPresent: Bool {
            (Self.fileSize(weights) ?? 0) > 0 && (Self.fileSize(vocab) ?? 0) > 0
        }

        static func fileSize(_ url: URL) -> Int64? {
            let attributes = try? FileManager.default.attributesOfItem(atPath: url.resolvingSymlinksInPath().path)
            guard attributes?[.type] as? FileAttributeType == .typeRegular else { return nil }
            return (attributes?[.size] as? NSNumber)?.int64Value
        }
    }

    enum Selection: Equatable {
        case legacy, disabled, managed(String)
    }

    enum Failure: LocalizedError {
        case catalog, grammarMetadata, response(Int), integrity, missing, inUse

        var errorDescription: String? {
            switch self {
            case .catalog: return String(localized: "无法读取可下载模型的列表。")
            case .grammarMetadata: return String(localized: "无法获取语法模型的大小和校验信息。请稍后重试。")
            case .response(let status): return String(localized: "模型服务器返回 HTTP \(status)。请稍后重试。")
            case .integrity: return String(localized: "文件校验失败。请重新下载。")
            case .missing: return String(localized: "模型文件或词表缺失。")
            case .inUse: return String(localized: "请先停用或切换当前模型，再删除文件。")
            }
        }
    }

    let userDataDir: URL
    let rimeDir: URL?

    init(userDataDir: URL, rimeDir: URL? = nil) {
        self.userDataDir = userDataDir
        self.rimeDir = rimeDir
    }

    private static let grammarFilename = "wanxiang-lts-zh-hans.gram"
    private static let grammarRelease = URL(string: "https://api.github.com/repos/amzxyz/rime-wanxiang-data/releases/tags/LTS")!
    private static let grammarDownload = URL(string: "https://github.com/amzxyz/rime-wanxiang-data/releases/download/LTS/\(grammarFilename)")!
    var root: URL { userDataDir.appendingPathComponent(".suzu-models", isDirectory: true) }
    private var selectionURL: URL { root.appendingPathComponent("selection") }
    var legacyFiles: Files { Files(directory: userDataDir) }
    private var grammarFile: URL { userDataDir.appendingPathComponent(Self.grammarFilename) }
    private var grammarPatch: URL { userDataDir.appendingPathComponent("suzu_grammar.yaml") }
    var grammarSize: Int64? { Files.fileSize(grammarFile) }
    private var squirrelGrammar: URL? {
        rimeDir?.appendingPathComponent(Self.grammarFilename)
    }
    var squirrelGrammarSize: Int64? {
        guard let squirrelGrammar, squirrelGrammar.standardizedFileURL != grammarFile.standardizedFileURL,
              let size = Files.fileSize(squirrelGrammar), size > 0 else { return nil }
        return size
    }
    var grammarLinkedToSquirrel: Bool {
        guard let squirrelGrammar, grammarSize != nil else { return false }
        return grammarFile.resolvingSymlinksInPath().standardizedFileURL
            == squirrelGrammar.resolvingSymlinksInPath().standardizedFileURL
    }

    /// 语法模型约 400 MB，下载前用于显示大小。
    static let grammarApproxSize: Int64 = 398_357_548

    var grammarEnabled: Bool {
        (grammarSize ?? 0) > 0 && !FileManager.default.fileExists(atPath: grammarPatch.path)
    }

    private struct GrammarRelease: Decodable {
        struct Asset: Decodable {
            let name: String
            let size: Int64
            let digest: String?
            let browser_download_url: URL
        }

        let assets: [Asset]
    }

    func prepareGrammar(progress: @escaping @Sendable (Double) -> Void) async throws {
        var request = URLRequest(url: Self.grammarRelease)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let (data, response) = try await URLSession.shared.data(for: request)
        try checkHTTP(response)
        let release = try JSONDecoder().decode(GrammarRelease.self, from: data)
        guard let asset = release.assets.first(where: {
            $0.name == Self.grammarFilename && $0.browser_download_url == Self.grammarDownload
        }), let digest = asset.digest, digest.hasPrefix("sha256:"),
            digest.utf8.count == 71,
            digest.dropFirst(7).utf8.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }),
            (1_048_576...10_000_000_000).contains(asset.size) else {
            throw Failure.grammarMetadata
        }

        let fm = FileManager.default
        let staging = root.appendingPathComponent(".download-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }
        let file = staging.appendingPathComponent(Self.grammarFilename)
        try await download(Self.grammarDownload, to: file, maxSize: asset.size) {
            progress(Double($0) / Double(asset.size))
        }
        try verify(file, size: asset.size, sha256: String(digest.dropFirst(7)))
        try Task.checkCancellation()
        try fm.moveItem(at: file, to: grammarFile)
    }

    func setGrammarEnabled(_ enabled: Bool) throws {
        guard (grammarSize ?? 0) > 0 else { throw Failure.missing }
        if enabled {
            if FileManager.default.fileExists(atPath: grammarPatch.path) {
                try FileManager.default.removeItem(at: grammarPatch)
            }
        } else {
            let patch = """
            patch:
              grammar/language: ""
              translator/contextual_suggestions: false
              model_badge_filter/badge: ""

            """
            try patch.write(to: grammarPatch, atomically: true, encoding: .utf8)
        }
    }

    func removeGrammar() throws {
        let fm = FileManager.default
        if fm.fileExists(atPath: grammarFile.path)
            || (try? fm.destinationOfSymbolicLink(atPath: grammarFile.path)) != nil {
            try fm.removeItem(at: grammarFile)
        }
    }

    /// 把鼠须管目录里的万象模型复制进 Suzu 目录。只复制，不链接，卸载鼠须管后照常可用。
    func importSquirrelGrammar() throws {
        guard let squirrelGrammar, squirrelGrammarSize != nil else { throw Failure.missing }
        let fm = FileManager.default
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        let staging = root.appendingPathComponent(".import-\(UUID().uuidString).gram")
        defer { try? fm.removeItem(at: staging) }
        try fm.copyItem(at: squirrelGrammar.resolvingSymlinksInPath(), to: staging)
        if (try? fm.destinationOfSymbolicLink(atPath: grammarFile.path)) != nil || fm.fileExists(atPath: grammarFile.path) {
            try fm.removeItem(at: grammarFile)
        }
        try fm.moveItem(at: staging, to: grammarFile)
    }

    func identifyLegacy(in catalog: [CatalogModel]) async -> CatalogModel? {
        let files = legacyFiles
        guard let weightsSize = Files.fileSize(files.weights), let vocabSize = Files.fileSize(files.vocab) else {
            return nil
        }
        return catalog.first { model in
            model.size == weightsSize && model.vocab_size == vocabSize && (try? verify(files, model: model)) != nil
        }
    }

    static func loadCatalog(from bundle: Bundle = .main) throws -> [CatalogModel] {
        guard let url = bundle.url(forResource: "models", withExtension: "json") else {
            throw Failure.catalog
        }
        let catalog = try JSONDecoder().decode(Catalog.self, from: Data(contentsOf: url))
        guard catalog.schema == 1, !catalog.models.isEmpty,
              catalog.models.allSatisfy(\.isValid),
              Set(catalog.models.map(\.id)).count == catalog.models.count else {
            throw Failure.catalog
        }
        return catalog.models
    }

    var selection: Selection {
        guard let data = try? String(contentsOf: selectionURL, encoding: .utf8) else { return .legacy }
        let key = data.trimmingCharacters(in: .newlines)
        if key == "legacy" { return .legacy }
        if Self.isModelDirectory(key) { return .managed(key) }
        return .disabled
    }

    var selectedFiles: Files? {
        switch selection {
        case .legacy: return legacyFiles
        case .disabled: return nil
        case .managed(let key): return Files(directory: directory(key))
        }
    }

    func hasCached(_ model: CatalogModel) -> Bool {
        let files = Files(directory: directory(model.directoryName))
        return Files.fileSize(files.weights) == model.size && Files.fileSize(files.vocab) == model.vocab_size
    }

    func select(_ selection: Selection) throws {
        let key: String
        switch selection {
        case .legacy:
            guard legacyFiles.isPresent else { throw Failure.missing }
            key = "legacy"
        case .disabled:
            key = "disabled"
        case .managed(let directoryName):
            guard Self.isModelDirectory(directoryName),
                  Files(directory: directory(directoryName)).isPresent else { throw Failure.missing }
            key = directoryName
        }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        // The engine reads one selection and resolves both files from that immutable directory.
        try (key + "\n").write(to: selectionURL, atomically: true, encoding: .utf8)
    }

    func remove(_ model: CatalogModel) throws {
        guard selection != .managed(model.directoryName) else { throw Failure.inUse }
        let url = directory(model.directoryName)
        if FileManager.default.fileExists(atPath: url.path) {
            try FileManager.default.removeItem(at: url)
        }
    }

    func containsFiles(for model: CatalogModel) -> Bool {
        FileManager.default.fileExists(atPath: directory(model.directoryName).path)
    }

    func prepare(
        _ model: CatalogModel,
        progress: @escaping @Sendable (Double) -> Void
    ) async throws {
        let destination = directory(model.directoryName)
        if hasCached(model) {
            try verify(Files(directory: destination), model: model)
            return
        }
        let fm = FileManager.default
        let staging = root.appendingPathComponent(".download-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }

        let files = Files(directory: staging)
        let total = Double(model.size + model.vocab_size)
        let base = URL(string: "https://huggingface.co")!
            .appendingPathComponent(model.repo).appendingPathComponent("resolve")
            .appendingPathComponent(model.revision).appendingPathComponent(model.file)
        try await download(base, to: files.weights, maxSize: model.size) {
            progress(Double($0) / total)
        }
        try await download(base.deletingLastPathComponent().appendingPathComponent(model.file + ".vocab.txt"),
                           to: files.vocab, maxSize: model.vocab_size) {
            progress(Double(model.size + $0) / total)
        }
        try verify(files, model: model)
        try Task.checkCancellation()
        try fm.moveItem(at: staging, to: destination)
    }

    private func directory(_ key: String) -> URL {
        root.appendingPathComponent(key, isDirectory: true)
    }

    private static func isModelDirectory(_ key: String) -> Bool {
        key.range(of: #"^[A-Za-z0-9_-]+-[0-9a-f]{40}$"#, options: .regularExpression) != nil
    }

    private func download(
        _ url: URL,
        to destination: URL,
        maxSize: Int64,
        progress: @escaping @Sendable (Int64) -> Void
    ) async throws {
        let delegate = ModelDownloadProgress(maxSize: maxSize, report: progress)
        let (file, response) = try await URLSession.shared.download(from: url, delegate: delegate)
        defer { try? FileManager.default.removeItem(at: file) }
        try checkHTTP(response)
        try Task.checkCancellation()
        guard Files.fileSize(file) == maxSize else { throw Failure.integrity }
        try FileManager.default.copyItem(at: file, to: destination)
    }

    private func checkHTTP(_ response: URLResponse) throws {
        guard let http = response as? HTTPURLResponse, http.statusCode == 200 else {
            throw Failure.response((response as? HTTPURLResponse)?.statusCode ?? 0)
        }
    }

    private func verify(_ files: Files, model: CatalogModel) throws {
        try verify(files.weights, size: model.size, sha256: model.sha256)
        try verify(files.vocab, size: model.vocab_size, sha256: model.vocab_sha256)
    }

    private func verify(_ url: URL, size: Int64, sha256: String) throws {
        guard Files.fileSize(url) == size else { throw Failure.integrity }
        let file = try FileHandle(forReadingFrom: url)
        defer { try? file.close() }
        var sha = SHA256()
        while let chunk = try file.read(upToCount: 1_048_576), !chunk.isEmpty {
            try Task.checkCancellation()
            sha.update(data: chunk)
        }
        guard sha.finalize().map({ String(format: "%02x", $0) }).joined() == sha256 else {
            throw Failure.integrity
        }
    }
}

private final class ModelDownloadProgress: NSObject, URLSessionDownloadDelegate {
    let maxSize: Int64
    let report: @Sendable (Int64) -> Void

    init(maxSize: Int64, report: @escaping @Sendable (Int64) -> Void) {
        self.maxSize = maxSize
        self.report = report
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {}

    func urlSession(
        _ session: URLSession, downloadTask: URLSessionDownloadTask, didWriteData bytesWritten: Int64,
        totalBytesWritten: Int64, totalBytesExpectedToWrite: Int64
    ) {
        if totalBytesWritten > maxSize {
            downloadTask.cancel()
        } else {
            report(totalBytesWritten)
        }
    }
}
