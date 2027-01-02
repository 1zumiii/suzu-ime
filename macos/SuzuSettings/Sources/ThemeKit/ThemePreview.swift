import AppKit
import ImageIO
import UniformTypeIdentifiers

/// 一块可以直接写像素的画布，坐标 y 向下，单位像素
final class PixelBoard {
    let width: Int, height: Int
    private var px: [UInt8]      // 预乘 BGRA

    init(width: Int, height: Int, color: NSColor) {
        (self.width, self.height) = (max(1, width), max(1, height))
        let c = color.usingColorSpace(.sRGB) ?? .black
        let one = [c.blueComponent, c.greenComponent, c.redComponent, 1].map { UInt8(($0 * 255).rounded()) }
        px = Array(repeatElement(one, count: self.width * self.height).joined())
    }

    /// 叠上一张预乘的图。泛光的颜色比不透明度大，只加亮不遮挡，所以自己算，不经 CGContext
    func blend(_ image: CGImage, x: Int, y: Int) {
        guard let data = image.dataProvider?.data, let src = CFDataGetBytePtr(data) else { return }
        let x0 = max(0, -x), x1 = min(image.width, width - x), row = image.bytesPerRow
        guard x1 > x0 else { return }
        for j in max(0, -y)..<max(max(0, -y), min(image.height, height - y)) {
            for i in x0..<x1 {
                let s = j * row + i * 4, d = ((y + j) * width + x + i) * 4, keep = 255 - Int(src[s + 3])
                for k in 0..<3 { px[d + k] = UInt8(min(255, Int(src[s + k]) + (Int(px[d + k]) * keep + 127) / 255)) }
            }
        }
    }

    func blend(_ other: PixelBoard, x: Int, y: Int) {
        for j in max(0, -y)..<max(max(0, -y), min(other.height, height - y)) {
            let x0 = max(0, -x), x1 = min(other.width, width - x)
            guard x1 > x0 else { return }
            let s = (j * other.width + x0) * 4, d = ((y + j) * width + x + x0) * 4, n = (x1 - x0) * 4
            px.replaceSubrange(d..<d + n, with: other.px[s..<s + n])
        }
    }

    /// 相对亮度，0–1
    func luminance(x: Int, y: Int) -> Double {
        guard x >= 0, y >= 0, x < width, y < height else { return 0 }
        func linear(_ v: UInt8) -> Double { let c = Double(v) / 255; return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4) }
        let at = (y * width + x) * 4
        return 0.2126 * linear(px[at + 2]) + 0.7152 * linear(px[at + 1]) + 0.0722 * linear(px[at])
    }

    /// 抄到另一块 BGRA 内存里；那边大一点时，多出来的地方接着最边上的颜色
    func copy(to out: UnsafeMutableRawPointer, stride: Int, width w: Int, height h: Int) {
        px.withUnsafeBytes { src in
            for y in 0..<h {
                let from = src.baseAddress! + min(y, height - 1) * width * 4, to = out + y * stride
                memcpy(to, from, min(w, width) * 4)
                for x in Swift.stride(from: width, to: w, by: 1) { memcpy(to + x * 4, from + (width - 1) * 4, 4) }
            }
        }
    }

    func write(_ text: String, x: Int, y: Int, size: CGFloat) {
        let w = width, h = height
        px.withUnsafeMutableBytes { buf in
            guard let ctx = CGContext(data: buf.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                      space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: Self.format) else { return }
            ctx.textPosition = CGPoint(x: x, y: h - y - Int(size))
            CTLineDraw(CTLineCreateWithAttributedString(NSAttributedString(string: text, attributes: [
                .font: NSFont.systemFont(ofSize: size, weight: .medium), .foregroundColor: NSColor(white: 0.92, alpha: 1)])), ctx)
        }
    }

    private static let format = CGImageAlphaInfo.premultipliedFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue

    var image: CGImage? {
        CGDataProvider(data: Data(px) as CFData).flatMap {
            CGImage(width: width, height: height, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                    bitmapInfo: CGBitmapInfo(rawValue: Self.format), provider: $0, decode: nil, shouldInterpolate: false, intent: .defaultIntent)
        }
    }
}

