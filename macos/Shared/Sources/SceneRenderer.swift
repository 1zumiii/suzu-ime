import AppKit

/// 在后台线程画场景。同一时刻只画一帧，画的过程中又来了新的就只留最后一个，按键不用等
final class SceneRenderer: @unchecked Sendable {
    struct Image: @unchecked Sendable {
        let image: CGImage
        let origin: CGPoint      // 候选框左上角在图里的位置（像素，y 向下）
        let clipped: Bool
        var settling = false     // 换选过渡仍在进行，到位后自动停掉定时器
        var peak: CGFloat = 0    // 光最亮到白色的几倍
        var extended = false     // 扩展范围的图，亮处超过白色
        var solid = CGRect.zero  // 不该压住光标的范围（像素，y 向下，原点同候选框），与候选框一样大时为空
    }

    /// 交给场景画的文字，见 suzu_render_scene_canvas_set_text
    struct Ink: Sendable { let dry: Data, wet: Data; let width: Int, height: Int, stride: Int, margin: Int }

    /// 场景画布的像素上限，与 Windows 相同。大光晕放不下时裁掉外圈，候选框本体不受影响
    static let maxPixels = 2048 * 1024

    private let queue = DispatchQueue(label: "izumiii.suzu.scene-renderer", qos: .userInteractive)
    private var canvas: OpaquePointer?   // 只在 queue 上访问
    private var held: (kind: Int32, index: Int32, state: Int32)?   // 同上，见 hold
    private var ink: Ink?                // 同上。画布重建后要再交一次

    deinit { if let canvas { suzu_render_scene_canvas_destroy(canvas) } }

    func async(_ work: @escaping @Sendable () -> Void) { queue.async(execute: work) }

    /// 换了文字时在画之前调用，nil 为平台自己画。只能在 async 的工作里调用
    func setInk(_ next: Ink?) {
        guard next != nil || ink != nil else { return }
        ink = next
        if canvas != nil { giveInk() }
    }

    private func giveInk() {
        guard let ink else { suzu_render_scene_canvas_set_text(canvas, nil, nil, 0, 0, 0, 0); return }
        ink.dry.withUnsafeBytes { d in
            ink.wet.withUnsafeBytes { w in
                _ = suzu_render_scene_canvas_set_text(canvas, d.bindMemory(to: UInt8.self).baseAddress, w.bindMemory(to: UInt8.self).baseAddress,
                                                      Int32(ink.width), Int32(ink.height), Int32(ink.stride), Int32(ink.margin))
            }
        }
    }

    /// 只能在 async 的工作里调用。headroom 为屏幕现在最亮到白色的几倍，截图、缩略图和导出用 1。
    /// view 不为空时只重画这一块（像素，y 向下，原点同候选框），其余留着上一帧的样子；threads 为几个线程一起画，画出来的都一样。
    /// roomy 为编辑主题时用：图的四周多留一些，拖动部件时大小不常变
    func draw(_ list: RenderList, scene: SceneTheme, scale: CGFloat, elapsed: Double, backdrop: Bool = false, reducedMotion: Bool = false, headroom: CGFloat = 1,
              view: CGRect? = nil, threads: Int = 1, roomy: Bool = false) -> Image? {
        if canvas == nil {
            canvas = suzu_render_scene_canvas_create()
            if ink != nil { giveInk() }
        }
        guard let canvas else { return nil }
        if let held { suzu_render_scene_canvas_hold_state(canvas, held.kind, held.index, held.state) }
        suzu_render_scene_canvas_set_backdrop(canvas, backdrop ? 1 : 0)
        suzu_render_scene_canvas_set_reduced_motion(canvas, reducedMotion ? 1 : 0)
        suzu_render_scene_canvas_set_headroom(canvas, Float(headroom))
        suzu_render_scene_canvas_set_threads(canvas, Int32(threads))
        suzu_render_scene_canvas_set_roomy(canvas, roomy ? 1 : 0)
        if let view {
            var part = SuzuRenderRectF(left: Float(view.minX), top: Float(view.minY), right: Float(view.maxX), bottom: Float(view.maxY))
            suzu_render_scene_canvas_set_view(canvas, &part)
        }
        var out = SuzuRenderSceneImage()
        out.struct_size = UInt32(MemoryLayout<SuzuRenderSceneImage>.size)
        guard suzu_render_scene_draw(canvas, list.handle, scene.handle, Float(scale), elapsed, Self.maxPixels, &out) != 0,
              let image = Self.picture(out) else { return nil }
        return Image(image: image, origin: CGPoint(x: Int(out.origin_x), y: Int(out.origin_y)), clipped: out.clipped != 0,
                     settling: out.settling != 0, peak: CGFloat(out.peak), extended: out.extended_rgba != nil,
                     solid: CGRect(x: CGFloat(out.solid.left), y: CGFloat(out.solid.top), width: CGFloat(out.solid.right - out.solid.left),
                                   height: CGFloat(out.solid.bottom - out.solid.top)))
    }

    private static func picture(_ out: SuzuRenderSceneImage) -> CGImage? {
        func make(_ bytes: UnsafePointer<UInt8>, _ size: Int, depth: Int, _ space: CFString, _ info: UInt32) -> CGImage? {
            guard let data = CFDataCreate(nil, bytes, size), let provider = CGDataProvider(data: data) else { return nil }
            return CGImage(width: Int(out.width), height: Int(out.height), bitsPerComponent: depth, bitsPerPixel: depth * 4,
                           bytesPerRow: Int(out.width) * depth / 2, space: CGColorSpace(name: space)!, bitmapInfo: CGBitmapInfo(rawValue: info),
                           provider: provider, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
        }
        if let wide = out.extended_rgba {
            return make(UnsafeRawPointer(wide).assumingMemoryBound(to: UInt8.self), out.extended_size, depth: 16, CGColorSpace.extendedSRGB,
                        CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder16Little.rawValue | CGBitmapInfo.floatComponents.rawValue)
        }
        guard let pixels = out.pbgra else { return nil }
        return make(pixels, out.pbgra_size, depth: 8, CGColorSpace.sRGB, CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
    }

    /// 候选框收起后调用。很快又弹出时部件接着上次的状态，隔久了才重新演“出现”。now 与 draw 的 elapsed 同一个起点
    func restart(at now: CFTimeInterval) {
        queue.async { [self] in if let canvas { suzu_render_scene_canvas_restart(canvas, now) } }
    }

    /// 编辑主题时让一个部件停在某个状态，state 为 -1 即放开。参数见 suzu_render_scene_canvas_hold_state
    func hold(kind: Int32, index: Int32, state: Int32) {
        queue.async { [self] in held = (kind, index, state) }
    }

    /// 试看部件的动作：0 出现，1 换选，2 翻页，3 打字
    func play(_ event: Int32) {
        queue.async { [self] in if let canvas { suzu_render_scene_canvas_play(canvas, event) } }
    }

    /// 释放几何缓存与像素缓冲
    func trim() {
        queue.async { [self] in
            if let canvas { suzu_render_scene_canvas_destroy(canvas) }
            canvas = nil
        }
    }
}
