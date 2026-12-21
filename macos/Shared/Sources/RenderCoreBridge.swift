import AppKit
import CoreText
import Foundation

/// Swift 6 桥接封装：通过纯 C ABI 调用 Suzu Render Core（`core/render`）。
/// 供 `SuzuInput` 候选窗与 `SuzuSettings` 预览共用，统一跨端布局、皮肤几何与线性光预乘缩放。
public final class RenderCoreSession {
  private let session: OpaquePointer

  public init?() {
    guard let s = suzu_render_session_create() else { return nil }
    self.session = s
  }

  deinit {
    suzu_render_session_destroy(session)
  }

  public static var abiVersion: UInt32 {
    suzu_render_abi_version()
  }

  public static func defaultConfig() -> SuzuRenderBuildConfig {
    var cfg = SuzuRenderBuildConfig()
    suzu_render_default_config(&cfg)
    return cfg
  }

  /// 调用 `core/render` 的线性光预乘 Lanczos-3 缩图（PBGRA 字节序）。
  public static func resizePbgra(
    src: UnsafePointer<UInt8>,
    srcWidth: Int32,
    srcHeight: Int32,
    dstWidth: Int32,
    dstHeight: Int32,
    sharpenAmount: Float = 0.25
  ) -> [UInt8]? {
    guard dstWidth > 0, dstHeight > 0 else { return nil }
    let count = Int(dstWidth) * Int(dstHeight) * 4
    var out = [UInt8](repeating: 0, count: count)
    let ok = out.withUnsafeMutableBufferPointer { buf -> Int32 in
      guard let base = buf.baseAddress else { return 0 }
      return suzu_render_resize_pbgra(
        src, srcWidth, srcHeight, dstWidth, dstHeight, sharpenAmount, base, buf.count)
    }
    return ok != 0 ? out : nil
  }

  public struct CandidateInput {
    public var label: String
    public var text: String
    public var comment: String

    public init(label: String, text: String, comment: String = "") {
      self.label = label
      self.text = text
      self.comment = comment
    }
  }

  public struct FrameResult {
    public let canvasWidth: Int32
    public let canvasHeight: Int32
    public let panelX: Int32
    public let panelY: Int32
    public let panelWidth: Int32
    public let panelHeight: Int32
    public let allowClearType: Bool
    public let activeTemplate: UInt8
    public let commands: [SuzuRenderCommand]
    public let textPool: Data

    public func text(for cmd: SuzuRenderCommand) -> String {
      let off = Int(cmd.text_offset)
      let len = Int(cmd.text_length)
      guard off >= 0, len >= 0, off + len <= textPool.count else { return "" }
      return String(decoding: textPool[off..<(off + len)], as: UTF8.self)
    }
  }

  private final class MeasureBox {
    let measure: (String, UInt8, Float, Int32) -> SuzuRenderTextMetrics
    init(_ measure: @escaping (String, UInt8, Float, Int32) -> SuzuRenderTextMetrics) {
      self.measure = measure
    }
  }

