import AudioToolbox
import Foundation

/// 一次录音。系统负责换算成识别要的格式。回调在录音线程上
final class VoiceRecorder: @unchecked Sendable {
    static let sampleRate = 16_000
    /// 每块 80 毫秒，声波图上的一格
    static let block = sampleRate * 8 / 100

    private let queue = DispatchQueue(label: "izumiii.suzu.voice.recorder", qos: .userInitiated)
    private let lock = NSLock()
    private var sink: (@Sendable (Data, Float) -> Void)?
    private var audio: AudioQueueRef?

    /// 打开麦克风可能要一会儿，不在主线程上做
    func start(_ sink: @escaping @Sendable (Data, Float) -> Void, failed: @escaping @Sendable () -> Void) {
        lock.withLock { self.sink = sink }
        queue.async { if !self.open() { failed() } }
    }

    /// 返回后不会再有回调
    func stop() {
        lock.withLock { sink = nil }
        queue.async {
            guard let audio = self.audio else { return }
            self.audio = nil
            AudioQueueStop(audio, true)
            AudioQueueDispose(audio, true)
        }
    }

    private func open() -> Bool {
        guard lock.withLock({ sink != nil }) else { return true }   // 还没打开就不要了
        let size = UInt32(MemoryLayout<Int16>.size)
        var format = AudioStreamBasicDescription(
            mSampleRate: Double(Self.sampleRate), mFormatID: kAudioFormatLinearPCM,
            mFormatFlags: kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked,
            mBytesPerPacket: size, mFramesPerPacket: 1, mBytesPerFrame: size, mChannelsPerFrame: 1, mBitsPerChannel: 16, mReserved: 0)
        var made: AudioQueueRef?
        // 回调里只在录音停下之前用到 self，而停下由 stop 保证，它的任务持有 self
        let status = AudioQueueNewInput(&format, { user, audio, buffer, _, _, _ in
            guard let user else { return }
            Unmanaged<VoiceRecorder>.fromOpaque(user).takeUnretainedValue().receive(buffer)
            AudioQueueEnqueueBuffer(audio, buffer, 0, nil)
        }, Unmanaged.passUnretained(self).toOpaque(), nil, nil, 0, &made)
        guard status == noErr, let made else { return false }
        for _ in 0..<4 {
            var buffer: AudioQueueBufferRef?
            guard AudioQueueAllocateBuffer(made, UInt32(Self.block) * size, &buffer) == noErr, let buffer else { continue }
            AudioQueueEnqueueBuffer(made, buffer, 0, nil)
        }
        guard AudioQueueStart(made, nil) == noErr else {
            AudioQueueDispose(made, true)
            return false
        }
        audio = made
        return true
    }

    private func receive(_ buffer: AudioQueueBufferRef) {
        let bytes = Int(buffer.pointee.mAudioDataByteSize)
        guard bytes > 0 else { return }
        let data = Data(bytes: buffer.pointee.mAudioData, count: bytes)
        // 拿着锁送出去：stop 返回后不能再有录音排到“说完了”的后面
        lock.withLock { sink?(data, Self.loudness(data)) }
    }

    /// 0～1
    static func loudness(_ data: Data) -> Float {
        let sum = data.withUnsafeBytes { raw in
            raw.bindMemory(to: Int16.self).reduce(0.0) { $0 + Double($1) * Double($1) }
        }
        let count = max(data.count / MemoryLayout<Int16>.size, 1)
        let level = 20 * log10((sum / Double(count)).squareRoot() / Double(Int16.max) + 1e-6)
        return Float(min(max((level + 55) / 40, 0), 1))
    }
}