/// 把工作间里的主题画成图，和候选窗用同一套排版、文字和渲染。时间由调用方给，同样的输入每次画出来都一样
struct ThemePreview {
    enum View: String, CaseIterable { case sheet, still, `switch`, idle, states, detail, event }
    enum Event: String, CaseIterable {
        case appear, select, page, type

        // 与 suzu_render_scene_canvas_play 的编号一致
        var cue: (code: Int32, title: String) {
            switch self {
            case .appear: return (0, "弹出")
            case .select: return (1, "换选")
            case .page: return (2, "翻页")
            case .type: return (3, "打字")
            }
        }
    }

    static let words = ["方寸", "绘境", "长一点的候选", "字"]
    /// 导出动画给人看时用的候选
    static let showWords = ["方寸", "绘境", "灯光", "材质", "动画"]
    static let dark = NSColor(srgbRed: 0.09, green: 0.1, blue: 0.13, alpha: 1), light = NSColor(srgbRed: 0.96, green: 0.96, blue: 0.97, alpha: 1)
    /// 主题已经动了一会儿的时刻
    static let start = 8.0

    let scene: SceneTheme
    /// 量对比度用：玻璃不折弯文字，画出来的字才和笔画的位置对得上。没有折弯时就是 scene
    private let straight: SceneTheme
    private let bends: Bool
    /// 有随换选转动的模型
    private let turns: Bool
    private let setter: CandidateTypesetter
    /// 有状态机的部件和各状态的名字
    private let machines: [(part: ScenePartID, name: String, states: [String])]
    private let pace: (Int) -> (hold: Int, rounds: Int)

    init(_ draft: ThemeWorkshop.Draft) throws {
        scene = try draft.load().adjusted(SceneAdjust(draft.settings))
        let text = draft.scene.text, speed = draft.settings.sceneSpeed
        pace = { ThemePreview.pace(text, words: $0, speed: speed) }
        let bent = SceneSlot.allCases.filter { draft.scene.effects($0).contains("glass") && draft.scene.glassNumber($0, "bend") > 0 }
        bends = !bent.isEmpty
        turns = draft.scene.parts.contains { $0.kind == .model && draft.scene.number($0, "react", 0) != 0 }
        machines = draft.scene.parts.compactMap { p in
            let names = draft.scene.prop(p, ["states"])?.items.compactMap { $0["name"]?.string } ?? []
            // 这里的候选框总是横排
            return names.isEmpty || draft.scene.prop(p, ["when"])?.string == "vertical" ? nil : (p, draft.scene.prop(p, ["name"])?.string ?? p.kind.title, names)
        }
        if bends {
            var flat = draft
            for s in bent { flat.scene.setGlass(s, "bend", 0) }
            straight = try flat.load().adjusted(SceneAdjust(draft.settings))
        } else { straight = scene }
        guard let setter = CandidateTypesetter(style: CandidateStyle(draft.settings, scene: scene, in: draft.folder)) else { throw ThemeWorkshop.Failure("排版引擎打不开") }
        self.setter = setter
    }

    // MARK: 一帧

    private struct Frame {
        let layout: CandidateLayout, back: SceneRenderer.Image, text: CGImage?, margin: Int

        /// 候选框左上角落在 (x, y)
        func draw(on board: PixelBoard, x: Int, y: Int) {
            board.blend(back.image, x: x - Int(back.origin.x), y: y - Int(back.origin.y))
            if let text { board.blend(text, x: x - margin, y: y - margin) }
        }

        /// 画了东西的范围，太远的光晕不算
        func extent(_ scale: CGFloat) -> CGRect {
            let box = CGRect(origin: .zero, size: layout.size)
            let all = CGRect(x: -back.origin.x, y: -back.origin.y, width: CGFloat(back.image.width), height: CGFloat(back.image.height))
            return box.insetBy(dx: -20 * scale, dy: -12 * scale).union(back.solid).union(all.intersection(box.insetBy(dx: -72 * scale, dy: -48 * scale)))
        }
    }

