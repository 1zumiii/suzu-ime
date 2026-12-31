import CryptoKit
import Foundation

struct PleromaModel: Decodable, Identifiable, Hashable, Sendable {
    let id: String
    let title: String
    let picker_title: String?
    let note: String
    let role: String
    let available: Bool
    let owned: Bool
    let file: String
    let vocab: String
    let repo: String
    let revision: String
    let sha256: String
    let size: Int64
    let vocab_remote: String
    let vocab_sha256: String
    let vocab_size: Int64

    var isGeneralist: Bool { role != "expert" }
    /// 下拉菜单里的名字：短名加说明，如“PG200（6 层通用模型）”
    var pickerTitle: String {
        if let picker_title, picker_title != title { return picker_title }
        let short = shortTitle
        guard short != title, !note.isEmpty else { return picker_title ?? title }
        return "\(short)（\(note)）"
    }

    /// 下拉菜单右侧的灰色说明：picker 标题括号里的文字，没有就用名录说明的括号前部分
    var pickerNote: String {
        let base = pickerTitle
        if let open = base.firstIndex(where: { $0 == "（" || $0 == "(" }),
           let close = base.lastIndex(where: { $0 == "）" || $0 == ")" }), open < close {
            return String(base[base.index(after: open)..<close]).trimmingCharacters(in: .whitespaces)
        }
        let cut = note.firstIndex { $0 == "（" || $0 == "(" } ?? note.endIndex
        return note[..<cut].trimmingCharacters(in: .whitespaces)
    }

    /// 卡片上的名字：去掉“Suzu-Pleroma-”“Suzu-UER6-”这类前缀和括号说明
    var shortTitle: String {
        for prefix in ["Suzu-Pleroma-"] where title.hasPrefix(prefix) && title.count > prefix.count {
            return String(title.dropFirst(prefix.count))
        }
        if title.hasPrefix("Suzu-UER"), let dash = title.lastIndex(of: "-"), title.index(after: dash) < title.endIndex {
            return String(title[title.index(after: dash)...])
        }
        let base = picker_title ?? title
        let cut = base.firstIndex { $0 == "（" || $0 == "(" } ?? base.endIndex
        return base[..<cut].trimmingCharacters(in: .whitespaces)
    }

    func matches(_ catalogModel: CatalogModel) -> Bool {
        sha256 == catalogModel.sha256 && vocab_sha256 == catalogModel.vocab_sha256
    }

    /// 精排模型自带所需的一切，没有词表文件
    private var hasVocab: Bool { !vocab.isEmpty }

    var canDownload: Bool {
        let filename = #"^[A-Za-z0-9_-][A-Za-z0-9_.-]*$"#
        return (hasVocab ? [id, file, vocab, vocab_remote] : [id, file]).allSatisfy { $0.range(of: filename, options: .regularExpression) != nil }
            && repo.range(of: #"^IzumiThe3rd/[A-Za-z0-9_-]+$"#, options: .regularExpression) != nil
            && CatalogModel.isHex(revision, count: 40)
            && (hasVocab ? [sha256, vocab_sha256] : [sha256]).allSatisfy { CatalogModel.isHex($0, count: 64) }
            && (1...10_000_000_000).contains(size) && (!hasVocab || (1...10_000_000).contains(vocab_size))
    }
}

struct PleromaDownloads: Sendable {
    let directory: URL
    var timeout: TimeInterval = 30
    private var stagingRoot: URL { directory.appendingPathComponent(".downloads", isDirectory: true) }

    private static var hosts: [URL] {
        #if DEBUG
        if let value = ProcessInfo.processInfo.environment["SUZU_DEV_MODEL_HOST"],
           let url = URL(string: value), url.host == "127.0.0.1", url.scheme == "http" {
            return [url]
        }
        #endif
        return [URL(string: "https://huggingface.co")!, URL(string: "https://hf-mirror.com")!]
    }

    func cleanup() {
        let fm = FileManager.default
        let cutoff = Date().addingTimeInterval(-3 * 24 * 60 * 60)
        let children = (try? fm.contentsOfDirectory(at: stagingRoot, includingPropertiesForKeys: [.contentModificationDateKey])) ?? []
        for child in children {
            let modified = try? child.resourceValues(forKeys: [.contentModificationDateKey]).contentModificationDate
            if let modified, modified < cutoff { try? fm.removeItem(at: child) }
        }
    }

    func hasPartial(_ model: PleromaModel) -> Bool {
        let stage = staging(for: model)
        return ["weights", "vocabulary"].contains {
            (ModelLibrary.Files.fileSize(stage.appendingPathComponent($0)) ?? 0) > 0
        }
    }

    func install(_ models: [PleromaModel], progress: @escaping @Sendable (Double) -> Void) async throws {
        let total = Double(models.reduce(0) { $0 + $1.size + $1.vocab_size })
        var completed = 0.0
        for model in models {
            try Task.checkCancellation()
            let done = completed
            let size = Double(model.size + model.vocab_size)
            try await install(model) { fraction in
                progress((done + fraction * size) / total)
            }
            completed += size
        }
    }

