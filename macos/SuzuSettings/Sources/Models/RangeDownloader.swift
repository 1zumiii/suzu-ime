import Foundation

/// 按 HTTP Range 分段下载，最多同时下载 8 段。各段写入同一文件的不同位置。
/// 每段断线后最多从断点重试 3 次。启用续传时将断点保存到磁盘。
/// 服务器不按 Range 返回 206 时由调用方改走单连接。
final class RangeDownloader: NSObject, URLSessionDataDelegate, @unchecked Sendable {
    static let maxSegments = 8
    static let minSegmentBytes: Int64 = 4 * 1024 * 1024
    static let maxRetries = 3

    enum Failure: Error {
        case rangeNotSupported
        case response(Int)
        case interrupted
        case incomplete
    }

    private final class Segment {
        let end: Int64
        var position: Int64
        var error: Error?
        var continuation: CheckedContinuation<Void, Error>?

        init(position: Int64, end: Int64) {
            self.position = position
            self.end = end
        }
    }

    private let url: URL
    private let size: Int64
    private let resumes: Bool
    private let requestTimeout: TimeInterval
    private let report: @Sendable (Int64) -> Void
    private let lock = NSLock()
    private var segments: [Int: Segment] = [:]
    private var received: Int64 = 0
    private var descriptor: Int32 = -1
    private var session: URLSession!

    /// 测试时传入带假 URLProtocol 的配置。
    init(url: URL, size: Int64, resumes: Bool = false, configuration: URLSessionConfiguration = .default,
         report: @escaping @Sendable (Int64) -> Void) {
        self.url = url
        self.size = size
        self.resumes = resumes
        requestTimeout = configuration.timeoutIntervalForRequest
        self.report = report
        super.init()
        session = URLSession(configuration: configuration, delegate: self, delegateQueue: nil)
    }

    static func shouldSegment(size: Int64) -> Bool {
        size >= minSegmentBytes * 2
    }

    /// 下载到 destination。返回 false 表示服务器不支持分段，destination 已删除，由调用方改走单连接。
    func run(to destination: URL) async throws -> Bool {
        defer { session.invalidateAndCancel() }
        let existingSize = ModelLibrary.Files.fileSize(destination) ?? 0
        descriptor = open(destination.path, O_CREAT | (resumes ? 0 : O_TRUNC) | O_WRONLY, 0o644)
        guard descriptor >= 0 else { throw CocoaError(.fileWriteUnknown) }
        defer { close(descriptor) }

        let count = min(max(size / Self.minSegmentBytes, 1), Int64(Self.maxSegments))
        // CFNetwork may discard buffered bytes when a connection drops. Bound the
        // resumable ranges independently of the number of concurrent requests.
        let per = resumes ? Self.minSegmentBytes : (size + count - 1) / count
        let partCount = Int((size + per - 1) / per)
        let parts = (0..<partCount).map { index in
            let start = Int64(index) * per
            let end = min(size, start + per) - 1
            let checkpoint = destination.appendingPathExtension("range-\(index)")
            let saved = (try? String(contentsOf: checkpoint, encoding: .utf8)).flatMap(Int64.init)
            let position = resumes ? (saved.flatMap {
                (start...end + 1).contains($0) && $0 <= existingSize ? $0 : nil
            } ?? start) : start
            return (start, end, position, checkpoint)
        }
        received = parts.reduce(0) { $0 + $1.2 - $1.0 }
        report(received)
        do {
            try await withThrowingTaskGroup(of: Void.self) { group in
                do {
                    var pending = 0
                    for (_, end, position, checkpoint) in parts where position <= end {
                        if pending == Self.maxSegments {
                            try await group.next()
                            pending -= 1
                        }
                        group.addTask {
                            try await self.fetch(start: position, end: end, checkpoint: self.resumes ? checkpoint : nil)
                        }
                        pending += 1
                    }
                    for try await _ in group {}
                } catch {
                    group.cancelAll()
                    throw error
                }
            }
        } catch Failure.rangeNotSupported where !Task.isCancelled {
            try? FileManager.default.removeItem(at: destination)
            for (_, _, _, checkpoint) in parts { try? FileManager.default.removeItem(at: checkpoint) }
            return false
        }
        guard lock.withLock({ received }) == size else { throw Failure.incomplete }
        return true
    }

    /// 一段的下载，断线后从已写到的位置续传，最多重试 maxRetries 次。
    private func fetch(start: Int64, end: Int64, checkpoint: URL?) async throws {
        var position = start
        var attempt = 0
        while true {
            try Task.checkCancellation()
            do {
                try await request(from: position, to: end)
                try save(end + 1, to: checkpoint)
                return
            } catch let interrupted as SegmentInterrupted {
                position = interrupted.position
                try save(position, to: checkpoint)
                if case Failure.rangeNotSupported = interrupted.cause { throw interrupted.cause }
                if Task.isCancelled || attempt >= Self.maxRetries { throw interrupted.cause }
                if case Failure.response(let status) = interrupted.cause, (400..<500).contains(status) {
                    throw interrupted.cause
                }
            }
            attempt += 1
            try await Task.sleep(nanoseconds: UInt64(attempt) * 1_000_000_000)
        }
    }

