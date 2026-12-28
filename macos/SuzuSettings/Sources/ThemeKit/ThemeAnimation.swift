import AppKit
import AVFoundation
import ImageIO
import UniformTypeIdentifiers

/// 导出预览动画。格式看扩展名：.gif 到处能看，.png 是全彩的 APNG，.mp4 是视频
extension ThemePreview {
    /// 每个候选停几帧、一共轮几遍。平时停 0.8 秒、轮一遍；场景里有来回动的东西时录满最长的那个来回，首尾接得上。规则与 Windows 相同
    static func pace(_ scene: String, words: Int, speed: Double = 1) -> (hold: Int, rounds: Int) {
        func longest(_ v: SceneJSON) -> Double {
            (v.fields.map { $0.key == "period" ? $0.value.double ?? 0 : longest($0.value) } + v.items.map(longest)).max() ?? 0
        }
        let fps = Double(AnimationWriter.fps), hold = AnimationWriter.fps * 4 / 5
        let period = speed > 0 ? (SceneJSON.parse(scene).map(longest) ?? 0) / speed : 0
        guard period > 0, period <= 12, words > 0 else { return (hold, 1) }
        let turn = period * fps
        var whole = turn
        let rounds = max(1, Int((whole / Double(hold * words)).rounded()))
        while whole / Double(words * rounds) < fps * 0.4 { whole += turn }     // 来回得很快时多录几个，免得换选太急
        return (Int((whole / Double(words * rounds)).rounded()), rounds)
    }

    /// 先写到旁边，写完再换上去，中途失败不留半个文件
    func animate(to url: URL, words: [String], background: NSColor? = nil) throws {
        let temp = url.appendingPathExtension("tmp"), fm = FileManager.default
        try? fm.removeItem(at: temp)
        defer { try? fm.removeItem(at: temp) }
        var writer: AnimationWriter?
        try frames(words, background: background) { board, total in
            if writer == nil { writer = try AnimationWriter.make(temp, format: url.pathExtension.lowercased(), width: board.width, height: board.height, frames: total) }
            try writer!.add(board)
        }
        try writer?.finish()
        if fm.fileExists(atPath: url.path) { _ = try fm.replaceItemAt(url, withItemAt: temp) } else { try fm.moveItem(at: temp, to: url) }
    }
}

class AnimationWriter {
    static let fps = 50

    func add(_ board: PixelBoard) throws {}
    func finish() throws {}

    static func make(_ url: URL, format: String, width: Int, height: Int, frames: Int) throws -> AnimationWriter {
        format == "mp4" ? try VideoWriter(url, width: width, height: height) : try PictureWriter(url, gif: format != "png", frames: frames)
    }
}

/// GIF 和 APNG
private final class PictureWriter: AnimationWriter {
    private let dest: CGImageDestination, each: CFDictionary

    init(_ url: URL, gif: Bool, frames: Int) throws {
        guard let dest = CGImageDestinationCreateWithURL(url as CFURL, (gif ? UTType.gif : UTType.png).identifier as CFString, frames, nil) else { throw ThemeWorkshop.Failure("无法写入 \(url.path)") }
        let group = gif ? kCGImagePropertyGIFDictionary : kCGImagePropertyPNGDictionary
        CGImageDestinationSetProperties(dest, [group: [(gif ? kCGImagePropertyGIFLoopCount : kCGImagePropertyAPNGLoopCount): 0]] as CFDictionary)
        each = [group: [(gif ? kCGImagePropertyGIFDelayTime : kCGImagePropertyAPNGDelayTime): 1 / Double(Self.fps)]] as CFDictionary
        self.dest = dest
    }

    override func add(_ board: PixelBoard) throws {
        guard let image = board.image else { throw ThemeWorkshop.Failure("这一帧画不出来") }
        CGImageDestinationAddImage(dest, image, each)
    }

    override func finish() throws { if !CGImageDestinationFinalize(dest) { throw ThemeWorkshop.Failure("动图写不出来") } }
}

/// H.264 视频，BT.709，亮度 16～235。宽高要是偶数，不够时在右边和下边补一条底色
private final class VideoWriter: AnimationWriter {
    private let writer: AVAssetWriter, input: AVAssetWriterInput, feed: AVAssetWriterInputPixelBufferAdaptor
    private let width: Int, height: Int
    private var count: Int64 = 0

