import AppKit

/// 候选框背景图与挂件：旧外观文件兼容、文件名限制、挂件位置、APNG 读写
enum SkinChecks {
    private struct Failure: LocalizedError {
        let detail: String
        var errorDescription: String? { "skin: \(detail)" }
    }

    private static func check(_ condition: Bool, _ detail: String) throws {
        if !condition { throw Failure(detail: detail) }
    }

    /// AI 标志的偏移只作用在标志上：前一个字符加字距，标志本身移基线
    private static func checkBadgeOffsets() throws {
        let font = NSFont.systemFont(ofSize: 13)
        // 放大标志：字号变大，基线下移，标志中心高度不变
        let big = BadgeGlyph.attributed(" ◇", font: font, color: .black, scale: 1.5)
        let bigFont = big.attribute(.font, at: 1, effectiveRange: nil) as? NSFont
        let lift = big.attribute(.baselineOffset, at: 1, effectiveRange: nil) as? CGFloat ?? 0
        let centre = { (f: NSFont) in BadgeGlyph.diamondBox(font: f).midY }
        try check(bigFont?.pointSize == 19.5 && abs(centre(bigFont!) + lift - centre(font)) < 0.01,
                  "Scaled badge keeps its centre")
        let bigMerged = BadgeGlyph.attributed(" ❖ ◇", font: font, color: .black, scale: 1.5)
        let att = bigMerged.attribute(.attachment, at: 1, effectiveRange: nil) as? NSTextAttachment
        try check((att?.bounds.width ?? 0) > BadgeGlyph.diamondBox(font: font).width, "Merged badge scales too")
        // 文字的平移：收进范围，0 不写进文件
        let shifted = try JSONDecoder().decode(AppearanceSettings.self, from: Data(#"{"labelOffsetX":3,"textOffsetY":99,"commentOffsetX":0}"#.utf8)).clamped()
        try check(shifted.labelOffsetX == 3 && shifted.textOffsetY == 20 && shifted.commentOffsetX == nil && shifted.labelOffsetY == nil,
                  "text offsets are clamped and sparse")
        let own = try JSONDecoder().decode(AppearanceSettings.self, from: Data(##"{"commentFontSize":3,"labelSpacing":-1,"panelPaddingLeft":0,"badgeStroke":1,"highlightHeight":0,"panelMaxWidth":10,"markerColorHex":"","highlightLabelColorHex":"#112233"}"##.utf8)).clamped()
        try check(own.commentFontSize == 8 && own.labelSpacing == nil && own.panelPaddingLeft == 0 && own.badgeStroke == nil && own.highlightHeight == nil
                  && own.panelMaxWidth == 200 && own.markerColorHex == nil && own.highlightLabelColorHex == "#112233", "element styles follow until set")
        var swapped = AppearanceSettings()
        BasicStyle(own).apply(to: &swapped)
        try check(swapped.commentFontSize == 8 && swapped.panelPaddingLeft == 0 && swapped.highlightLabelColorHex == "#112233", "element styles belong to the basic style")
        // Windows 外观包里的键 Mac 都要认，读入再写出不丢；默认值不写出
        let windows = ##"{"renderTemplate":"pill","panelGradientEndHex":"#112233","panelGradientAngle":90,"highlightGradientEndHex":"#445566","highlightGradientAngle":45,"glassSheen":true,"lineSpacing":4,"preeditFontFamily":"A","preeditFontSize":12,"preeditFontWeight":500,"preeditColorHex":"#010203","preeditOffsetX":1,"preeditOffsetY":2,"preeditSpacing":3,"preeditPaddingX":5,"preeditHeight":20,"aiBadgeFontFamily":"B","aiBadgeFontSize":13,"aiBadgeFontWeight":600,"aiBadgeColorHex":"#040506","aiBadgeOffsetX":-1,"aiBadgeOffsetY":-2,"aiBadgeSpacing":6}"##
        let kept = try JSONDecoder().decode(AppearanceSettings.self, from: Data(windows.utf8)).clamped()
        var through = AppearanceSettings()
        BasicStyle(kept).apply(to: &through)
        let wanted = try JSONSerialization.jsonObject(with: Data(windows.utf8)) as? [String: Any] ?? [:]
        let written = try JSONSerialization.jsonObject(with: JSONEncoder().encode(through)) as? [String: Any] ?? [:]
        try check(wanted.count == 23 && wanted.allSatisfy { ($0.value as? NSObject) == (written[$0.key] as? NSObject) }, "Windows appearance keys survive")
        let plain = try JSONDecoder().decode(AppearanceSettings.self, from: Data(#"{"renderTemplate":"classic","panelGradientEndHex":"","panelGradientAngle":135,"highlightGradientAngle":0,"glassSheen":false,"aiBadgeColorHex":""}"#.utf8)).clamped()
        try check(plain == AppearanceSettings(), "default gradient and template stay sparse")
        let moved = BadgeGlyph.attributed(" 注 ◇", font: font, color: .black, offset: CGPoint(x: 3, y: -2))
        let ns = moved.string as NSString
        let at = ns.range(of: "\u{FFFC}").location
        try check(moved.attribute(.kern, at: at - 1, effectiveRange: nil) as? CGFloat == 3
                  && moved.attribute(.kern, at: 1, effectiveRange: nil) == nil, "Badge gap moves only before the badge")
        try check(moved.attribute(.baselineOffset, at: at, effectiveRange: nil) as? CGFloat == -2
                  && moved.attribute(.baselineOffset, at: 1, effectiveRange: nil) == nil, "Only the badge moves vertically")
        let mergedMoved = BadgeGlyph.attributed(" ❖ ◇", font: font, color: .black, offset: CGPoint(x: 0, y: 1))
        try check(mergedMoved.attribute(.baselineOffset, at: mergedMoved.length - 1, effectiveRange: nil) as? CGFloat == 1,
                  "Merged badge moves too")
    }

    /// 只设一边时，描边不沿圆角跑到相邻的边上；对照 Windows 的 TestPanelBorderPerSide
    private static func checkBorderPerSide() throws {
        func draw(radius: CGFloat, scale: CGFloat = 1, _ set: (inout AppearanceSettings) -> Void) -> [UInt8] {
            var s = AppearanceSettings()
            set(&s)
            var px = [UInt8](repeating: 0, count: 200 * 60)
            px.withUnsafeMutableBytes { buf in
                let ctx = CGContext(data: buf.baseAddress, width: 200, height: 60, bitsPerComponent: 8, bytesPerRow: 200,
                                    space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)!
                ctx.translateBy(x: 0, y: 60)     // 内存第一行是上边
                ctx.scaleBy(x: scale, y: -scale)
                ctx.setFillColor(gray: 1, alpha: 1)
                if let path = PanelBorder.path(size: CGSize(width: 200 / scale, height: 60 / scale), radius: radius, insets: s, flipped: true) {
                    ctx.addPath(path)
                    ctx.fillPath(using: .evenOdd)
                }
            }
            return px
        }
        func maxIn(_ a: [UInt8], _ x0: Int, _ y0: Int, _ x1: Int, _ y1: Int) -> UInt8 {
            var m: UInt8 = 0
            for y in y0..<y1 { for x in x0..<x1 { m = max(m, a[y * 200 + x]) } }
            return m
        }
        func side(_ t: Double, _ r: Double, _ b: Double, _ l: Double) -> (inout AppearanceSettings) -> Void {
            { $0.borderPerSide = true; ($0.borderTop, $0.borderRight, $0.borderBottom, $0.borderLeft) = (t, r, b, l) }
        }
        for radius in [0.0, 6, 16] {
            for scale in [1.0, 1.25, 2] {
                let reach = Int((max(radius, 4) * scale).rounded(.up)), note = "radius \(radius), scale \(scale)"
                var a = draw(radius: radius, scale: scale, side(0, 0, 0, 4))
                try check(a[30 * 200 + 1] == 255 && maxIn(a, reach + 1, 0, 200, 60) <= 2, "left border only, \(note)")
                a = draw(radius: radius, scale: scale, side(0, 4, 0, 0))
                try check(a[30 * 200 + 198] == 255 && maxIn(a, 0, 0, 199 - reach, 60) <= 2, "right border only, \(note)")
                a = draw(radius: radius, scale: scale, side(4, 0, 0, 0))
                try check(a[200 + 100] == 255 && maxIn(a, 0, reach + 1, 200, 60) <= 2, "top border only, \(note)")
                a = draw(radius: radius, scale: scale, side(0, 0, 4, 0))
                try check(a[58 * 200 + 100] == 255 && maxIn(a, 0, 0, 200, 59 - reach) <= 2, "bottom border only, \(note)")
            }
        }
        // 相邻两条边在拐角处相连，对角不受影响；四边一样粗时与统一设置相同
        var a = draw(radius: 10, side(3, 0, 0, 3))
        try check(a[4 * 200 + 4] > 200 && maxIn(a, 180, 40, 200, 60) <= 2, "adjacent borders join")
        a = draw(radius: 8, side(2, 2, 2, 2))
        try check(a == draw(radius: 8) { $0.borderWidth = 2 } && a[200 + 100] == 255 && a[30 * 200 + 198] == 255
                  && maxIn(a, 9, 9, 191, 51) == 0, "equal sides match the uniform border")
    }

    /// 翻页箭头的样式独立于序号；旧外观没有这些键，颜色取序号的
    private static func checkPagerFields() throws {
        func load(_ json: String) throws -> AppearanceSettings { try JSONDecoder().decode(AppearanceSettings.self, from: Data(json.utf8)).clamped() }
        var s = try load(##"{"labelColorHex":"#123456","otherBasicStyle":{"labelColorHex":"#654321"}}"##)
        try check(s.pagerColorHex == "#123456" && s.otherBasicStyle?.pagerColorHex == "#654321" && s.pagerFontSize == 14
                  && s.pagerFontWeight == 500 && s.pagerSpacing == 2, "old appearances keep their arrows")
        s.labelColorHex = "#FFFFFF"; s.pagerFontSize = 20; s.pagerFontWeight = 700; s.pagerSpacing = 8
        let back = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(s))
        try check(back == s && back.pagerColorHex == "#123456", "arrow style is separate from labels")
        let wild = try load(#"{"pagerFontSize":99,"pagerFontWeight":0,"pagerSpacing":-4}"#)
        try check(wild.pagerFontSize == 28 && wild.pagerFontWeight == 100 && wild.pagerSpacing == 0, "arrow style is clamped")
    }

    /// 场景字段：默认不用场景；旧键兜底；越界收回；往返不丢；开关装饰时跟着基础样式走
    private static func checkSceneFields() throws {
        func load(_ json: String) throws -> AppearanceSettings { try JSONDecoder().decode(AppearanceSettings.self, from: Data(json.utf8)).clamped() }
        var s = try load("{}")
        try check(s.sceneTheme.isEmpty && !s.sceneCustomColors && s.sceneLight == 1 && s.sceneShadow == 1 && s.sceneSpeed == 1, "scene defaults")
        try check(load(#"{"experimentalShader":"crystal"}"#).sceneTheme == "crystal", "legacy scene key")
        try check(load(#"{"experimentalShader":"crystal","sceneTheme":"paper_light"}"#).sceneTheme == "paper_light", "new scene key wins")
        try check(load(#"{"sceneTheme":"../x"}"#).sceneTheme.isEmpty && load(#"{"sceneLight":9,"sceneSpeed":-1}"#).sceneLight == 2
                  && load(#"{"sceneSpeed":-1}"#).sceneSpeed == 0, "scene values are clamped")
        s.sceneTheme = "crystal"; s.sceneCustomColors = true; s.sceneLight = 0.5
        try check(JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(s)) == s, "scene fields survive save")
        s.setDecorations(true)
        s.sceneTheme = ""
        s.setDecorations(false)
        try check(s.sceneTheme == "crystal" && s.sceneLight == 0.5, "each decoration state keeps its scene")
    }

    /// 开关个性装饰时，开、关两种状态各记一套基础样式
    private static func checkBasicStyles() throws {
        var s = AppearanceSettings()
        s.panelBackgroundHex = "#111111"
        s.setDecorations(true)
        try check(s.decorationsEnabled && s.panelBackgroundHex == "#111111", "first enable keeps current style")
        s.panelBackgroundHex = "#222222"; s.fontSize = 20; s.shadowMode = PanelShadowMode.custom.rawValue; s.badgeOffsetY = 2
        s.setDecorations(false)
        try check(s.panelBackgroundHex == "#111111" && s.fontSize == 17 && s.shadowMode == "system" && s.badgeOffsetY == 0,
                  "disable restores plain style")
        let saved = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(s))
        try check(saved == s && saved.otherBasicStyle?.panelBackgroundHex == "#222222", "other style survives save")
        s.setDecorations(true)
        try check(s.panelBackgroundHex == "#222222" && s.fontSize == 20 && s.shadowMode == "custom" && s.badgeOffsetY == 2,
                  "enable restores decorated style")
        var wild = AppearanceSettings()
        try check(wild.shadowMode == "system" && !wild.highlightShadow && wild.badgeOffsetX == 0, "shadow and badge defaults")
        wild.shadowMode = "bogus"; wild.shadowRadius = 99; wild.highlightShadowOffsetY = -99; wild.badgeOffsetX = -50
        wild.badgeScale = 9; wild.shadowSpread = -3
        let tamed = wild.clamped()
        try check(tamed.shadowMode == "system" && tamed.shadowRadius == 30 && tamed.highlightShadowOffsetY == -20
                  && tamed.badgeOffsetX == -8 && tamed.badgeScale == 2 && tamed.shadowSpread == 0,
                  "shadow and badge values are clamped")
        var fresh = AppearanceSettings()
        fresh.decorationsEnabled = true; fresh.panelBackgroundHex = "#333333"
        fresh.setDecorations(false)
        try check(fresh.panelBackgroundHex == AppearanceSettings.suzuDefault.panelBackgroundHex, "no backup falls back to Suzu default")
        var theme = AppearanceSettings()
        theme.decorationsEnabled = true; theme.panelBackgroundHex = "#444444"
        theme.otherBasicStyle = BasicStyle(.darkMinimal)
        var plain = AppearanceSettings(); plain.panelBackgroundHex = "#555555"
        var imported = theme.adoptingOtherStyle(from: plain)
        try check(imported.otherBasicStyle?.panelBackgroundHex == "#555555", "import keeps local plain style")
        imported.setDecorations(false)
        try check(imported.panelBackgroundHex == "#555555", "disable after import restores local style")
    }

    /// 挂件水平翻转：左红右蓝的 2×1 图翻转后变成左蓝右红，帧数和停留时间不变
    private static func checkWidgetFlip() throws {
        let ctx = CGContext(data: nil, width: 2, height: 1, bitsPerComponent: 8, bytesPerRow: 0,
                            space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        ctx.setFillColor(red: 1, green: 0, blue: 0, alpha: 1); ctx.fill(CGRect(x: 0, y: 0, width: 1, height: 1))
        ctx.setFillColor(red: 0, green: 0, blue: 1, alpha: 1); ctx.fill(CGRect(x: 1, y: 0, width: 1, height: 1))
        let img = ctx.makeImage()!
        let flipped = SkinAnimation(frames: [img, img], delays: [0.1, 0.2]).flippedHorizontally()
        func pixel(_ image: CGImage, _ x: Int) -> (UInt8, UInt8) {
            let c = CGContext(data: nil, width: 2, height: 1, bitsPerComponent: 8, bytesPerRow: 8,
                              space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
            c.draw(image, in: CGRect(x: 0, y: 0, width: 2, height: 1))
            let p = c.data!.assumingMemoryBound(to: UInt8.self)
            return (p[x * 4], p[x * 4 + 2])
        }
        let left = pixel(flipped.frames[0], 0), right = pixel(flipped.frames[0], 1)
        try check(left.0 < 20 && left.1 > 235 && right.0 > 235 && right.1 < 20, "widget flip mirrors pixels")
        try check(flipped.frames.count == 2 && flipped.delays == [0.1, 0.2], "widget flip keeps frames and timing")
    }

    /// 分块边框参数宽松读取：一块缺字段或类型不对只影响这一块的这个字段，不是对象的条目跳过，完整的往返不变
    private static func checkLooseFrameParts() throws {
        let json = ##"""
        {"frameScale": 0.75, "frameEdge": "stretch", "framePixelated": false, "frameRemoveBackground": true, "frameRestorePixels": false,
         "framePieces": {"top": "t.png", "left": "l.png", "bottom": "b.png"},
         "frameParts": {
           "top": {"scale": 1.5, "x": 2, "y": -3, "edge": "tile", "pixelated": false, "removeBackground": false, "restorePixels": true},
           "left": {"scale": 1.25, "edge": "wave", "x": "oops"},
           "bottom": 7}}
        """##
        let a = try JSONDecoder().decode(AppearanceSettings.self, from: Data(json.utf8))
        let top = a.frameParts["top"], left = a.frameParts["left"]
        try check(top == FramePart(scale: 1.5, x: 2, y: -3, edge: .tile, pixelated: false, removeBackground: false, restorePixels: true),
                  "complete frame part kept as is")
        try check(left == FramePart(scale: 1.25, x: 0, y: 0, edge: .stretch, pixelated: false, removeBackground: true, restorePixels: false),
                  "incomplete frame part falls back per field")
        try check(a.frameParts["bottom"] == nil && a.frameParts.count == 2, "non-object frame part skipped")
        let round = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(a))
        try check(round.frameParts == a.frameParts, "frame parts round trip")
    }

    /// 字重：旧文件只有加粗开关时高亮按 600、序号跟文字；新字段往返不变、越界收进范围；与 Windows 外观包同名
    private static func checkFontWeights() throws {
        let old = try JSONDecoder().decode(AppearanceSettings.self, from: Data(##"{"boldHighlight": true}"##.utf8))
        try check(old.fontWeight == 400 && old.highlightWeight == 600 && old.labelWeight == 400, "old bold maps to 600")
        let json = ##"{"fontWeight": 350, "highlightFontWeight": 780, "labelFontWeight": 1200}"##
        let a = try JSONDecoder().decode(AppearanceSettings.self, from: Data(json.utf8)).clamped()
        try check(a.fontWeight == 350 && a.highlightWeight == 780 && a.labelWeight == 900, "weights read and clamped")
        let round = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(a))
        try check(round.highlightFontWeight == 780 && round.labelFontWeight == 900, "weights round trip")
        try check(AppearanceSettings.nsWeight(400) == .regular && AppearanceSettings.nsWeight(700) == .bold
                  && AppearanceSettings.nsWeight(650).rawValue > NSFont.Weight.semibold.rawValue
                  && AppearanceSettings.nsWeight(650).rawValue < NSFont.Weight.bold.rawValue, "css weight mapping")
        let heavy = AppearanceSettings().resolvedTextFont(weight: 800)
        let light = AppearanceSettings().resolvedTextFont(weight: 300)
        let w = { (f: NSFont) in (f.fontDescriptor.object(forKey: .traits) as? [NSFontDescriptor.TraitKey: Any])?[.weight] as? CGFloat ?? 0 }
        try check(w(heavy) > w(light), "system font follows weight")
    }

    static func run(in root: URL) throws {
        try checkFontWeights()
        // 旧版 appearance.json 没有图片字段：其他设置照常读出，图片字段取默认值
        let old = ##"{"fontSize": 20, "panelBackgroundHex": "#123456", "showPagination": false}"##
        let a = try JSONDecoder().decode(AppearanceSettings.self, from: Data(old.utf8))
        try check(a.fontSize == 20 && a.panelBackgroundHex == "#123456" && !a.showPagination, "old appearance keeps values")
        try check(a.widgetImage.isEmpty && a.widgetSize == 40 && a.widgetX == 8 && a.backgroundFit == "height", "old appearance gets skin defaults")
        try check(!AppearanceSettings().decorationsEnabled && !a.decorationsEnabled, "decorations off by default")
        try check(a.showCommentText && a.showModelBadge, "old appearance shows comment text and badges")
        var mine = AppearanceSettings()
        mine.showCommentText = false
        mine.showModelBadge = false
        let applied = AppearanceSettings.wechatDefault.adoptingOtherStyle(from: mine)
        try check(!applied.showCommentText && !applied.showModelBadge && !applied.showPagination,
                  "applying a theme keeps comment switches and takes the theme style")
        // 注释文字与 AI 标志分开开关
        try check(BadgeGlyph.visibleComment("shang ◇", text: true, badge: true) == "shang ◇", "Both on keeps the comment")
        try check(BadgeGlyph.visibleComment("shang ◇", text: false, badge: true) == "◇", "Text off keeps the badge")
        try check(BadgeGlyph.visibleComment("shang ◇", text: true, badge: false) == "shang", "Badge off keeps the text")
        try check(BadgeGlyph.visibleComment("❖ ◇\u{FE0E}", text: false, badge: true) == "❖◇\u{FE0E}", "Dim marker stays with badges")
        try check(BadgeGlyph.visibleComment("❖ ◇\u{FE0E}", text: true, badge: false) == nil, "Badge-only comment hides")
        try check(BadgeGlyph.visibleComment("shang ◇", text: false, badge: false) == nil, "Both off hides the comment")
        try check(BadgeGlyph.visibleComment("", text: true, badge: true) == nil, "Empty comment hides")
        try check(BadgeGlyph.visibleComment("shang ✦", text: true, badge: false, custom: ["✦"]) == "shang", "Custom badge is split off")
        try check(BadgeGlyph.visibleComment("shang ✦", text: false, badge: true, custom: ["✦"]) == "✦", "Custom badge stays with badges")
        let round = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(a))
        try check(round == a, "appearance round trip")
        var flippedSettings = a
        flippedSettings.widgetFlipped = true
        let flippedRound = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(flippedSettings))
        try check(!a.widgetFlipped && flippedRound.widgetFlipped, "widget flip defaults off and survives save")
        try checkWidgetFlip()
        try checkLooseFrameParts()
        try checkBasicStyles()
        try checkBadgeOffsets()

        // 图片边框的边：普通图片按整数段等分；像素画两端各铺完整的段；拉伸只有一段
        let even = SkinFrame.runs(span: 100, length: 30, edge: .tile, pixelated: false)
        try check(even.count == 3 && abs(even[2].start + even[2].length - 100) < 0.001, "round tiling fills the edge")
        let pix = SkinFrame.runs(span: 100, length: 24, edge: .tile, pixelated: true)
        try check(pix.first?.start == 0 && pix.contains { $0.start + $0.length == 100 } && pix.allSatisfy { $0.length == 24 },
                  "pixel tiles start whole at both ends")
        try check(SkinFrame.runs(span: 100, length: 24, edge: .stretch, pixelated: true).count == 1, "stretch is one run")

        // 颜色支持 #RRGGBBAA，不透明时仍写成六位
        let half = AppearanceSettings.nsColor(hex: "#11223380", fallback: .white)
        try check(abs(half.alphaComponent - 128.0 / 255) < 0.001 && AppearanceSettings.hexString(from: half) == "#11223380", "hex with alpha")
        try check(AppearanceSettings.hexString(from: AppearanceSettings.nsColor(hex: "#ABCDEF", fallback: .white)) == "#ABCDEF", "opaque hex stays six digits")

        // 边框：默认不画；四边分别设置时只在有粗细的边上有边框
        var b = AppearanceSettings()
        try check(PanelBorder.path(size: CGSize(width: 100, height: 40), radius: 6, insets: b, flipped: false) == nil, "no border by default")
        b.borderPerSide = true
        b.borderBottom = 2
        let path = try PanelBorder.path(size: CGSize(width: 100, height: 40), radius: 0, insets: b, flipped: false)
            ?? { throw Failure(detail: "per-side border missing") }()
        try check(path.contains(CGPoint(x: 50, y: 1), using: .evenOdd) && !path.contains(CGPoint(x: 50, y: 39), using: .evenOdd)
                  && !path.contains(CGPoint(x: 50, y: 20), using: .evenOdd), "bottom border only (AppKit y up)")
        var bar = AppearanceSettings()
        (bar.borderSegmented, bar.borderLeft, bar.borderSpanLeft) = (true, 3, 0.6)
        let left = PanelBorder.path(size: CGSize(width: 100, height: 40), radius: 0, insets: bar, flipped: false)!.boundingBox
        try check(abs(left.minX) < 0.01 && abs(left.width - 3) < 0.05 && abs(left.height - 24) < 0.5 && abs(left.midY - 20) < 0.05, "left bar")
        let flipped = PanelBorder.path(size: CGSize(width: 100, height: 40), radius: 0, insets: b, flipped: true)!
        try check(flipped.contains(CGPoint(x: 50, y: 39), using: .evenOdd), "bottom border in flipped coordinates")

        try checkBorderPerSide()
        try checkSceneFields()
        try checkPagerFields()

        // 按高度裁切：普通图缩到候选框高度、按对齐放；像素画整数倍放大；重复拼接和滚动铺满宽度
        var st = SkinBackground.Style(AppearanceSettings())
        let cbox = CGSize(width: 300, height: 40)
        try check(SkinBackground.strip(box: cbox, image: CGSize(width: 1200, height: 120), scale: 2, style: st)
                  == .init(tileW: 400, tileH: 40, firstX: 0, y: 0, count: 1), "crop by height, left aligned")
        st.align = 1
        try check(SkinBackground.strip(box: cbox, image: CGSize(width: 1200, height: 120), scale: 2, style: st)?.firstX == -100, "right aligned")
        st.pixelated = true
        let px = SkinBackground.strip(box: cbox, image: CGSize(width: 240, height: 30), scale: 2, style: st)!
        try check(px.tileH == 45 && px.tileW == 360 && px.y == -2.5, "pixel art integer scale \(px)")
        st = SkinBackground.Style(AppearanceSettings())
        st.repeats = true
        st.align = 0.5
        let rep = SkinBackground.strip(box: CGSize(width: 1000, height: 40), image: CGSize(width: 600, height: 120), scale: 2, style: st)!
        try check(rep.firstX <= 0 && rep.firstX + CGFloat(rep.count) * rep.tileW >= 1000
                  && (500 - 100 - rep.firstX).truncatingRemainder(dividingBy: rep.tileW) == 0, "repeat covers the width \(rep)")
        st.scroll = true
        let sc = SkinBackground.strip(box: CGSize(width: 1000, height: 40), image: CGSize(width: 600, height: 120), scale: 2, style: st)!
        try check(sc.firstX == 0 && CGFloat(sc.count) * sc.tileW >= 1000 + sc.tileW, "scroll has one spare tile")

        try check(SkinImages.url("../x.png", in: root) == nil && SkinImages.url("a/b.png", in: root) == nil
                  && SkinImages.url("", in: root) == nil && SkinImages.url(".hidden", in: root) == nil, "skin names stay inside skins/")
        try check(SkinImages.url("widget-1.png", in: root)?.lastPathComponent == "widget-1.png", "skin name resolves")

        let box = NSRect(x: 100, y: 200, width: 300, height: 40)
        let size = NSSize(width: 30, height: 20)
        try check(SkinImages.widgetFrame(box: box, size: size, anchor: 0, x: 8, y: 0)
                  == NSRect(x: 108, y: 240, width: 30, height: 20), "widget sits on the top edge, anchored left")
        try check(SkinImages.widgetFrame(box: NSRect(x: 100, y: 200, width: 500, height: 40), size: size, anchor: 0, x: 8, y: -5)
                  == NSRect(x: 108, y: 235, width: 30, height: 20), "widget does not move when the box widens")
        // 贴右端：候选框变宽，挂件跟着右端走
        try check(SkinImages.widgetFrame(box: box, size: size, anchor: 1, x: -8, y: 0).maxX == box.maxX - 8
                  && SkinImages.widgetFrame(box: box.insetBy(dx: -50, dy: 0), size: size, anchor: 1, x: -8, y: 0).maxX == box.maxX + 42,
                  "right anchor follows the right edge")
        // 拖到右三分之一自动贴右端，换算后位置不变
        let snap = SkinImages.snapWidget(minX: 250, width: 30, boxWidth: 300)
        try check(snap.anchor == 1 && snap.x == -20, "snap to right \(snap)")
        try check(SkinImages.snapWidget(minX: 10, width: 30, boxWidth: 300).anchor == 0
                  && SkinImages.snapWidget(minX: 140, width: 30, boxWidth: 300) == (0.5, 5), "snap left and middle")

        // 三帧动图存成 APNG 再读回：帧数、尺寸与停留时间不变
        var frames: [CGImage] = []
        for i in 0..<3 {
            let ctx = CGContext(data: nil, width: 6, height: 4, bitsPerComponent: 8, bytesPerRow: 24,
                                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
            ctx.setFillColor(CGColor(srgbRed: CGFloat(i) / 2, green: 0.5, blue: 0.2, alpha: 1))
            ctx.fill(CGRect(x: 0, y: 0, width: 6, height: 4))
            frames.append(ctx.makeImage()!)
        }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let url = root.appendingPathComponent("anim.png")
        try SkinImages.writePNG(SkinAnimation(frames: frames, delays: [0.05, 0.2, 0.1]), to: url)
        let dir = SkinImages.directory(in: root)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try FileManager.default.copyItem(at: url, to: dir.appendingPathComponent("anim.png"))
        let legacy = #"{"backgroundImage":"anim.png","widgetImage":"anim.png","frameMode":"pieces","framePieces":{"top":"anim.png"}}"#
        var decorated = try JSONDecoder().decode(AppearanceSettings.self, from: Data(legacy.utf8))
        try check(decorated.decorationsEnabled, "preserve visible decorations on upgrade")
        decorated.decorationsEnabled = false
        try decorated.save(to: root)
        var restored = AppearanceSettings.load(from: root)
        let hidden = SkinImages.decorations(restored, in: root)
        try check(!restored.decorationsEnabled && hidden.0 == nil && hidden.1 == nil && hidden.2.isEmpty,
                  "saved off overrides existing decorations")
        restored.decorationsEnabled = true
        let visible = SkinImages.decorations(restored, in: root)
        try check(visible.0 != nil && visible.1?.frames.count == 3 && visible.2[.top] != nil, "restore all decorations")
        let back = try SkinImages.load(url).map { $0 } ?? { throw Failure(detail: "apng unreadable") }()
        try check(back.frames.count == 3 && back.pixelSize == CGSize(width: 6, height: 4), "apng frames")
        try check(zip(back.delays, [0.05, 0.2, 0.1]).allSatisfy { abs($0 - $1) < 0.011 }, "apng delays \(back.delays)")
        try check(SkinImages.load(url, maxFrames: 1)?.frames.count == 1, "first frame only")
        try checkFrameDecorations(frames[0])
        let layer = CALayer()
        SkinImages.apply(back, to: layer, pixelated: true)
        try check(layer.animation(forKey: "skin") != nil && layer.magnificationFilter == .nearest, "animated layer")
        SkinImages.apply(nil, to: layer, pixelated: false)
        try check(layer.animation(forKey: "skin") == nil && layer.contents == nil, "layer cleared")
    }

    private static func checkFrameDecorations(_ image: CGImage) throws {
        let old = #"{"frameMode":"pieces","framePieces":{"top":"snow.png","left":"side.png"},"frameScale":0.75,"frameEdge":"stretch","framePadding":true}"#
        var settings = try JSONDecoder().decode(AppearanceSettings.self, from: Data(old.utf8)).clamped()
        try check(settings.part(.top).scale == 0.75 && settings.part(.left).edge == .stretch, "legacy frame options")
        let box = CGRect(x: 12, y: 18, width: 200, height: 32)
        let pieces: SkinFrame.Pieces = [.top: image, .left: image]
        let before = SkinFrame.Style(settings)
        settings.frameParts["top"] = FramePart(scale: 2, x: 3, y: 4, pixelated: true)
        let after = SkinFrame.Style(settings)
        let canvas = after.canvas(pieces, box: box)
        try check(before.rect(.top, image: image, box: box).minY == box.maxY
                  && after.rect(.top, image: image, box: box) == CGRect(x: 15, y: 54, width: 200, height: 8)
                  && canvas.maxY == 62 && canvas.maxX == 215, "outward scaling and offset")
        try check(before.rect(.left, image: image, box: box) == after.rect(.left, image: image, box: box)
                  && SkinBackground.Style(settings) == SkinBackground.Style(AppearanceSettings()), "other pieces and background unchanged")
        let layer = CALayer()
        SkinFrame.layout(pieces, in: layer, box: box, style: after, screenScale: 2)
        let top = layer.sublayers?.first
        try check(top?.frame == CGRect(x: 15, y: 54, width: 200, height: 8)
                  && top?.sublayers?.first?.magnificationFilter == .nearest
                  && layer.sublayers?.last?.sublayers?.first?.magnificationFilter == .linear, "mixed frame filters")
        let decoded = try JSONDecoder().decode(AppearanceSettings.self, from: JSONEncoder().encode(settings))
        try check(decoded.clamped() == settings, "part options round trip")
        settings.frameMode = "whole"
        settings.frameScale = 1
        let whole = SkinFrame.Style(settings)
        let all = Dictionary(uniqueKeysWithValues: FramePiece.allCases.map { ($0, image) })
        try check(whole.canvas(all, box: box) == box.insetBy(dx: -6, dy: -4), "whole image surrounds box")
        for piece in FramePiece.allCases {
            let rect = whole.rect(piece, image: image, box: box)
            try check(rect.intersection(box).isEmpty, "decoration stays outside: \(piece)")
        }
    }
}