  /// 构建一次候选框 DisplayList；`measure` 回调由调用方用 CoreText 测量真实宽高与基线。
  public func build(
    config: SuzuRenderBuildConfig,
    preedit: String,
    candidates: [CandidateInput],
    highlighted: Int32,
    measure: @escaping (String, UInt8, Float, Int32) -> SuzuRenderTextMetrics
  ) -> FrameResult? {
    var cfg = config
    let box = MeasureBox(measure)
    let userData = Unmanaged.passUnretained(box).toOpaque()
    let cMeasure: SuzuRenderMeasureFn = { ud, utf8Ptr, utf8Len, role, px, weight in
      guard let ud, let utf8Ptr, utf8Len > 0 else {
        return SuzuRenderTextMetrics(width: 0, height: 0, baseline: 0)
      }
      let mb = Unmanaged<MeasureBox>.fromOpaque(ud).takeUnretainedValue()
      let raw = UnsafeBufferPointer(
        start: UnsafeRawPointer(utf8Ptr).assumingMemoryBound(to: UInt8.self),
        count: utf8Len)
      let str = String(decoding: raw, as: UTF8.self)
      return mb.measure(str, role, px, weight)
    }

    // 临时复制 C 字符串确保在 suzu_render_build 期间指针有效
    var labelPtrs: [UnsafeMutablePointer<CChar>?] = []
    var textPtrs: [UnsafeMutablePointer<CChar>?] = []
    var commentPtrs: [UnsafeMutablePointer<CChar>?] = []
    labelPtrs.reserveCapacity(candidates.count)
    textPtrs.reserveCapacity(candidates.count)
    commentPtrs.reserveCapacity(candidates.count)
    defer {
      for p in labelPtrs { free(p) }
      for p in textPtrs { free(p) }
      for p in commentPtrs { free(p) }
    }

    var cCands: [SuzuRenderCandidate] = []
    cCands.reserveCapacity(candidates.count)
    for c in candidates {
      let lp = strdup(c.label)
      let tp = strdup(c.text)
      let cp = strdup(c.comment)
      labelPtrs.append(lp)
      textPtrs.append(tp)
      commentPtrs.append(cp)
      cCands.append(SuzuRenderCandidate(label: lp, text: tp, comment: cp))
    }

    var view = SuzuRenderFrameView()
    let ok: Int32 = preedit.withCString { prePtr in
      cCands.withUnsafeBufferPointer { candBuf in
        suzu_render_build(
          session,
          &cfg,
          prePtr,
          candBuf.baseAddress,
          candBuf.count,
          highlighted,
          cMeasure,
          userData,
          &view)
      }
    }
    guard ok != 0 else { return nil }

    let cmds: [SuzuRenderCommand]
    if let ptr = view.commands, view.command_count > 0 {
      cmds = Array(UnsafeBufferPointer(start: ptr, count: view.command_count))
    } else {
      cmds = []
    }
    let pool: Data
    if let tp = view.text_pool, view.text_pool_len > 0 {
      pool = Data(bytes: tp, count: view.text_pool_len)
    } else {
      pool = Data()
    }
    return FrameResult(
      canvasWidth: view.canvas_w,
      canvasHeight: view.canvas_h,
      panelX: view.panel_x,
      panelY: view.panel_y,
      panelWidth: view.panel_w,
      panelHeight: view.panel_h,
      allowClearType: view.allow_cleartype != 0,
      activeTemplate: view.active_template,
      commands: cmds,
      textPool: pool)
  }

  /// 默认 CoreText 测量器：返回与 macOS 原生一致的 (width, height, ascent/baseline)。
  public static func measureCoreText(
    _ text: String,
    fontName: String?,
    fontSizePx: Float,
    weight: Int32
  ) -> SuzuRenderTextMetrics {
    let size = CGFloat(max(8.0, fontSizePx))
    let nsWeight: NSFont.Weight = {
      switch weight {
      case ..<300: return .light
      case 300..<450: return .regular
      case 450..<550: return .medium
      case 550..<650: return .semibold
      default: return .bold
      }
    }()
    let font: NSFont
    if let name = fontName, !name.isEmpty, let custom = NSFont(name: name, size: size) {
      font = custom
    } else {
      font = NSFont.systemFont(ofSize: size, weight: nsWeight)
    }
    let attrs: [NSAttributedString.Key: Any] = [.font: font]
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: text, attributes: attrs))
    var ascent: CGFloat = 0
    var descent: CGFloat = 0
    var leading: CGFloat = 0
    let width = CGFloat(CTLineGetTypographicBounds(line, &ascent, &descent, &leading))
    let height = max(1.0, ascent + descent + leading)
    return SuzuRenderTextMetrics(
      width: Float(ceil(width)),
      height: Float(ceil(height)),
      baseline: Float(ascent))
  }
}