    init(_ url: URL, width: Int, height: Int) throws {
        (self.width, self.height) = ((width + 1) / 2 * 2, (height + 1) / 2 * 2)
        writer = try AVAssetWriter(outputURL: url, fileType: .mp4)
        input = AVAssetWriterInput(mediaType: .video, outputSettings: [
            AVVideoCodecKey: AVVideoCodecType.h264, AVVideoWidthKey: self.width, AVVideoHeightKey: self.height,
            AVVideoColorPropertiesKey: [AVVideoColorPrimariesKey: AVVideoColorPrimaries_ITU_R_709_2, AVVideoTransferFunctionKey: AVVideoTransferFunction_ITU_R_709_2,
                                        AVVideoYCbCrMatrixKey: AVVideoYCbCrMatrix_ITU_R_709_2],
            AVVideoCompressionPropertiesKey: [AVVideoAverageBitRateKey: max(4_000_000, self.width * self.height * Self.fps / 4), AVVideoExpectedSourceFrameRateKey: Self.fps,
                                              AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel],
        ])
        input.expectsMediaDataInRealTime = false
        feed = AVAssetWriterInputPixelBufferAdaptor(assetWriterInput: input, sourcePixelBufferAttributes: [
            kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_32BGRA, kCVPixelBufferWidthKey as String: self.width, kCVPixelBufferHeightKey as String: self.height])
        super.init()
        guard writer.canAdd(input) else { throw ThemeWorkshop.Failure("这个尺寸写不成视频") }
        writer.add(input)
        guard writer.startWriting() else { throw failure }
        writer.startSession(atSourceTime: .zero)
    }

    private var failure: Error { writer.error ?? ThemeWorkshop.Failure("视频写不出来") }

    override func add(_ board: PixelBoard) throws {
        while !input.isReadyForMoreMediaData {
            guard writer.status == .writing else { throw failure }
            Thread.sleep(forTimeInterval: 0.002)
        }
        var made: CVPixelBuffer?
        guard let pool = feed.pixelBufferPool, CVPixelBufferPoolCreatePixelBuffer(nil, pool, &made) == kCVReturnSuccess, let buffer = made else { throw failure }
        // 画面的颜色值照原样编码，不再换算一次
        for (key, value) in [(kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2), (kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2),
                             (kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2)] { CVBufferSetAttachment(buffer, key, value, .shouldPropagate) }
        CVPixelBufferLockBaseAddress(buffer, [])
        if let out = CVPixelBufferGetBaseAddress(buffer) { board.copy(to: out, stride: CVPixelBufferGetBytesPerRow(buffer), width: width, height: height) }
        CVPixelBufferUnlockBaseAddress(buffer, [])
        guard feed.append(buffer, withPresentationTime: CMTime(value: count, timescale: CMTimeScale(Self.fps))) else { throw failure }
        count += 1
    }

    override func finish() throws {
        input.markAsFinished()
        writer.endSession(atSourceTime: CMTime(value: count, timescale: CMTimeScale(Self.fps)))
        let done = DispatchSemaphore(value: 0)
        writer.finishWriting { done.signal() }
        done.wait()
        guard writer.status == .completed else { throw failure }
    }
}

extension SettingsStore {
    /// 导出当前主题的预览动画：候选轮流选中，和 MCP 的 animate 同一套画法
    func exportAnimation() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.gif, .png, .mpeg4Movie]
        panel.showsContentTypes = true
        panel.nameFieldStringValue = "Suzu 主题"
        panel.message = String(localized: "GIF 兼容性最好，PNG（APNG）颜色更准，MP4 是视频。")
        guard panel.runModal() == .OK, let url = panel.url else { return }
        flushPendingAppearance()
        // 没有场景时，按同样的配色、描边和阴影起一份空白场景来画
        guard let scene = studio.sceneActive ? studio.scene : SceneDocument.blank(appearance) else { return }
        let draft = ThemeWorkshop.Draft(name: "", folder: userDataDir, settings: appearance, scene: scene)
        themeBusy = true
        notice(String(localized: "正在导出预览动画…"), .progress)
        Task {
            defer { themeBusy = false }
            do {
                try await Task.detached(priority: .userInitiated) { try ThemePreview(draft).animate(to: url, words: ThemePreview.showWords) }.value
                notice(String(localized: "预览动画已导出"), .success)
            } catch {
                notice(String(localized: "导出失败：\(error.localizedDescription)"), .error)
            }
        }
    }
}