    private func layout(_ words: [String], _ chosen: Int, pinyin: String? = nil, scale: CGFloat) throws -> CandidateLayout {
        let rows = words.enumerated().map { CandidatePage.Row(text: $1, comment: $0 == 1 ? "◈" : nil, label: nil) }
        guard let l = setter.layout(CandidatePage(rows: rows, highlighted: chosen, number: 0, last: false), message: pinyin, maxWidth: 1200, scrollX: 0, scale: scale) else {
            throw ThemeWorkshop.Failure("候选排不出来")
        }
        return l
    }

    /// 一段连续的画面，换选时液面这类动画要靠它接着上一帧
    private final class Reel {
        let scene: SceneTheme, renderer = SceneRenderer()
        private var layout: CandidateLayout?, text: CGImage?
        private(set) var cost = 0.0, count = 0
        init(_ scene: SceneTheme) { self.scene = scene }

        /// 停在一个状态上，之后画的都是它
        func hold(_ p: ScenePartID, _ state: Int) {
            renderer.hold(kind: p.kind.holdKind, index: Int32(p.index), state: Int32(state))
            waitForRenderer()
        }

        func play(_ event: Event) {
            renderer.play(event.cue.code)
            waitForRenderer()
        }

        private func waitForRenderer() {
            let done = DispatchSemaphore(value: 0)
            renderer.async { done.signal() }
            done.wait()
        }

        func show(_ next: CandidateLayout, at time: Double) throws -> Frame {
            let margin = Int(24 * next.scale)
            if layout?.list !== next.list {
                let ink = next.ink(scene: scene, margin: margin)
                renderer.setInk(ink)
                text = ink == nil ? next.drawContent(scene: scene, margin: margin) : nil
                layout = next
            }
            // 先在很久以前画一次，让“出现”的动作演完
            if count == 0 { _ = renderer.draw(next.list, scene: scene, scale: next.scale, elapsed: time - 60) }
            let begin = CACurrentMediaTime()
            guard let image = renderer.draw(next.list, scene: scene, scale: next.scale, elapsed: time) else { throw ThemeWorkshop.Failure("这一帧画不出来") }
            if count > 0 { cost += CACurrentMediaTime() - begin }     // 第一帧要准备画布，不算
            count += 1
            return Frame(layout: next, back: image, text: text, margin: margin)
        }

        var milliseconds: Double? { count > 1 ? cost / Double(count - 1) * 1000 : nil }
    }

    // MARK: 拼图

    private struct Tile { let board: PixelBoard; let title: String }

    private func tile(_ f: Frame, _ title: String, _ color: NSColor, extent: CGRect? = nil) -> Tile {
        let e = (extent ?? f.extent(f.layout.scale)).integral
        let board = PixelBoard(width: Int(e.width), height: Int(e.height), color: color)
        f.draw(on: board, x: Int(-e.minX), y: Int(-e.minY))
        return Tile(board: board, title: title)
    }

