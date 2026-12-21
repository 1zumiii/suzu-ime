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

    static func isHex(_ value: String, count: Int) -> Bool {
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
        case catalog, grammarMetadata, grammarFile, response(Int), integrity, missing, inUse

        var errorDescription: String? {
            switch self {
            case .catalog: return String(localized: "无法读取可下载模型的列表。")
            case .grammarMetadata: return String(localized: "无法获取语法模型的大小和校验信息。请稍后重试。")
            case .grammarFile: return String(localized: "请选择万象语法模型文件（.gram）。")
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
    /// 模型的下载源：HuggingFace 和 hf-mirror，按测速结果排序。
    private static let modelHosts = [URL(string: "https://huggingface.co")!, URL(string: "https://hf-mirror.com")!]
    private static let grammarRelease = URL(string: "https://api.github.com/repos/amzxyz/rime-wanxiang-data/releases/tags/LTS")!
    private static let grammarDownload = URL(string: "https://github.com/amzxyz/rime-wanxiang-data/releases/download/LTS/\(grammarFilename)")!
    var root: URL { userDataDir.appendingPathComponent(".suzu-models", isDirectory: true) }
    private var selectionURL: URL { root.appendingPathComponent("selection") }
    var legacyFiles: Files { Files(directory: userDataDir) }
    private var grammarFile: URL { userDataDir.appendingPathComponent(Self.grammarFilename) }
    private var grammarPatch: URL { userDataDir.appendingPathComponent("suzu_grammar.yaml") }
    var grammarSize: Int64? { Files.fileSize(grammarFile) }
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

    /// 镜像上的 catalog/grammar.json（Sync Catalog Mirror 工作流按 GitHub 发布信息写的）
    private struct MirroredGrammar: Decodable {
        let name: String
        let size: Int64
        let sha256: String
    }

    private static func isSHA256(_ s: Substring) -> Bool {
        s.utf8.count == 64 && s.utf8.allSatisfy { (48...57).contains($0) || (97...102).contains($0) }
    }

    /// 语法模型的大小和哈希：先问 GitHub，连不上时读 Suzu 镜像记下的
    private struct GrammarMeta: Sendable {
        let size: Int64
        let sha256: String
    }

    /// 语法模型的大小和哈希。按应用级资源线路在 GitHub 与 Suzu 镜像间延迟竞速
    private func grammarMetadata() async throws -> (size: Int64, sha256: String) {
        let meta = try await ReleaseMirror.hedgedResource(
            github: { try await Self.githubGrammar() },
            mirror: {
                try await ReleaseMirror.firstSuccess(ReleaseMirror.alternates(ReleaseMirror.catalogURL("grammar.json"))) { url in
                    try await Self.mirroredGrammar(url)
                }
            }
        )
        return (meta.size, meta.sha256)
    }

    private nonisolated static func githubGrammar() async throws -> GrammarMeta {
        var request = URLRequest(url: grammarRelease)
        request.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        let (data, response) = try await URLSession.shared.data(for: request)
        try checkHTTP(response)
        let release = try JSONDecoder().decode(GrammarRelease.self, from: data)
        guard let asset = release.assets.first(where: {
            $0.name == grammarFilename && $0.browser_download_url == grammarDownload
        }), let digest = asset.digest, digest.hasPrefix("sha256:"), isSHA256(digest.dropFirst(7)),
            (1_048_576...10_000_000_000).contains(asset.size) else {
            throw Failure.grammarMetadata
        }
        return GrammarMeta(size: asset.size, sha256: String(digest.dropFirst(7)))
    }

    private nonisolated static func mirroredGrammar(_ url: URL) async throws -> GrammarMeta {
        let m = try JSONDecoder().decode(MirroredGrammar.self, from: try await ReleaseMirror.fetchSmall(url))
        guard m.name == grammarFilename, isSHA256(Substring(m.sha256)), (1_048_576...10_000_000_000).contains(m.size) else {
            throw Failure.grammarMetadata
        }
        return GrammarMeta(size: m.size, sha256: m.sha256)
    }

    func prepareGrammar(progress: @escaping @Sendable (Double) -> Void) async throws {
        let asset = try await grammarMetadata()

        let fm = FileManager.default
        let staging = root.appendingPathComponent(".download-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }
        let file = staging.appendingPathComponent(Self.grammarFilename)
        // 按应用级资源线路依次尝试下载
        let sources = NetworkRoutes.shared.orderedResourceURLs(
            github: Self.grammarDownload,
            mirror: ReleaseMirror.blobURL(sha256: asset.sha256)
        )
        for (i, url) in sources.enumerated() {
            do {
                try await download(url, to: file, maxSize: asset.size) {
                    progress(Double($0) / Double(asset.size))
                }
                break
            } catch {
                try Task.checkCancellation()
                guard i + 1 < sources.count else { throw error }
                try? fm.removeItem(at: file)
            }
        }
        try Self.verify(file, size: asset.size, sha256: asset.sha256)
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

    /// 把用户选的万象语法模型复制进 Suzu 目录。只复制，不链接，原文件删掉后照常可用。
    func importGrammar(from source: URL) throws {
        let resolved = source.resolvingSymlinksInPath()
        guard resolved.pathExtension.lowercased() == "gram",
              let size = Files.fileSize(resolved), (1_048_576...10_000_000_000).contains(size) else {
            throw Failure.grammarFile
        }
        let fm = FileManager.default
        try fm.createDirectory(at: root, withIntermediateDirectories: true)
        let staging = root.appendingPathComponent(".import-\(UUID().uuidString).gram")
        defer { try? fm.removeItem(at: staging) }
        try fm.copyItem(at: resolved, to: staging)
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

    /// Mac 的算力足够跑 12 层的 PG100，设置和安装包都推荐它（Android 只在支持 i8mm 的设备上推荐 PG100）。
    static func recommended(in catalog: [CatalogModel]) -> CatalogModel? {
        catalog.first { $0.id == "PG100" } ?? catalog.first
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
        let files = Files(directory: url)
        guard ![files.weights, files.vocab].contains(where: {
            suzu_pleroma_references(userDataDir.path, $0.path) != 0
        }) else { throw Failure.inUse }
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
        // 按应用级模型下载线路排序（手动选择或启动探测结果）；自动模式下对前两位做 1 MB 测速排序，手动线路不测速。
        var sources = NetworkRoutes.shared.orderedModelPairs(
            repo: model.repo, revision: model.revision,
            weightsFile: model.file, vocabFile: model.file + ".vocab.txt",
            weightsSHA256: model.sha256, vocabSHA256: model.vocab_sha256
        )
        if NetworkRoutes.shared.snapshot.config.modelRoute == .auto, sources.count >= 2 {
            let top = Array(sources.prefix(2))
            let fastWeights = await RangeDownloader.orderBySpeed(top.map(\.weights))
            var reordered: [(weights: URL, vocab: URL)] = []
            for url in fastWeights {
                if let pair = top.first(where: { $0.weights == url }) {
                    reordered.append(pair)
                }
            }
            for pair in top where !reordered.contains(where: { $0.weights == pair.weights }) {
                reordered.append(pair)
            }
            reordered.append(contentsOf: sources.dropFirst(2))
            sources = reordered
        }
        var lastError: Error?
        var downloaded = false
        for source in sources {
            do {
                try await download(source.weights, to: files.weights, maxSize: model.size) {
                    progress(Double($0) / total)
                }
                try await download(source.vocab, to: files.vocab, maxSize: model.vocab_size) {
                    progress(Double(model.size + $0) / total)
                }
                try verify(files, model: model)
                downloaded = true
                break
            } catch {
                try Task.checkCancellation()
                lastError = error
                try? fm.removeItem(at: files.weights)
                try? fm.removeItem(at: files.vocab)
            }
        }
        guard downloaded else { throw lastError ?? Failure.missing }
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
        if RangeDownloader.shouldSegment(size: maxSize) {
            let segmented = RangeDownloader(url: url, size: maxSize, report: progress)
            if try await segmented.run(to: destination) {
                guard Files.fileSize(destination) == maxSize else { throw Failure.integrity }
                return
            }
        }
        try await Self.downloadUnsegmented(url, to: destination, maxSize: maxSize, progress: progress)
    }

    static func downloadUnsegmented(
        _ url: URL, to destination: URL, maxSize: Int64, progress: @escaping @Sendable (Int64) -> Void
    ) async throws {
        // 小文件和不支持分段的服务器走单连接。
        // async 的 download(from:) 不发 didWriteData，进度和大小上限都收不到，所以用 downloadTask 加会话代理。
        let transfer = ModelDownload(destination: destination, maxSize: maxSize, report: progress)
        let session = URLSession(configuration: .default, delegate: transfer, delegateQueue: nil)
        defer { session.finishTasksAndInvalidate() }
        let response = try await transfer.run(session.downloadTask(with: url))
        try checkHTTP(response)
        try Task.checkCancellation()
        guard Files.fileSize(destination) == maxSize else { throw Failure.integrity }
    }

    private static func checkHTTP(_ response: URLResponse) throws {
        guard let http = response as? HTTPURLResponse, http.statusCode == 200 else {
            throw Failure.response((response as? HTTPURLResponse)?.statusCode ?? 0)
        }
    }

    private func verify(_ files: Files, model: CatalogModel) throws {
        try Self.verify(files.weights, size: model.size, sha256: model.sha256)
        try Self.verify(files.vocab, size: model.vocab_size, sha256: model.vocab_sha256)
    }

    static func verify(_ url: URL, size: Int64, sha256: String) throws {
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

private final class ModelDownload: NSObject, URLSessionDownloadDelegate, @unchecked Sendable {
    let destination: URL
    let maxSize: Int64
    let report: @Sendable (Int64) -> Void
    private let lock = NSLock()
    private var continuation: CheckedContinuation<URLResponse, Error>?
    private var moveError: Error?
    private var oversized = false

    init(destination: URL, maxSize: Int64, report: @escaping @Sendable (Int64) -> Void) {
        self.destination = destination
        self.maxSize = maxSize
        self.report = report
    }

    func run(_ task: URLSessionDownloadTask) async throws -> URLResponse {
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { continuation in
                lock.withLock { self.continuation = continuation }
                task.resume()
            }
        } onCancel: {
            task.cancel()
        }
    }

    func urlSession(_ session: URLSession, downloadTask: URLSessionDownloadTask, didFinishDownloadingTo location: URL) {
        // 临时文件在这个回调返回后就会被删掉，必须在这里移走。
        do {
            try FileManager.default.moveItem(at: location, to: destination)
        } catch {
            lock.withLock { moveError = error }
        }
    }

    func urlSession(
        _ session: URLSession, downloadTask: URLSessionDownloadTask, didWriteData bytesWritten: Int64,
        totalBytesWritten: Int64, totalBytesExpectedToWrite: Int64
    ) {
        if totalBytesWritten > maxSize {
            lock.withLock { oversized = true }
            downloadTask.cancel()
        } else {
            report(totalBytesWritten)
        }
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        let (continuation, moveError, oversized) = lock.withLock {
            defer { self.continuation = nil }
            return (self.continuation, self.moveError, self.oversized)
        }
        if oversized {
            continuation?.resume(throwing: ModelLibrary.Failure.integrity)
        } else if let error = error ?? moveError {
            continuation?.resume(throwing: error)
        } else if let response = task.response {
            continuation?.resume(returning: response)
        } else {
            continuation?.resume(throwing: URLError(.badServerResponse))
        }
    }
}
