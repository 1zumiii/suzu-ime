import Foundation

/// 语音输入的开关、快捷键和模型。模型在打开时下载，纠错用的 PG200 与打字共用
@MainActor
final class VoiceStore: ObservableObject {
    enum State: Equatable {
        case missing, ready
        case downloading(Double)
        case failed(String)
    }

    @Published private(set) var state = State.missing
    @Published private(set) var enabled = false
    @Published private(set) var key = VoiceKey.standard
    private let userDataDir: URL
    private var task: Task<Void, Never>?

    init(userDataDir: URL) { self.userDataDir = userDataDir }

    /// 这个安装包里带了语音进程
    static let available = VoiceFiles.helper(in: Bundle.main.bundleURL.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()) != nil

    func refresh() {
        let prefs = MacInputPrefs.load(from: userDataDir)
        enabled = prefs.voiceInput
        key = prefs.voiceKey
        if task == nil { state = VoiceFiles.isReady(in: userDataDir) ? .ready : .missing }
    }

    func setEnabled(_ on: Bool) {
        enabled = on
        MacInputPrefs.update(in: userDataDir) { $0.voiceInput = on }
        if on { download() } else { task?.cancel() }
    }

    func setKey(_ next: VoiceKey) {
        key = next
        MacInputPrefs.update(in: userDataDir) { $0.voiceKey = next }
    }

    func download() {
        guard task == nil, !VoiceFiles.isReady(in: userDataDir) else { return refresh() }
        state = .downloading(0)
        let user = userDataDir
        task = Task { [weak self] in
            var failure: String?
            do {
                try await Self.install(in: user) { done in
                    Task { @MainActor in
                        if let self, case .downloading(let now) = self.state { self.state = .downloading(max(now, done)) }
                    }
                }
            } catch {
                if !Task.isCancelled { failure = error.localizedDescription }
            }
            guard let self else { return }
            self.task = nil
            self.refresh()
            if let failure { self.state = .failed(failure) }
        }
    }

    var hasFiles: Bool { FileManager.default.fileExists(atPath: VoiceFiles.directory(in: userDataDir).path) }

    /// 只删语音自己的文件，PG200 留着
    func removeFiles() {
        guard task == nil, !enabled else { return }
        try? FileManager.default.removeItem(at: VoiceFiles.directory(in: userDataDir))
        refresh()
    }

    var downloadSize: String {
        var bytes = VoiceFiles.missing(in: userDataDir).reduce(0) { $0 + $1.packedSize }
        if VoiceFiles.languageModel(in: userDataDir) == nil, let model = Self.languageModel { bytes += model.size + model.vocab_size }
        return ByteCountFormatter.string(fromByteCount: bytes, countStyle: .file)
    }

    private nonisolated static var languageModel: CatalogModel? { try? ModelLibrary.loadCatalog().first { $0.id == "PG200" } }

    private nonisolated static func install(in user: URL, progress: @escaping @Sendable (Double) -> Void) async throws {
        let parts = VoiceFiles.missing(in: user)
        let model = VoiceFiles.languageModel(in: user) == nil ? languageModel : nil
        let modelSize = model.map { Double($0.size + $0.vocab_size) } ?? 0
        let total = max(parts.reduce(0) { $0 + Double($1.packedSize) } + modelSize, 1)
        var finished = 0.0
        try FileManager.default.createDirectory(at: VoiceFiles.directory(in: user), withIntermediateDirectories: true)
        for part in parts {
            let before = finished
            try await fetch(part, in: user) { progress((before + Double($0)) / total) }
            finished += Double(part.packedSize)
        }
        if let model {
            let before = finished
            try await ModelLibrary(userDataDir: user).prepare(model) { progress((before + $0 * modelSize) / total) }
        }
    }

    private nonisolated static func fetch(_ part: VoiceFiles.Part, in user: URL, progress: @escaping @Sendable (Int64) -> Void) async throws {
        let target = VoiceFiles.file(part, in: user)
        let packed = target.appendingPathExtension("gz")
        defer { try? FileManager.default.removeItem(at: packed) }
        var last: Error = ModelLibrary.Failure.missing
        let urls = NetworkRoutes.shared.orderedModelURLs(repo: VoiceFiles.repo, revision: VoiceFiles.revision,
                                                         remotePath: part.remote, sha256: part.sha256)
        for url in urls {
            do {
                try? FileManager.default.removeItem(at: packed)
                var segmented = false
                if RangeDownloader.shouldSegment(size: part.packedSize) {
                    segmented = try await RangeDownloader(url: url, size: part.packedSize, report: progress).run(to: packed)
                }
                if !segmented {
                    try await ModelLibrary.downloadUnsegmented(url, to: packed, maxSize: part.packedSize, progress: progress)
                }
                try ModelLibrary.verify(packed, size: part.packedSize, sha256: part.sha256)
                let data = try unpack(Data(contentsOf: packed, options: .mappedIfSafe))
                guard data.count == part.size else { throw ModelLibrary.Failure.integrity }
                try data.write(to: target, options: .atomic)
                return
            } catch {
                try Task.checkCancellation()
                last = error
            }
        }
        throw last
    }

    /// 解开 gzip。系统只认里面的 deflate 数据，前后的文件头和校验自己去掉
    nonisolated static func unpack(_ data: Data) throws -> Data {
        let bytes = [UInt8](data.prefix(1024))
        guard bytes.count > 18, bytes[0] == 0x1f, bytes[1] == 0x8b, bytes[2] == 8 else { throw ModelLibrary.Failure.integrity }
        var at = 10
        if bytes[3] & 4 != 0 { at += 2 + Int(bytes[at]) + Int(bytes[at + 1]) << 8 }
        for flag: UInt8 in [8, 16] where bytes[3] & flag != 0 {   // 原文件名、注释
            guard at < bytes.count, let end = bytes[at...].firstIndex(of: 0) else { throw ModelLibrary.Failure.integrity }
            at = end + 1
        }
        if bytes[3] & 2 != 0 { at += 2 }
        guard at + 8 < data.count else { throw ModelLibrary.Failure.integrity }
        let body = data.subdata(in: data.startIndex + at..<data.endIndex - 8)
        return try (body as NSData).decompressed(using: .zlib) as Data
    }
}