    func install(_ model: PleromaModel, progress: @escaping @Sendable (Double) -> Void) async throws {
        guard model.canDownload else { throw ModelLibrary.Failure.catalog }
        let fm = FileManager.default
        let stage = staging(for: model)
        try fm.createDirectory(at: stage, withIntermediateDirectories: true)
        try fm.setAttributes([.modificationDate: Date()], ofItemAtPath: stage.path)
        defer { try? fm.setAttributes([.modificationDate: Date()], ofItemAtPath: stage.path) }
        let weights = stage.appendingPathComponent("weights")
        let vocabulary = stage.appendingPathComponent("vocabulary")
        let installedVocab = directory.appendingPathComponent(model.vocab)
        // 已在的共享词表校验通过才复用；损坏时（核心此时显示为需下载）重新下载一份，装好后整体替换
        let shared = model.vocab.isEmpty || Self.intact(installedVocab, size: model.vocab_size, sha256: model.vocab_sha256)
        let total = Double(model.size + model.vocab_size)
        do {
            try await fetch(model, remote: model.file, sha256: model.sha256, to: weights, size: model.size) { progress(Double($0) / total) }
            if !shared {
                try await fetch(model, remote: model.vocab_remote, sha256: model.vocab_sha256, to: vocabulary, size: model.vocab_size) {
                    progress(Double(model.size + $0) / total)
                }
            }
            try ModelLibrary.verify(weights, size: model.size, sha256: model.sha256)
            if !shared {
                try ModelLibrary.verify(vocabulary, size: model.vocab_size, sha256: model.vocab_sha256)
            }
            try Task.checkCancellation()
            if !shared {
                // Another model can install the shared vocabulary while this one is downloading.
                do {
                    try fm.moveItem(at: vocabulary, to: installedVocab)
                } catch where fm.fileExists(atPath: installedVocab.path) {
                    // 已有的一份校验不通过（损坏）时，换上这份校验过的
                    if !Self.intact(installedVocab, size: model.vocab_size, sha256: model.vocab_sha256) {
                        _ = try fm.replaceItemAt(installedVocab, withItemAt: vocabulary)
                    }
                }
            }
            // The model becomes visible only after both assets have passed verification.
            // 同名旧文件（例如大小不符的残留）整体替换；替换失败时旧文件原样保留
            let installedWeights = directory.appendingPathComponent(model.file)
            if fm.fileExists(atPath: installedWeights.path) {
                _ = try fm.replaceItemAt(installedWeights, withItemAt: weights)
            } else {
                try fm.moveItem(at: weights, to: installedWeights)
            }
            try? fm.removeItem(at: stage)
        } catch ModelLibrary.Failure.integrity {
            try? fm.removeItem(at: stage)
            throw ModelLibrary.Failure.integrity
        }
    }

    private static func intact(_ file: URL, size: Int64, sha256: String) -> Bool {
        guard FileManager.default.fileExists(atPath: file.path) else { return false }
        return (try? ModelLibrary.verify(file, size: size, sha256: sha256)) != nil
    }

    private func staging(for model: PleromaModel) -> URL {
        let identity = [model.repo, model.revision, model.file].joined(separator: "/")
        let hash = SHA256.hash(data: Data(identity.utf8)).map { String(format: "%02x", $0) }.joined()
        return stagingRoot.appendingPathComponent("\(model.id)-\(hash)", isDirectory: true)
    }

    private func fetch(_ model: PleromaModel, remote: String, sha256: String, to target: URL, size: Int64,
                       progress: @escaping @Sendable (Int64) -> Void) async throws {
        let complete = target.appendingPathExtension("complete")
        if FileManager.default.fileExists(atPath: complete.path), ModelLibrary.Files.fileSize(target) == size {
            progress(size)
            return
        }
        try? FileManager.default.removeItem(at: complete)
        let urls: [URL]
        if Self.hosts.first?.host == "huggingface.co" {
            urls = NetworkRoutes.shared.orderedModelURLs(
                repo: model.repo, revision: model.revision, remotePath: remote, sha256: sha256
            )
        } else {
            urls = Self.hosts.map { $0.appendingPathComponent("\(model.repo)/resolve/\(model.revision)/\(remote)") }
        }
        var lastError: Error = ModelLibrary.Failure.catalog
        for url in urls {
            try Task.checkCancellation()
            do {
                let configuration = URLSessionConfiguration.ephemeral
                configuration.timeoutIntervalForRequest = timeout
                let transfer = RangeDownloader(url: url, size: size, resumes: true, configuration: configuration, report: progress)
                let segmented = try await transfer.run(to: target)
                if !segmented {
                    try await ModelLibrary.downloadUnsegmented(url, to: target, maxSize: size, progress: progress)
                }
                try Data().write(to: complete, options: .atomic)
                return
            } catch {
                try Task.checkCancellation()
                lastError = error
            }
        }
        throw lastError
    }
}