    /// 画好的拼图，以及量出来的尺寸、对比度和耗时
    func picture(_ view: View, words: [String] = Self.words, background: NSColor? = nil, times: [Int]? = nil, event: Event? = nil) throws -> (image: CGImage, notes: [String]) {
        guard (view == .event) == (event != nil) else { throw ThemeWorkshop.Failure("view 为 event 时必须指定 event，其他模式不接受 event") }
        let main = background ?? Self.dark, scale: CGFloat = 2
        var rows: [[Tile]] = [], notes: [String] = []
        func still(_ words: [String], _ i: Int, pinyin: String? = nil, _ scale: CGFloat = 2) throws -> Frame {
            try Reel(scene).show(layout(words, i, pinyin: pinyin, scale: scale), at: Self.start)
        }
        if view == .sheet || view == .still {
            let f = try still(words, 0)
            rows.append([tile(f, background == nil ? "静止，深色窗口上" : "静止，指定背景色", main), tile(f, "静止，浅色窗口上", Self.light)])
            notes += try measure(words)
        }
        if view == .sheet || view == .switch, words.count > 1 {
            let to = min(2, words.count - 1), a = try layout(words, 0, scale: scale), b = try layout(words, to, scale: scale)
            let reel = Reel(scene), marks = times ?? [0, 60, 120, 240, 480, 1000]
            var last = try reel.show(a, at: Self.start), shots: [Tile] = []
            let extent = last.extent(scale)
            let ticks = Set(stride(from: 0, through: marks.last!, by: 20)).union(marks)
            for ms in ticks.sorted() {
                last = try autoreleasepool { try reel.show(b, at: Self.start + 0.02 + Double(ms) / 1000) }
                if marks.contains(ms) { shots.append(tile(last, ms == 0 ? "从第 1 个换到第 \(to + 1) 个：刚换" : "换选后 \(ms) 毫秒", main, extent: extent)) }
            }
            rows += stride(from: 0, to: shots.count, by: 2).map { Array(shots[$0..<min($0 + 2, shots.count)]) }
            if turns && times == nil { rows += try rests(words, main) }
            if let ms = reel.milliseconds { notes.append(String(format: "一帧平均 %.1f 毫秒", ms) + (ms > 8 ? "，偏慢，减少会动的发光模型或缩小光晕" : "")) }
        }
        if let event {
            let l = try layout(words, 0, scale: scale), reel = Reel(scene)
            _ = try reel.show(l, at: Self.start)
            reel.play(event)
            let marks = times ?? [0, 60, 120, 240, 480, 1000]
            var shots: [Tile] = []
            for ms in Set(stride(from: 0, through: marks.last!, by: 20)).union(marks).sorted() {
                let frame = try autoreleasepool { try reel.show(l, at: Self.start + 0.02 + Double(ms) / 1000) }
                if marks.contains(ms) { shots.append(tile(frame, "\(event.cue.title)后 \(ms) 毫秒", main)) }
            }
            rows += stride(from: 0, to: shots.count, by: 2).map { Array(shots[$0..<min($0 + 2, shots.count)]) }
        }
        if view == .sheet || view == .idle {
            if scene.animated {
                let l = try layout(words, 0, scale: scale), reel = Reel(scene)
                let marks = times ?? [0, 700, 1500, 3000]
                var shots: [Tile] = []
                let ticks = times == nil ? marks : Set(stride(from: 0, through: marks.last!, by: 20)).union(marks).sorted()
                for ms in ticks {
                    let frame = try autoreleasepool { try reel.show(l, at: Self.start + Double(ms) / 1000) }
                    if marks.contains(ms) { shots.append(tile(frame, "待机 \(ms) 毫秒", main)) }
                }
                rows += stride(from: 0, to: shots.count, by: 2).map { Array(shots[$0..<min($0 + 2, shots.count)]) }
            } else { notes.append("不操作时没有动画") }
        }
        if view == .states {
            if machines.isEmpty { notes.append("没有部件写了 states") }
            let l = try layout(words, 0, scale: scale)
            for m in machines {
                var shots: [Tile] = []
                for (i, name) in m.states.enumerated() {
                    let reel = Reel(scene)
                    reel.hold(m.part, i)
                    shots.append(tile(try reel.show(l, at: Self.start), "\(m.name)：\(name)", main))
                }
                rows += stride(from: 0, to: shots.count, by: 2).map { Array(shots[$0..<min($0 + 2, shots.count)]) }
            }
        }
        if view == .sheet {
            rows.append([tile(try still(["一", "二"], 1), "只有两个单字", main), tile(try still(["这是一个相当长的候选句子", "短"], 0), "长候选", main)])
            rows.append([tile(try still(["是", "时间", "事", "实现", "十", "使", "世界", "试试", "式"], 3, pinyin: "shi"), "九个候选，带拼音行", main)])
        }
        if view == .sheet || view == .detail {
            let f = try still(words, 0, 5), e = f.extent(5)
            let near = CGRect(x: e.minX, y: e.minY, width: min(e.width, 300 * 5), height: e.height)
            rows.append([tile(f, "放大 2.5 倍看细节", main, extent: near)])
        }
        guard !rows.isEmpty else { throw ThemeWorkshop.Failure(notes.first ?? "换选预览至少需要两个候选") }
        guard let image = arrange(rows).image.flatMap({ Self.fit($0, width: 2000) }) else { throw ThemeWorkshop.Failure("图拼不出来") }
        return (image, notes)
    }