    private func save(_ position: Int64, to checkpoint: URL?) throws {
        guard let checkpoint else { return }
        guard fsync(descriptor) == 0 else { throw CocoaError(.fileWriteUnknown) }
        try String(position).write(to: checkpoint, atomically: true, encoding: .utf8)
    }

    private func request(from position: Int64, to end: Int64) async throws {
        var request = URLRequest(url: url, timeoutInterval: requestTimeout)
        request.setValue("bytes=\(position)-\(end)", forHTTPHeaderField: "Range")
        request.setValue("identity", forHTTPHeaderField: "Accept-Encoding")
        let task = session.dataTask(with: request)
        let segment = Segment(position: position, end: end)
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
                lock.withLock {
                    if Task.isCancelled {
                        continuation.resume(throwing: CancellationError())
                        return
                    }
                    segment.continuation = continuation
                    segments[task.taskIdentifier] = segment
                    task.resume()
                }
            }
        } onCancel: {
            self.lock.withLock {
                if self.segments[task.taskIdentifier] != nil { task.cancel() }
            }
        }
    }

    func urlSession(
        _ session: URLSession, dataTask: URLSessionDataTask, didReceive response: URLResponse,
        completionHandler: @escaping (URLSession.ResponseDisposition) -> Void
    ) {
        guard let segment = lock.withLock({ segments[dataTask.taskIdentifier] }) else {
            completionHandler(.cancel)
            return
        }
        let http = response as? HTTPURLResponse
        let status = http?.statusCode ?? 0
        let range = (http?.value(forHTTPHeaderField: "Content-Range")).flatMap(Self.parseContentRange)
        if status == 206, let range, range.start == segment.position, range.end == segment.end, range.total == size {
            completionHandler(.allow)
            return
        }
        segment.error = (200..<300).contains(status) ? Failure.rangeNotSupported : Failure.response(status)
        completionHandler(.cancel)
    }

    func urlSession(_ session: URLSession, dataTask: URLSessionDataTask, didReceive data: Data) {
        guard let segment = lock.withLock({ segments[dataTask.taskIdentifier] }) else { return }
        let take = Int(min(Int64(data.count), segment.end - segment.position + 1))
        guard take > 0 else { return }
        let written = data.prefix(take).withUnsafeBytes { buffer in
            pwrite(descriptor, buffer.baseAddress, take, off_t(segment.position))
        }
        guard written == take else {
            segment.error = CocoaError(.fileWriteUnknown)
            dataTask.cancel()
            return
        }
        segment.position += Int64(take)
        let total = lock.withLock { () -> Int64 in
            received += Int64(take)
            return received
        }
        report(total)
    }

    func urlSession(_ session: URLSession, task: URLSessionTask, didCompleteWithError error: Error?) {
        guard let segment = lock.withLock({ segments.removeValue(forKey: task.taskIdentifier) }) else { return }
        let continuation = segment.continuation
        if segment.position > segment.end {
            continuation?.resume()
        } else {
            continuation?.resume(throwing: SegmentInterrupted(position: segment.position,
                                                              cause: segment.error ?? error ?? Failure.interrupted))
        }
    }

    /// 一段中途结束，带上已写到的位置，重试时从这里续传。
    struct SegmentInterrupted: Error {
        let position: Int64
        let cause: Error
    }

    /// 给每个源取前 1 MB 测速，快的排前面。测速失败或超过 5 秒的排最后，但仍会尝试。
    static func orderBySpeed(_ urls: [URL]) async -> [URL] {
        guard urls.count > 1 else { return urls }
        let speeds = await withTaskGroup(of: (Int, Double).self) { group in
            for (index, url) in urls.enumerated() {
                group.addTask { (index, await probe(url)) }
            }
            var result = [Double](repeating: -1, count: urls.count)
            for await (index, speed) in group { result[index] = speed }
            return result
        }
        return urls.indices.sorted { speeds[$0] > speeds[$1] }.map { urls[$0] }
    }

    private static func probe(_ url: URL) async -> Double {
        var request = URLRequest(url: url, timeoutInterval: 5)
        request.setValue("bytes=0-1048575", forHTTPHeaderField: "Range")
        let configuration = URLSessionConfiguration.ephemeral
        configuration.timeoutIntervalForResource = 5
        let session = URLSession(configuration: configuration)
        defer { session.invalidateAndCancel() }
        let started = Date()
        guard let (data, response) = try? await session.data(for: request),
              let status = (response as? HTTPURLResponse)?.statusCode, (200..<300).contains(status) else { return -1 }
        return Double(data.count) / max(Date().timeIntervalSince(started), 0.001)
    }

    /// 解析 "bytes 0-1023/4096"。
    static func parseContentRange(_ value: String) -> (start: Int64, end: Int64, total: Int64)? {
        let parts = value.split(whereSeparator: { $0 == " " || $0 == "-" || $0 == "/" })
        guard parts.count == 4, parts[0] == "bytes",
              let start = Int64(parts[1]), let end = Int64(parts[2]), let total = Int64(parts[3]) else { return nil }
        return (start, end, total)
    }
}
