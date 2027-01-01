import Foundation

/// 语音进程的一头。识别在单独的进程里做，它占的内存随进程退出归还，出了问题也不影响打字。
/// 消息格式见 core/voice/voice_service.cpp
final class VoiceProcess: @unchecked Sendable {
    struct Message: Equatable, Sendable {
        let kind: UInt8
        let session: UInt32
        var body = Data()

        init(_ kind: Character, _ session: UInt32, _ body: Data = Data()) {
            self.kind = kind.asciiValue ?? 0
            self.session = session
            self.body = body
        }

        var text: String { String(decoding: body, as: UTF8.self) }
        func isKind(_ c: Character) -> Bool { kind == c.asciiValue }

        var encoded: Data {
            var out = Data([kind])
            for value in [session, UInt32(body.count)] { withUnsafeBytes(of: value.littleEndian) { out.append(contentsOf: $0) } }
            return out + body
        }
    }

    private let io = DispatchQueue(label: "izumiii.suzu.voice.process", qos: .userInitiated)
    private let process = Process()
    private let input = Pipe()
    private let output = Pipe()
    private var target: Int32            // 写入端，关掉后为 -1。只在 io 上用

    /// 消息在读取线程上送达，进程退出时送一个 nil
    init(_ executable: URL, arguments: [String], onMessage: @escaping @Sendable (Message?) -> Void) throws {
        process.executableURL = executable
        process.arguments = arguments
        process.standardInput = input
        process.standardOutput = output
        process.standardError = FileHandle.nullDevice
        process.qualityOfService = .userInitiated
        // 语音进程先退出时，写管道只返回错误，不让 SIGPIPE 结束输入法
        target = input.fileHandleForWriting.fileDescriptor
        _ = fcntl(target, F_SETNOSIGPIPE, 1)
        try process.run()
        let source = output.fileHandleForReading
        let thread = Thread {
            while let message = Self.read(source.fileDescriptor) { onMessage(message) }
            onMessage(nil)
        }
        thread.name = "suzu-voice-reader"
        thread.qualityOfService = .userInitiated
        thread.start()
    }

    func send(_ message: Message) {
        io.async { [self] in
            guard target >= 0 else { return }
            message.encoded.withUnsafeBytes { raw in
                var done = 0
                while done < raw.count {
                    let n = Darwin.write(target, raw.baseAddress! + done, raw.count - done)
                    if n < 0 && errno == EINTR { continue }
                    guard n > 0 else { return }
                    done += n
                }
            }
        }
    }

    /// 语音进程读到输入结束就会退出
    func close() {
        io.async { [self] in
            guard target >= 0 else { return }
            target = -1
            try? input.fileHandleForWriting.close()
        }
    }

    private static func read(_ fd: Int32) -> Message? {
        guard let head = read(fd, 9) else { return nil }
        func number(_ at: Int) -> UInt32 { (0..<4).reduce(0) { $0 | UInt32(head[at + $1]) << (8 * UInt32($1)) } }
        let size = Int(number(5))
        guard size <= 1 << 20, let body = read(fd, size) else { return nil }
        return Message(Character(UnicodeScalar(head[0])), number(1), body)
    }

    private static func read(_ fd: Int32, _ count: Int) -> Data? {
        var data = Data(count: count)
        let complete = data.withUnsafeMutableBytes { raw in
            var done = 0
            while done < count {
                let n = Darwin.read(fd, raw.baseAddress! + done, count - done)
                if n < 0 && errno == EINTR { continue }
                guard n > 0 else { return false }
                done += n
            }
            return true
        }
        return complete ? data : nil
    }
}