    private func arrange(_ rows: [[Tile]]) -> PixelBoard {
        let gap = 24, title = 40
        let width = rows.map { r in r.reduce(gap) { $0 + $1.board.width + gap } }.max() ?? 100
        let height = rows.reduce(gap) { $0 + title + ($1.map(\.board.height).max() ?? 0) + gap }
        let out = PixelBoard(width: width, height: height, color: NSColor(white: 0.24, alpha: 1))
        var y = gap
        for row in rows {
            var x = gap
            for t in row {
                out.write(t.title, x: x, y: y, size: 24)
                out.blend(t.board, x: x, y: y + title)
                x += t.board.width + gap
            }
            y += title + (row.map(\.board.height).max() ?? 0) + gap
        }
        return out
    }

    /// 太宽的图缩小，模型看图也有大小上限
    private static func fit(_ image: CGImage, width: Int) -> CGImage? {
        guard image.width > width else { return image }
        let h = image.height * width / image.width
        let ctx = CGContext(data: nil, width: width, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
                            bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        ctx?.interpolationQuality = .high
        ctx?.draw(image, in: CGRect(x: 0, y: 0, width: width, height: h))
        return ctx?.makeImage()
    }

    // MARK: 量一量

    /// 接着换选几次，每次等模型停稳再画。转的角度不合适时，停下来是歪的
    private func rests(_ words: [String], _ color: NSColor) throws -> [[Tile]] {
        let reel = Reel(scene), first = try reel.show(layout(words, 0, scale: 2), at: Self.start), extent = first.extent(2)
        let shots = try (1...4).map { n in
            let l = try layout(words, n % words.count, scale: 2), from = Self.start + Double(n)
            var last = try reel.show(l, at: from)
            for k in 1...9 { last = try reel.show(l, at: from + Double(k) / 10) }
            return tile(last, "连续换选 \(n) 次后停稳", color, extent: extent)
        }
        return [Array(shots[0..<2]), Array(shots[2..<4])]
    }

    /// 分开量的几种，低于 faint 时偏淡，低于 lost 时看不清。序号和标记本来就该比文字淡，只在快和底板分不开时提醒
    private static let kinds: [(node: TextNode, name: String, faint: Double, lost: Double)] = [(.text, "文字", 4.5, 3), (.label, "序号", 2, 2), (.marker, "AI 标记", 2, 2)]

    /// 文字、序号和 AI 标记各自看不看得清、上下多出多少。只看画出来的像素，发光、渐变和泡在液体里的文字都算得准
    private func measure(_ words: [String]) throws -> [String] {
        // 标记在第 2 个候选上，要选中它才量得到选中时的样子
        let shots = try (words.count > 1 ? [0, 1] : [0]).map { i in
            let l = try layout(words, i, scale: 2)
            return (l, try Reel(straight).show(l, at: Self.start), l.ink(scene: scene, margin: Int(24 * l.scale)))
        }
        let (l, f, _) = shots[0], w = Int(l.size.width), h = Int(l.size.height)
        var out: [String] = []
        for (name, color) in [("深色", Self.dark), ("浅色", Self.light)] {
            var parts: [String] = [], faint: [String] = []
            for selected in [true, false] {
                var found: [String] = []
                for kind in Self.kinds {
                    let values = shots.flatMap { l, f, ink -> [Double] in
                        let full = PixelBoard(width: Int(l.size.width), height: Int(l.size.height), color: color)
                        f.draw(on: full, x: 0, y: 0)
                        return l.texts.filter { $0.node == kind.node && $0.selected == selected }.compactMap { contrast($0, l, f, ink, full) }
                    }
                    guard let v = values.min() else { continue }
                    found.append(String(format: "%@ %.1f", kind.name, v))
                    if v < kind.faint { faint.append((selected ? "选中的" : "没选中的") + kind.name + (v < kind.lost ? "看不清" : "偏淡")) }
                }
                if !found.isEmpty { parts.append((selected ? "选中 " : "没选中 ") + found.joined(separator: "、")) }
            }
            out.append("\(name)窗口上的对比度：" + parts.joined(separator: "；") + (faint.isEmpty ? "" : "。" + faint.joined(separator: "，")))
        }
        if bends { out.append("玻璃折弯了靠边的文字，对比度按不折弯时量。认不认得清要看图，不清楚就调低 bend") }
        let up = max(0, -f.back.solid.minY), down = max(0, f.back.solid.maxY - l.size.height)
        out.append("候选框 \(w / 2) × \(h / 2) pt" + (up + down > 0 ? "，装置在上面多出 \(Int(up / 2)) pt，下面多出 \(Int(down / 2)) pt" : ""))
        if (up + down) > l.size.height { out.append("上下多出的部分比候选框还高，会占用正在打的字旁边的位置") }
        if f.back.clipped { out.append("光晕太大，外圈被裁掉了") }
        return out
    }

    /// 一段文字和紧挨着笔画的地方差多少，字后面的发光也算进去。画不出笔画时为 nil
    private func contrast(_ t: CandidateLayout.Text, _ l: CandidateLayout, _ f: Frame, _ ink: SceneRenderer.Ink?, _ full: PixelBoard) -> Double? {
        guard let bytes = ink.map({ t.selected ? $0.wet : $0.dry }) ?? (f.text?.dataProvider?.data as Data?), let stride = ink?.stride ?? f.text?.bytesPerRow else { return nil }
        let up = scene.lift(selected: t.selected, scale: l.scale), box = CGRect(x: t.rect.minX, y: t.rect.minY - up, width: t.rect.width, height: t.rect.height)
        let xs = max(3, Int(box.minX))..<max(3, min(full.width - 3, Int(box.maxX))), ys = max(3, Int(box.minY))..<max(3, min(full.height - 3, Int(box.maxY)))
        func alpha(_ x: Int, _ y: Int) -> Int { Int(bytes[(y + f.margin) * stride + (x + f.margin) * 4 + 3]) }
        // 笔画按这一段里最实的地方算：半透明的颜色和很细的标记没有完全不透明的像素
        let most = ys.lazy.flatMap { y in xs.lazy.map { alpha($0, y) } }.max() ?? 0
        guard most > 25 else { return nil }
        func solid(_ x: Int, _ y: Int) -> Bool { alpha(x, y) * 10 > most * 9 }
        var text = 0.0, n = 0.0, near = 0.0, m = 0.0
        for y in ys {
            for x in xs where solid(x, y) {
                text += full.luminance(x: x, y: y); n += 1
                for (dx, dy) in [(-3, 0), (3, 0), (0, -3), (0, 3)] where !solid(x + dx, y + dy) { near += full.luminance(x: x + dx, y: y + dy); m += 1 }
            }
        }
        guard n > 0, m > 0 else { return nil }
        return (max(text / n, near / m) + 0.05) / (min(text / n, near / m) + 0.05)
    }

    // MARK: 动画

    /// 依次交出每一帧。候选轮流选中，每秒 AnimationWriter.fps 帧，快慢见 pace
    func frames(_ words: [String], background: NSColor? = nil, _ take: (PixelBoard, _ total: Int) throws -> Void) throws {
        let (hold, rounds) = pace(words.count), n = hold * words.count * rounds
        let layouts = try words.indices.map { try layout(words, $0, scale: 2) }, reel = Reel(scene)
        var extent: CGRect?
        for k in 0..<(2 * n) {     // 先空转一圈，第一帧接得上最后一帧
            try autoreleasepool {
                let f = try reel.show(layouts[k % n / hold % words.count], at: Self.start + Double(k) / Double(AnimationWriter.fps))
                if k < n { extent = extent.map { $0.union(f.extent(2)) } ?? f.extent(2) } else { try take(tile(f, "", background ?? Self.dark, extent: extent).board, n) }
            }
        }
    }

    static func png(_ image: CGImage) -> Data? {
        let data = NSMutableData()
        guard let dest = CGImageDestinationCreateWithData(data, UTType.png.identifier as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(dest, image, nil)
        return CGImageDestinationFinalize(dest) ? data as Data : nil
    }
}
