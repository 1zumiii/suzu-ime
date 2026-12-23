import AppKit
import Foundation

enum SkinFit: String, CaseIterable, Sendable {
    case height, fill, fit, tile   // 按高度裁切（等比缩放到候选框高度，宽度按候选框裁切）、铺满、完整显示、平铺
}

enum SkinFrameMode: String, CaseIterable, Sendable {
    case whole, pieces   // 整张图切九宫格、八块分别导入
}

enum PanelShadowMode: String, CaseIterable, Sendable {
    case system, custom, none   // 系统阴影、自定义、无阴影
}

enum SkinFrameEdge: String, Codable, CaseIterable, Sendable {
    case tile, stretch   // 平铺、拉伸
}

/// 候选框的排版模板，rawValue 存进外观文件。顺序同 SuzuRenderBuildConfig.template_kind
enum CandidateTemplate: String, CaseIterable, Sendable {
    case classic, pill, cardGrid = "card_grid", minimalInline = "minimal_inline"

    var kind: UInt8 { UInt8(Self.allCases.firstIndex(of: self)!) }
}

/// 八块边框的位置，rawValue 存进外观文件
enum FramePiece: String, CaseIterable, Sendable {
    case topLeft, top, topRight, left, right, bottomLeft, bottom, bottomRight

    var isCorner: Bool { [.topLeft, .topRight, .bottomLeft, .bottomRight].contains(self) }
}

struct FramePart: Codable, Equatable, Sendable {
    var scale = 0.5
    var x = 0.0
    var y = 0.0    // 正值向上，与挂件一致
    var edge = SkinFrameEdge.stretch
    var pixelated = false
    var removeBackground = false
    var restorePixels = false

    static let offsetRange = -64.0...64.0
}

/// 宽松读取的一块边框参数：每个字段单独读，缺失或类型不对的为 nil，由外观按整体边框设置补齐。
/// 不是对象的条目 isObject 为 false，整块跳过（旧版用合成的 Decodable，一块缺字段整组 frameParts 都丢）
private struct LooseFramePart: Decodable {
    enum Key: String, CodingKey { case scale, x, y, edge, pixelated, removeBackground, restorePixels }
    var isObject = false
    var scale: Double?, x: Double?, y: Double?
    var edge: SkinFrameEdge?
    var pixelated: Bool?, removeBackground: Bool?, restorePixels: Bool?

    init(from decoder: Decoder) throws {
        guard let c = try? decoder.container(keyedBy: Key.self) else { return }
        isObject = true
        scale = try? c.decodeIfPresent(Double.self, forKey: .scale)
        x = try? c.decodeIfPresent(Double.self, forKey: .x)
        y = try? c.decodeIfPresent(Double.self, forKey: .y)
        edge = (try? c.decodeIfPresent(String.self, forKey: .edge)).flatMap { $0.flatMap(SkinFrameEdge.init(rawValue:)) }
        pixelated = try? c.decodeIfPresent(Bool.self, forKey: .pixelated)
        removeBackground = try? c.decodeIfPresent(Bool.self, forKey: .removeBackground)
        restorePixels = try? c.decodeIfPresent(Bool.self, forKey: .restorePixels)
    }
}

struct AppearanceSettings: Codable, Equatable, Sendable {
    static let changedNotification = Notification.Name("izumiii.suzu.inputmethod.Suzu.appearanceChanged")
    static let fileName = "appearance.json"

    // 字体：空字符串表示 macOS 系统默认字体（与鼠须管默认一致）
    var fontFamily: String = ""
    var fontSize: Double = 17
    var labelFontSize: Double = 12
    var boldHighlight: Bool = false
    // 字重，同 CSS font-weight：100～900，400 常规，700 粗体，落到字体实际有的最近一档。
    // 高亮词、序号取 0 表示跟随：高亮按旧开关 boldHighlight（开时至少 600），序号跟候选文字。
    // boldHighlight 照旧写出（高亮字重 ≥ 600 时为 true），旧版本还认它。键名与 Windows 外观包一致
    var fontWeight: Double = 400
    var highlightFontWeight: Double = 0
    var labelFontWeight: Double = 0

    // 配色（#RRGGBB）
    var panelBackgroundHex: String = "#FFFFFF"
    var highlightBackgroundHex: String = "#7E55B4"
    var textColorHex: String = "#424242"
    var highlightTextColorHex: String = "#FFFFFF"
    var labelColorHex: String = "#7A7A7A"
    var commentColorHex: String = "#999999"

    // 尺寸与布局
    var cornerRadius: Double = 7
    var itemHeight: Double = 25
    var itemPaddingX: Double = 12
    var itemSpacing: Double = 3
    var panelPaddingX: Double = 5
    var panelPaddingY: Double = 3
    var showPagination: Bool = true
    // 翻页箭头：颜色、大小、粗细、两个箭头的间距。旧外观没有 pagerColorHex，取序号颜色，样子不变
    var pagerColorHex: String = "#7A7A7A"
    var pagerFontSize: Double = 14
    var pagerFontWeight: Double = 500
    var pagerSpacing: Double = 2
    static let pagerSizeRange: ClosedRange<Double> = 8...28
    static let pagerSpacingRange: ClosedRange<Double> = 0...24
    // 候选注释：拼音等文字与 AI 标志（◇、◈、❖）分开开关。属于使用习惯，不随外观包切换（见 adoptingOtherStyle）
    var showCommentText: Bool = true
    var showModelBadge: Bool = true

    // 边框：默认统一粗细，打开 borderPerSide 后四条边各用各的粗细；粗细为 0 不画
    var borderColorHex: String = "#C8C8CC"
    var borderWidth: Double = 0
    var borderPerSide: Bool = false
    var borderTop: Double = 0
    var borderRight: Double = 0
    var borderBottom: Double = 0
    var borderLeft: Double = 0
    static let borderRange: ClosedRange<Double> = 0...8
    // 四边、四角分别设置的描边，以及选中框的描边，见 PanelBorder.swift。没用到时为 nil，不写进文件：旧外观的内容和指纹都不变
    var borderSegmented: Bool?
    var borderRoundCaps: Bool?
    var borderCornerTopLeft: Double?
    var borderCornerTopRight: Double?
    var borderCornerBottomRight: Double?
    var borderCornerBottomLeft: Double?
    var borderSpanTop: Double?
    var borderSpanRight: Double?
    var borderSpanBottom: Double?
    var borderSpanLeft: Double?
    var highlightBorderColorHex: String?
    var highlightBorderWidth: Double?
    var highlightBorderTop: Double?
    var highlightBorderRight: Double?
    var highlightBorderBottom: Double?
    var highlightBorderLeft: Double?
    var highlightBorderSegmented: Bool?
    var highlightBorderRoundCaps: Bool?
    var highlightBorderCornerTopLeft: Double?
    var highlightBorderCornerTopRight: Double?
    var highlightBorderCornerBottomRight: Double?
    var highlightBorderCornerBottomLeft: Double?
    var highlightBorderSpanTop: Double?
    var highlightBorderSpanRight: Double?
    var highlightBorderSpanBottom: Double?
    var highlightBorderSpanLeft: Double?

    // 阴影：system 用系统窗口阴影，custom 按下面的颜色、模糊和偏移自己画，none 不画。偏移的 y 为正时向下
    var shadowMode: String = PanelShadowMode.system.rawValue
    var shadowColorHex: String = "#00000059"
    var shadowRadius: Double = 8
    var shadowSpread: Double = 0          // 阴影比候选框四周大出多少
    var shadowOffsetX: Double = 0
    var shadowOffsetY: Double = 3
    // 选中候选的阴影，画在高亮底色下面
    var highlightShadow: Bool = false
    var highlightShadowColorHex: String = "#00000040"
    var highlightShadowRadius: Double = 3
    var highlightShadowSpread: Double = 0
    var highlightShadowOffsetX: Double = 0
    var highlightShadowOffsetY: Double = 1
    static let shadowRadiusRange: ClosedRange<Double> = 0...30
    static let shadowOffsetRange: ClosedRange<Double> = -20...20
    static let shadowSpreadRange: ClosedRange<Double> = 0...20

    // AI 标志（◇、❖）相对原位置的偏移：x 为正时离候选词更远，y 为正时向上
    var badgeOffsetX: Double = 0
    var badgeOffsetY: Double = 0
    var badgeScale: Double = 1            // 相对注释字号的倍数，缩放时标志中心高度不变
    static let badgeOffsetRange: ClosedRange<Double> = -8...8
    static let badgeScaleRange: ClosedRange<Double> = 0.5...2
    // 序号、候选文字、注释的平移，x 向右、y 向上为正，不影响候选框大小。没动过时为 nil，不写进文件
    var labelOffsetX: Double?
    var labelOffsetY: Double?
    var textOffsetX: Double?
    var textOffsetY: Double?
    var commentOffsetX: Double?
    var commentOffsetY: Double?
    // 其余的基础属性，与外观文件里的同名键一致。没动过时为 nil（跟随别处的值），不写进文件
    var highlightFontSize: Double?
    var commentFontSize: Double?
    var commentFontWeight: Double?
    var badgeStroke: Double?
    var badgeShiftX: Double?
    var pagerOffsetX: Double?
    var pagerOffsetY: Double?
    var labelSpacing: Double?
    var commentSpacing: Double?
    var panelPaddingTop: Double?
    var panelPaddingRight: Double?
    var panelPaddingBottom: Double?
    var panelPaddingLeft: Double?
    var itemPaddingLeft: Double?
    var itemPaddingRight: Double?
    var highlightCornerRadius: Double?
    var highlightHeight: Double?
    var panelMinWidth: Double?
    var panelMaxWidth: Double?
    var labelFontFamily: String?
    var commentFontFamily: String?
    var pagerFontFamily: String?
    var markerColorHex: String?
    var highlightLabelColorHex: String?
    var highlightCommentColorHex: String?
    var highlightMarkerColorHex: String?
    // 排版模板、渐变和玻璃高光。渐变从背景颜色到 GradientEnd，角度 0 向右、90 向下；没设结束颜色就是纯色
    var renderTemplate: String?
    var panelGradientEndHex: String?
    var panelGradientAngle: Double?
    var highlightGradientEndHex: String?
    var highlightGradientAngle: Double?
    var glassSheen: Bool?
    // Mac 用不到的设置：候选不换行，也没有拼音行和 AI 状态。读入后原样留着，外观包再带回 Windows 时不丢
    var lineSpacing: Double?
    var preeditFontSize: Double?
    var preeditFontWeight: Double?
    var preeditOffsetX: Double?
    var preeditOffsetY: Double?
    var preeditSpacing: Double?
    var preeditPaddingX: Double?
    var preeditHeight: Double?
    var aiBadgeFontSize: Double?
    var aiBadgeFontWeight: Double?
    var aiBadgeOffsetX: Double?
    var aiBadgeOffsetY: Double?
    var aiBadgeSpacing: Double?
    var preeditFontFamily: String?
    var preeditColorHex: String?
    var aiBadgeFontFamily: String?
    var aiBadgeColorHex: String?
    /// 标记的上下平移，写法与其他文字的偏移一致
    var badgeShiftY: Double? {
        get { badgeOffsetY == 0 ? nil : badgeOffsetY }
        set { badgeOffsetY = (newValue ?? 0).clamped(to: Self.badgeOffsetRange) }
    }
    static let textOffsetRange: ClosedRange<Double> = -20...20
    static let ownSizeRange: ClosedRange<Double> = 8...28
    static let ownSpacingRange: ClosedRange<Double> = 0...24
    static let ownPaddingRange: ClosedRange<Double> = 0...60
    static let highlightHeightRange: ClosedRange<Double> = 8...60
    static let panelMinWidthRange: ClosedRange<Double> = 40...800
    static let panelMaxWidthRange: ClosedRange<Double> = 200...1600
    static let badgeStrokeRange: ClosedRange<Double> = 0.5...3
    /// 底色较亮：玻璃高光换成浅色底的画法，与 Windows 一致
    var lightPanel: Bool {
        guard let c = Self.nsColor(hex: panelBackgroundHex, fallback: .white).usingColorSpace(.sRGB) else { return true }
        return 0.299 * c.redComponent + 0.587 * c.greenComponent + 0.114 * c.blueComponent > 0.6
    }
    static let gradientAngleRange: ClosedRange<Double> = -360...360
    static let panelGradientAngleDefault = 135.0

    // 场景主题：不含扩展名的文件名，空字符串为不用场景（见 SceneThemes.swift）。启用后背景图、描边和阴影由场景决定。
    // sceneCustomColors 打开时用上面的配色代替场景自己的颜色；其余三项是倍数，1 为主题原样。键名与 Windows 外观包一致
    var sceneTheme: String = ""
    var sceneCustomColors: Bool = false
    var sceneLight: Double = 1
    var sceneShadow: Double = 1
    var sceneSpeed: Double = 1
    static let sceneScaleRange: ClosedRange<Double> = 0...2

    /// 实际生效的四边粗细（上、右、下、左）
    var borderInsets: (top: Double, right: Double, bottom: Double, left: Double) {
        borderPerSide ? (borderTop, borderRight, borderBottom, borderLeft) : (borderWidth, borderWidth, borderWidth, borderWidth)
    }

    // 背景图片与小挂件：图片存在用户目录的 skins/ 下，这里只记文件名，空字符串表示不用（见 SkinImages.swift）
    var decorationsEnabled = false
    // 开关个性装饰时各用一套基础样式：这里存另一种状态下的那套，切换时互换（见 setDecorations）
    var otherBasicStyle: BasicStyle?
    var backgroundImage: String = ""
    var backgroundFit: String = SkinFit.height.rawValue
    // 图片原样不透明地画在底色之上，上面再盖一层蒙版压暗或提亮，蒙版不透明度为 0 时不盖
    var backgroundMaskHex: String = "#000000"
    var backgroundMaskOpacity: Double = 0
    var backgroundSource: String = ""          // 导入的原图，切换“还原像素画”时从它重新处理
    var backgroundRestorePixels: Bool = true
    var backgroundPixelated: Bool = false      // 处理结果是像素画：按整数倍、最近邻放大
    // 以下只对“按高度裁切”生效
    var backgroundAlign: Double = 0            // 0 左对齐，0.5 居中，1 右对齐
    var backgroundRepeat: Bool = false         // 候选框比图片宽时重复拼接，否则露出底色
    var backgroundScroll: Bool = false         // 缓慢向左滚动，首尾相接循环
    var backgroundScrollSpeed: Double = 12     // pt/s
    static let backgroundScrollSpeedRange: ClosedRange<Double> = 2...80

    // 图片边框：整张图按九宫格切开（frameSlice* 为切线，单位是处理后图片的像素），或者八块分别导入（framePieces）。
    // 装饰从候选框边缘向外延伸，不占候选框内边距。
    var frameMode: String = SkinFrameMode.whole.rawValue
    var frameImage: String = ""
    var frameSource: String = ""
    var frameRemoveBackground: Bool = false       // 边框素材多为透明底；整条实心的边会被误当成背景，默认关
    var frameRestorePixels: Bool = true
    var framePixelated: Bool = false
    var frameSliceTop: Double = 0
    var frameSliceRight: Double = 0
    var frameSliceBottom: Double = 0
    var frameSliceLeft: Double = 0
    var framePieces: [String: String] = [:]        // 位置 → 处理后的图片
    var framePieceSources: [String: String] = [:]  // 位置 → 原图
    var frameParts: [String: FramePart] = [:]

    func part(_ piece: FramePiece) -> FramePart {
        if frameMode == SkinFrameMode.pieces.rawValue {
            if let part = frameParts[piece.rawValue] { return part }
            if framePieces[piece.rawValue] == nil { return FramePart() }
        }
        return FramePart(scale: frameScale, edge: SkinFrameEdge(rawValue: frameEdge) ?? .tile,
                         pixelated: framePixelated, removeBackground: frameRemoveBackground,
                         restorePixels: frameRestorePixels)
    }

    var frameEdge: String = SkinFrameEdge.tile.rawValue
    var frameScale: Double = 2                     // 每个图片像素画成多少 pt
    var framePadding: Bool = true                  // 仅保留旧配置字段，装饰不参与候选框布局
    static let frameScaleRange: ClosedRange<Double> = 0.25...8

    var hasFrame: Bool {
        SkinFrameMode(rawValue: frameMode) == .pieces ? !framePieces.isEmpty : !frameImage.isEmpty
    }
    var widgetImage: String = ""          // 处理好的挂件（动图存成 APNG）
    var widgetSource: String = ""         // 导入的原图，改处理选项时从它重新处理
    var widgetRemoveBackground: Bool = true
    var widgetRestorePixels: Bool = true
    var widgetPixelated: Bool = false     // 处理结果是像素画：按最近邻放大
    var widgetSize: Double = 40           // 挂件高度（pt）
    var widgetFlipped: Bool = false       // 显示时水平翻转（不改图片文件）
    // 挂件贴靠候选框上边的左端、中点或右端（widgetAnchor 取 0、0.5、1）。候选框随候选变宽变窄时，挂件跟着贴靠的那一点走。
    // widgetX 是挂件同一位置（左边、中线或右边）离贴靠点的水平距离，widgetY 是挂件底边高出候选框上边的距离（负值往下）
    var widgetAnchor: Double = 0
    var widgetX: Double = 8
    var widgetY: Double = 0
    static let widgetXRange: ClosedRange<Double> = -600...600
    static let widgetYRange: ClosedRange<Double> = -160...160

    static let suzuDefault = AppearanceSettings()

    init() {}

    private enum LegacyKey: String, CodingKey { case experimentalShader }

    // 逐项读取，缺的键用默认值：新版本加了字段，旧的 appearance.json 照样能读，不会整份退回默认
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        func read<T: Decodable>(_ key: CodingKeys, _ value: inout T) {
            if let v = try? c.decodeIfPresent(T.self, forKey: key) { value = v }
        }
        read(.fontFamily, &fontFamily); read(.fontSize, &fontSize); read(.labelFontSize, &labelFontSize)
        read(.boldHighlight, &boldHighlight)
        read(.fontWeight, &fontWeight); read(.highlightFontWeight, &highlightFontWeight)
        read(.labelFontWeight, &labelFontWeight)
        read(.panelBackgroundHex, &panelBackgroundHex); read(.highlightBackgroundHex, &highlightBackgroundHex)
        read(.textColorHex, &textColorHex); read(.highlightTextColorHex, &highlightTextColorHex)
        read(.labelColorHex, &labelColorHex); read(.commentColorHex, &commentColorHex)
        read(.cornerRadius, &cornerRadius); read(.itemHeight, &itemHeight); read(.itemPaddingX, &itemPaddingX)
        read(.itemSpacing, &itemSpacing); read(.panelPaddingX, &panelPaddingX); read(.panelPaddingY, &panelPaddingY)
        read(.showPagination, &showPagination)
        pagerColorHex = labelColorHex
        read(.pagerColorHex, &pagerColorHex); read(.pagerFontSize, &pagerFontSize)
        read(.pagerFontWeight, &pagerFontWeight); read(.pagerSpacing, &pagerSpacing)
        read(.showCommentText, &showCommentText); read(.showModelBadge, &showModelBadge)
        read(.borderColorHex, &borderColorHex); read(.borderWidth, &borderWidth); read(.borderPerSide, &borderPerSide)
        read(.borderTop, &borderTop); read(.borderRight, &borderRight)
        read(.borderBottom, &borderBottom); read(.borderLeft, &borderLeft)
        read(.borderSegmented, &borderSegmented); read(.borderRoundCaps, &borderRoundCaps)
        read(.borderCornerTopLeft, &borderCornerTopLeft); read(.borderCornerTopRight, &borderCornerTopRight)
        read(.borderCornerBottomRight, &borderCornerBottomRight); read(.borderCornerBottomLeft, &borderCornerBottomLeft)
        read(.borderSpanTop, &borderSpanTop); read(.borderSpanRight, &borderSpanRight)
        read(.borderSpanBottom, &borderSpanBottom); read(.borderSpanLeft, &borderSpanLeft)
        read(.highlightBorderColorHex, &highlightBorderColorHex); read(.highlightBorderWidth, &highlightBorderWidth)
        read(.highlightBorderTop, &highlightBorderTop); read(.highlightBorderRight, &highlightBorderRight)
        read(.highlightBorderBottom, &highlightBorderBottom); read(.highlightBorderLeft, &highlightBorderLeft)
        read(.highlightBorderSegmented, &highlightBorderSegmented); read(.highlightBorderRoundCaps, &highlightBorderRoundCaps)
        read(.highlightBorderCornerTopLeft, &highlightBorderCornerTopLeft); read(.highlightBorderCornerTopRight, &highlightBorderCornerTopRight)
        read(.highlightBorderCornerBottomRight, &highlightBorderCornerBottomRight); read(.highlightBorderCornerBottomLeft, &highlightBorderCornerBottomLeft)
        read(.highlightBorderSpanTop, &highlightBorderSpanTop); read(.highlightBorderSpanRight, &highlightBorderSpanRight)
        read(.highlightBorderSpanBottom, &highlightBorderSpanBottom); read(.highlightBorderSpanLeft, &highlightBorderSpanLeft)
        read(.shadowMode, &shadowMode); read(.shadowColorHex, &shadowColorHex); read(.shadowRadius, &shadowRadius)
        read(.shadowOffsetX, &shadowOffsetX); read(.shadowOffsetY, &shadowOffsetY)
        read(.highlightShadow, &highlightShadow); read(.highlightShadowColorHex, &highlightShadowColorHex)
        read(.highlightShadowRadius, &highlightShadowRadius)
        read(.highlightShadowOffsetX, &highlightShadowOffsetX); read(.highlightShadowOffsetY, &highlightShadowOffsetY)
        read(.labelOffsetX, &labelOffsetX); read(.labelOffsetY, &labelOffsetY)
        read(.textOffsetX, &textOffsetX); read(.textOffsetY, &textOffsetY)
        read(.commentOffsetX, &commentOffsetX); read(.commentOffsetY, &commentOffsetY)
        read(.highlightFontSize, &highlightFontSize); read(.commentFontSize, &commentFontSize); read(.commentFontWeight, &commentFontWeight)
        read(.badgeStroke, &badgeStroke); read(.badgeShiftX, &badgeShiftX); read(.pagerOffsetX, &pagerOffsetX)
        read(.pagerOffsetY, &pagerOffsetY); read(.labelSpacing, &labelSpacing); read(.commentSpacing, &commentSpacing)
        read(.panelPaddingTop, &panelPaddingTop); read(.panelPaddingRight, &panelPaddingRight); read(.panelPaddingBottom, &panelPaddingBottom)
        read(.panelPaddingLeft, &panelPaddingLeft); read(.itemPaddingLeft, &itemPaddingLeft); read(.itemPaddingRight, &itemPaddingRight)
        read(.highlightCornerRadius, &highlightCornerRadius); read(.highlightHeight, &highlightHeight); read(.panelMinWidth, &panelMinWidth)
        read(.panelMaxWidth, &panelMaxWidth); read(.labelFontFamily, &labelFontFamily); read(.commentFontFamily, &commentFontFamily)
        read(.pagerFontFamily, &pagerFontFamily); read(.markerColorHex, &markerColorHex); read(.highlightLabelColorHex, &highlightLabelColorHex)
        read(.highlightCommentColorHex, &highlightCommentColorHex); read(.highlightMarkerColorHex, &highlightMarkerColorHex)
        read(.renderTemplate, &renderTemplate); read(.panelGradientEndHex, &panelGradientEndHex); read(.panelGradientAngle, &panelGradientAngle)
        read(.highlightGradientEndHex, &highlightGradientEndHex); read(.highlightGradientAngle, &highlightGradientAngle); read(.glassSheen, &glassSheen)
        read(.lineSpacing, &lineSpacing); read(.preeditFontSize, &preeditFontSize); read(.preeditFontWeight, &preeditFontWeight)
        read(.preeditOffsetX, &preeditOffsetX); read(.preeditOffsetY, &preeditOffsetY); read(.preeditSpacing, &preeditSpacing)
        read(.preeditPaddingX, &preeditPaddingX); read(.preeditHeight, &preeditHeight); read(.aiBadgeFontSize, &aiBadgeFontSize)
        read(.aiBadgeFontWeight, &aiBadgeFontWeight); read(.aiBadgeOffsetX, &aiBadgeOffsetX); read(.aiBadgeOffsetY, &aiBadgeOffsetY)
        read(.aiBadgeSpacing, &aiBadgeSpacing); read(.preeditFontFamily, &preeditFontFamily); read(.preeditColorHex, &preeditColorHex)
        read(.aiBadgeFontFamily, &aiBadgeFontFamily); read(.aiBadgeColorHex, &aiBadgeColorHex)
        read(.badgeOffsetX, &badgeOffsetX); read(.badgeOffsetY, &badgeOffsetY); read(.badgeScale, &badgeScale)
        read(.shadowSpread, &shadowSpread); read(.highlightShadowSpread, &highlightShadowSpread)
        read(.sceneTheme, &sceneTheme); read(.sceneCustomColors, &sceneCustomColors)
        read(.sceneLight, &sceneLight); read(.sceneShadow, &sceneShadow); read(.sceneSpeed, &sceneSpeed)
        // Windows 早期外观包用 experimentalShader 记同名的场景
        if sceneTheme.isEmpty, let old = try? decoder.container(keyedBy: LegacyKey.self).decodeIfPresent(String.self, forKey: .experimentalShader) {
            sceneTheme = old
        }
        read(.backgroundImage, &backgroundImage); read(.backgroundFit, &backgroundFit); read(.backgroundMaskHex, &backgroundMaskHex)
        read(.backgroundMaskOpacity, &backgroundMaskOpacity)
        read(.backgroundSource, &backgroundSource); read(.backgroundRestorePixels, &backgroundRestorePixels)
        read(.backgroundPixelated, &backgroundPixelated); read(.backgroundAlign, &backgroundAlign)
        read(.backgroundRepeat, &backgroundRepeat); read(.backgroundScroll, &backgroundScroll)
        read(.backgroundScrollSpeed, &backgroundScrollSpeed)
        read(.frameMode, &frameMode); read(.frameImage, &frameImage); read(.frameSource, &frameSource)
        read(.frameRemoveBackground, &frameRemoveBackground); read(.frameRestorePixels, &frameRestorePixels)
        read(.framePixelated, &framePixelated)
        read(.frameSliceTop, &frameSliceTop); read(.frameSliceRight, &frameSliceRight)
        read(.frameSliceBottom, &frameSliceBottom); read(.frameSliceLeft, &frameSliceLeft)
        read(.framePieces, &framePieces); read(.framePieceSources, &framePieceSources)
        read(.frameEdge, &frameEdge); read(.frameScale, &frameScale); read(.framePadding, &framePadding)
        // 分块参数逐块、逐字段读：缺的字段沿用整体边框设置，偏移缺了按 0
        if let raw = try? c.decodeIfPresent([String: LooseFramePart].self, forKey: .frameParts) {
            let wholeEdge = SkinFrameEdge(rawValue: frameEdge) ?? .tile
            var parts: [String: FramePart] = [:]
            for (key, p) in raw where p.isObject {
                parts[key] = FramePart(scale: p.scale ?? frameScale, x: p.x ?? 0, y: p.y ?? 0, edge: p.edge ?? wholeEdge,
                                       pixelated: p.pixelated ?? framePixelated,
                                       removeBackground: p.removeBackground ?? frameRemoveBackground,
                                       restorePixels: p.restorePixels ?? frameRestorePixels)
            }
            frameParts = parts
        }
        read(.widgetImage, &widgetImage); read(.widgetSource, &widgetSource)
        read(.widgetRemoveBackground, &widgetRemoveBackground); read(.widgetRestorePixels, &widgetRestorePixels)
        read(.widgetPixelated, &widgetPixelated); read(.widgetSize, &widgetSize); read(.widgetFlipped, &widgetFlipped)
        read(.widgetAnchor, &widgetAnchor); read(.widgetX, &widgetX); read(.widgetY, &widgetY)
        if let v = try? c.decodeIfPresent(BasicStyle.self, forKey: .otherBasicStyle) { otherBasicStyle = v }
        // 只有缺少开关的旧配置才按原来正在显示的装饰推断。
        if c.contains(.decorationsEnabled) {
            read(.decorationsEnabled, &decorationsEnabled)
        } else {
            decorationsEnabled = !backgroundImage.isEmpty || !widgetImage.isEmpty || hasFrame
        }
    }

    static let wechatDefault: AppearanceSettings = {
        var s = AppearanceSettings()
        s.highlightBackgroundHex = "#00B175"
        s.cornerRadius = 5
        s.itemHeight = 24
        s.itemSpacing = 2
        s.panelPaddingX = 4
        s.panelPaddingY = 2
        s.showPagination = false
        return s
    }()

    static let lightMinimal: AppearanceSettings = {
        var s = AppearanceSettings()
        s.panelBackgroundHex = "#FBFBFB"
        s.highlightBackgroundHex = "#0A84FF"
        s.textColorHex = "#1D1D1F"
        s.highlightTextColorHex = "#FFFFFF"
        s.labelColorHex = "#86868B"
        s.pagerColorHex = "#86868B"
        s.commentColorHex = "#86868B"
        s.cornerRadius = 7
        return s
    }()

    static let darkMinimal: AppearanceSettings = {
        var s = AppearanceSettings()
        s.panelBackgroundHex = "#242528"
        s.highlightBackgroundHex = "#00B175"
        s.textColorHex = "#EAECEF"
        s.highlightTextColorHex = "#FFFFFF"
        s.labelColorHex = "#9A9FA8"
        s.pagerColorHex = "#9A9FA8"
        s.commentColorHex = "#8E949E"
        s.cornerRadius = 7
        return s
    }()

    static var defaultUserDataDir: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("Suzu", isDirectory: true)
    }

    static func fileURL(in userDataDir: URL = defaultUserDataDir) -> URL {
        userDataDir.appendingPathComponent(fileName, isDirectory: false)
    }

    static func load(from userDataDir: URL = defaultUserDataDir) -> AppearanceSettings {
        let url = fileURL(in: userDataDir)
        guard let data = try? Data(contentsOf: url),
              let decoded = try? JSONDecoder().decode(AppearanceSettings.self, from: data) else {
            return .suzuDefault
        }
        return decoded.clamped()
    }

    func save(to userDataDir: URL = defaultUserDataDir) throws {
        try FileManager.default.createDirectory(at: userDataDir, withIntermediateDirectories: true)
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.prettyPrinted, .sortedKeys]
        let data = try encoder.encode(clamped())
        try data.write(to: Self.fileURL(in: userDataDir), options: .atomic)
    }

    /// 开关个性装饰时交换两套基础样式。另一套还没记过时，开启沿用当前样式，关闭换回 Suzu 默认。
    mutating func setDecorations(_ on: Bool) {
        guard on != decorationsEnabled else { return }
        let current = BasicStyle(self)
        (otherBasicStyle ?? (on ? current : BasicStyle(.suzuDefault))).apply(to: &self)
        otherBasicStyle = current
        decorationsEnabled = on
    }

    /// 导入外观包后保留本机另一种状态的基础样式；包里带的那套属于作者，不用。
    func adoptingOtherStyle(from current: AppearanceSettings) -> AppearanceSettings {
        var next = self
        next.otherBasicStyle = current.decorationsEnabled == decorationsEnabled ? current.otherBasicStyle : BasicStyle(current)
        // 注释显示是使用习惯，换外观包时保留
        next.showCommentText = current.showCommentText
        next.showModelBadge = current.showModelBadge
        return next
    }

    /// 让正在运行的输入法重新读取外观。改的不是本机在用的目录（自检等）时不通知
    static func notifyChanged(in dir: URL = defaultUserDataDir) {
        guard dir.standardizedFileURL == defaultUserDataDir.standardizedFileURL else { return }
        DistributedNotificationCenter.default().postNotificationName(
            changedNotification,
            object: nil,
            userInfo: nil,
            deliverImmediately: true
        )
    }

    func clamped() -> AppearanceSettings {
        var c = self
        c.fontSize = min(max(c.fontSize, 11), 28)
        c.labelFontSize = min(max(c.labelFontSize, 9), 20)
        c.fontWeight = min(max(c.fontWeight, 100), 900)
        c.highlightFontWeight = c.highlightFontWeight <= 0 ? 0 : min(max(c.highlightFontWeight, 100), 900)
        c.labelFontWeight = c.labelFontWeight <= 0 ? 0 : min(max(c.labelFontWeight, 100), 900)
        c.pagerFontSize = c.pagerFontSize.clamped(to: Self.pagerSizeRange)
        c.pagerFontWeight = c.pagerFontWeight.clamped(to: 100...900)
        c.pagerSpacing = c.pagerSpacing.clamped(to: Self.pagerSpacingRange)
        c.cornerRadius = min(max(c.cornerRadius, 0), 16)
        c.itemHeight = min(max(c.itemHeight, 18), 44)
        c.itemPaddingX = min(max(c.itemPaddingX, 4), 28)
        c.itemSpacing = min(max(c.itemSpacing, 0), 16)
        c.panelPaddingX = min(max(c.panelPaddingX, 0), 24)
        c.panelPaddingY = min(max(c.panelPaddingY, 0), 20)
        for kp in [\AppearanceSettings.borderWidth, \.borderTop, \.borderRight, \.borderBottom, \.borderLeft] {
            c[keyPath: kp] = c[keyPath: kp].clamped(to: Self.borderRange)
        }
        c.clampStrokes()
        if PanelShadowMode(rawValue: c.shadowMode) == nil { c.shadowMode = PanelShadowMode.system.rawValue }
        for kp in [\AppearanceSettings.shadowRadius, \.highlightShadowRadius] {
            c[keyPath: kp] = c[keyPath: kp].clamped(to: Self.shadowRadiusRange)
        }
        for kp in [\AppearanceSettings.shadowOffsetX, \.shadowOffsetY, \.highlightShadowOffsetX, \.highlightShadowOffsetY] {
            c[keyPath: kp] = c[keyPath: kp].clamped(to: Self.shadowOffsetRange)
        }
        for kp in [\AppearanceSettings.labelOffsetX, \.labelOffsetY, \.textOffsetX, \.textOffsetY, \.commentOffsetX, \.commentOffsetY,
                   \.badgeShiftX, \.pagerOffsetX, \.pagerOffsetY, \.preeditOffsetX, \.preeditOffsetY, \.aiBadgeOffsetX, \.aiBadgeOffsetY] {
            let v = (c[keyPath: kp] ?? 0).clamped(to: Self.textOffsetRange)
            c[keyPath: kp] = v == 0 ? nil : v
        }
        // 0 或负数表示跟随，其余收进范围
        func own(_ keys: [WritableKeyPath<AppearanceSettings, Double?>], _ range: ClosedRange<Double>, follows: (Double) -> Bool) {
            for kp in keys {
                guard let v = c[keyPath: kp] else { continue }
                c[keyPath: kp] = !v.isFinite || follows(v) ? nil : v.clamped(to: range)
            }
        }
        own([\.highlightFontSize, \.commentFontSize, \.preeditFontSize, \.aiBadgeFontSize], Self.ownSizeRange) { $0 <= 0 }
        own([\.commentFontWeight, \.preeditFontWeight, \.aiBadgeFontWeight], 100...900) { $0 <= 0 }
        own([\.highlightHeight], Self.highlightHeightRange) { $0 <= 0 }
        own([\.panelMinWidth], Self.panelMinWidthRange) { $0 <= 0 }
        own([\.panelMaxWidth], Self.panelMaxWidthRange) { $0 <= 0 }
        own([\.badgeStroke], Self.badgeStrokeRange) { $0 == 1 }
        own([\.labelSpacing, \.commentSpacing, \.lineSpacing, \.preeditSpacing], Self.ownSpacingRange) { $0 < 0 }
        own([\.highlightCornerRadius], Self.ownSpacingRange) { $0 < 0 }
        own([\.panelPaddingTop, \.panelPaddingRight, \.panelPaddingBottom, \.panelPaddingLeft, \.itemPaddingLeft, \.itemPaddingRight],
            Self.ownPaddingRange) { $0 < 0 }
        own([\.preeditPaddingX, \.aiBadgeSpacing], Self.ownPaddingRange) { $0 < 0 }
        own([\.preeditHeight], 16...60) { $0 <= 0 }
        own([\.panelGradientAngle], Self.gradientAngleRange) { $0 == Self.panelGradientAngleDefault }
        own([\.highlightGradientAngle], Self.gradientAngleRange) { $0 == 0 }
        if c.glassSheen == false { c.glassSheen = nil }
        if CandidateTemplate(rawValue: c.renderTemplate ?? "") ?? .classic == .classic { c.renderTemplate = nil }
        for kp in [\AppearanceSettings.labelFontFamily, \.commentFontFamily, \.pagerFontFamily, \.markerColorHex,
                   \.highlightLabelColorHex, \.highlightCommentColorHex, \.highlightMarkerColorHex, \.panelGradientEndHex, \.highlightGradientEndHex,
                   \.preeditFontFamily, \.preeditColorHex, \.aiBadgeFontFamily, \.aiBadgeColorHex] where c[keyPath: kp]?.isEmpty == true {
            c[keyPath: kp] = nil
        }
        c.badgeOffsetX = c.badgeOffsetX.clamped(to: Self.badgeOffsetRange)
        c.badgeOffsetY = c.badgeOffsetY.clamped(to: Self.badgeOffsetRange)
        c.badgeScale = c.badgeScale.clamped(to: Self.badgeScaleRange)
        c.shadowSpread = c.shadowSpread.clamped(to: Self.shadowSpreadRange)
        c.highlightShadowSpread = c.highlightShadowSpread.clamped(to: Self.shadowSpreadRange)
        if !SceneFiles.isPlainName(c.sceneTheme) { c.sceneTheme = "" }
        for kp in [\AppearanceSettings.sceneLight, \.sceneShadow, \.sceneSpeed] {
            c[keyPath: kp] = c[keyPath: kp].isFinite ? c[keyPath: kp].clamped(to: Self.sceneScaleRange) : 1
        }
        c.backgroundMaskOpacity = c.backgroundMaskOpacity.clamped(to: 0...0.95)
        if SkinFit(rawValue: c.backgroundFit) == nil { c.backgroundFit = SkinFit.height.rawValue }
        c.backgroundAlign = c.backgroundAlign < 0.25 ? 0 : (c.backgroundAlign > 0.75 ? 1 : 0.5)
        c.backgroundScrollSpeed = c.backgroundScrollSpeed.clamped(to: Self.backgroundScrollSpeedRange)
        if SkinFrameMode(rawValue: c.frameMode) == nil { c.frameMode = SkinFrameMode.whole.rawValue }
        if SkinFrameEdge(rawValue: c.frameEdge) == nil { c.frameEdge = SkinFrameEdge.tile.rawValue }
        c.frameScale = c.frameScale.clamped(to: Self.frameScaleRange)
        for piece in FramePiece.allCases {
            let key = piece.rawValue
            guard c.framePieces[key] != nil else { c.frameParts[key] = nil; continue }
            var part = c.frameParts[key] ?? FramePart(scale: c.frameScale, edge: SkinFrameEdge(rawValue: c.frameEdge) ?? .tile,
                                                      pixelated: c.framePixelated, removeBackground: c.frameRemoveBackground,
                                                      restorePixels: c.frameRestorePixels)
            part.scale = part.pixelated ? part.scale.rounded().clamped(to: 1...8) : part.scale.clamped(to: 0.25...2)
            part.x = part.x.clamped(to: FramePart.offsetRange)
            part.y = part.y.clamped(to: FramePart.offsetRange)
            c.frameParts[key] = part
        }
        for kp in [\AppearanceSettings.frameSliceTop, \.frameSliceRight, \.frameSliceBottom, \.frameSliceLeft] {
            c[keyPath: kp] = max(0, c[keyPath: kp].rounded())
        }
        c.widgetSize = min(max(c.widgetSize, 16), 160)
        c.widgetAnchor = c.widgetAnchor < 0.25 ? 0 : (c.widgetAnchor > 0.75 ? 1 : 0.5)
        c.widgetX = c.widgetX.clamped(to: Self.widgetXRange)
        c.widgetY = c.widgetY.clamped(to: Self.widgetYRange)
        return c
    }

    /// 高亮词实际用的字重（展开“跟随”）
    var highlightWeight: Double {
        highlightFontWeight > 0 ? highlightFontWeight : (boldHighlight ? max(600, fontWeight) : fontWeight)
    }

    /// 序号与标志实际用的字重（展开“跟随”）
    var labelWeight: Double { labelFontWeight > 0 ? labelFontWeight : fontWeight }

    /// CSS 字重（100～900）换成 NSFont.Weight。系统字体和苹方字重齐全，中间值按相邻两档插值
    static func nsWeight(_ css: Double) -> NSFont.Weight {
        let stops: [(Double, CGFloat)] = [
            (100, NSFont.Weight.ultraLight.rawValue), (200, NSFont.Weight.thin.rawValue),
            (300, NSFont.Weight.light.rawValue), (400, NSFont.Weight.regular.rawValue),
            (500, NSFont.Weight.medium.rawValue), (600, NSFont.Weight.semibold.rawValue),
            (700, NSFont.Weight.bold.rawValue), (800, NSFont.Weight.heavy.rawValue),
            (900, NSFont.Weight.black.rawValue),
        ]
        let w = min(max(css, 100), 900)
        for i in 1..<stops.count where w <= stops[i].0 {
            let (x0, y0) = stops[i - 1], (x1, y1) = stops[i]
            return NSFont.Weight(rawValue: y0 + (y1 - y0) * CGFloat((w - x0) / (x1 - x0)))
        }
        return .black
    }

    /// 按字体名（或字族名）取指定字重的字体：字族里没有这一档时取最近的一档
    private func resolvedFont(size: CGFloat, weight css: Double, family own: String? = nil) -> NSFont {
        let weight = Self.nsWeight(css)
        let trimmed = (own ?? fontFamily).trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty {
            return NSFont.systemFont(ofSize: size, weight: weight)
        }
        // 设置里存的可能是 PostScript 名，先换成字族名再按字重挑
        let family = NSFont(name: trimmed, size: size)?.familyName ?? trimmed
        let desc = NSFontDescriptor(fontAttributes: [
            .family: family,
            .traits: [NSFontDescriptor.TraitKey.weight: weight.rawValue],
        ])
        let matched = desc.matchingFontDescriptor(withMandatoryKeys: [.family]) ?? desc
        if let font = NSFont(descriptor: matched, size: size) { return font }
        return NSFont(name: trimmed, size: size) ?? NSFont.systemFont(ofSize: size, weight: weight)
    }

    /// 候选文字字体；weight 为空时用整体字重 fontWeight
    func resolvedTextFont(weight: Double? = nil) -> NSFont {
        resolvedFont(size: CGFloat(fontSize), weight: weight ?? fontWeight)
    }

    /// 选中文字的字体
    func resolvedHighlightFont() -> NSFont {
        resolvedFont(size: CGFloat(highlightFontSize ?? fontSize), weight: highlightWeight)
    }

    /// 注释和标记的字体，没有单独设的与序号相同
    func resolvedCommentFont() -> NSFont {
        resolvedFont(size: CGFloat(commentFontSize ?? labelFontSize), weight: commentFontWeight ?? labelWeight, family: commentFontFamily)
    }

    /// 序号字体，字重为 labelWeight
    func resolvedLabelFont() -> NSFont {
        resolvedFont(size: CGFloat(labelFontSize), weight: labelWeight, family: labelFontFamily)
    }

    /// 翻页箭头的字体。没有单独选时用系统字体，换候选字体时形状不变
    func resolvedPagerFont() -> NSFont {
        if let pagerFontFamily { return resolvedFont(size: CGFloat(pagerFontSize), weight: pagerFontWeight, family: pagerFontFamily) }
        return NSFont.systemFont(ofSize: CGFloat(pagerFontSize), weight: Self.nsWeight(pagerFontWeight))
    }

    /// 支持 #RRGGBB 和带透明度的 #RRGGBBAA
    static func nsColor(hex: String, fallback: NSColor) -> NSColor {
        let cleaned = hex.trimmingCharacters(in: .whitespacesAndNewlines)
            .replacingOccurrences(of: "#", with: "")
        guard cleaned.count == 6 || cleaned.count == 8, let v = UInt32(cleaned, radix: 16) else { return fallback }
        let rgb = cleaned.count == 8 ? v >> 8 : v
        let a = cleaned.count == 8 ? CGFloat(v & 0xFF) / 255.0 : 1.0
        let r = CGFloat((rgb >> 16) & 0xFF) / 255.0
        let g = CGFloat((rgb >> 8) & 0xFF) / 255.0
        let b = CGFloat(rgb & 0xFF) / 255.0
        return NSColor(srgbRed: r, green: g, blue: b, alpha: a)
    }

    static func hexString(from nsColor: NSColor) -> String {
        guard let srgb = nsColor.usingColorSpace(.sRGB) else { return "#FFFFFF" }
        let r = Int((min(max(srgb.redComponent, 0), 1) * 255).rounded())
        let g = Int((min(max(srgb.greenComponent, 0), 1) * 255).rounded())
        let b = Int((min(max(srgb.blueComponent, 0), 1) * 255).rounded())
        let a = Int((min(max(srgb.alphaComponent, 0), 1) * 255).rounded())
        return a == 255 ? String(format: "#%02X%02X%02X", r, g, b) : String(format: "#%02X%02X%02X%02X", r, g, b, a)
    }
}

/// 外观页“基础样式”一页的全部设置：字体、配色、描边、尺寸与间距
struct BasicStyle: Codable, Equatable, Sendable {
    var fontFamily: String
    var fontSize: Double
    var labelFontSize: Double
    var boldHighlight: Bool
    var fontWeight: Double
    var highlightFontWeight: Double
    var labelFontWeight: Double
    var panelBackgroundHex: String
    var highlightBackgroundHex: String
    var textColorHex: String
    var highlightTextColorHex: String
    var labelColorHex: String
    var commentColorHex: String
    var cornerRadius: Double
    var itemHeight: Double
    var itemPaddingX: Double
    var itemSpacing: Double
    var panelPaddingX: Double
    var panelPaddingY: Double
    var showPagination: Bool
    var pagerColorHex: String
    var pagerFontSize: Double
    var pagerFontWeight: Double
    var pagerSpacing: Double
    var borderColorHex: String
    var borderWidth: Double
    var borderPerSide: Bool
    var borderTop: Double
    var borderRight: Double
    var borderBottom: Double
    var borderLeft: Double
    var borderSegmented: Bool?
    var borderRoundCaps: Bool?
    var borderCornerTopLeft: Double?
    var borderCornerTopRight: Double?
    var borderCornerBottomRight: Double?
    var borderCornerBottomLeft: Double?
    var borderSpanTop: Double?
    var borderSpanRight: Double?
    var borderSpanBottom: Double?
    var borderSpanLeft: Double?
    var highlightBorderColorHex: String?
    var highlightBorderWidth: Double?
    var highlightBorderTop: Double?
    var highlightBorderRight: Double?
    var highlightBorderBottom: Double?
    var highlightBorderLeft: Double?
    var highlightBorderSegmented: Bool?
    var highlightBorderRoundCaps: Bool?
    var highlightBorderCornerTopLeft: Double?
    var highlightBorderCornerTopRight: Double?
    var highlightBorderCornerBottomRight: Double?
    var highlightBorderCornerBottomLeft: Double?
    var highlightBorderSpanTop: Double?
    var highlightBorderSpanRight: Double?
    var highlightBorderSpanBottom: Double?
    var highlightBorderSpanLeft: Double?
    var shadowMode: String
    var shadowColorHex: String
    var shadowRadius: Double
    var shadowOffsetX: Double
    var shadowOffsetY: Double
    var highlightShadow: Bool
    var highlightShadowColorHex: String
    var highlightShadowRadius: Double
    var highlightShadowOffsetX: Double
    var highlightShadowOffsetY: Double
    var labelOffsetX: Double?
    var labelOffsetY: Double?
    var textOffsetX: Double?
    var textOffsetY: Double?
    var commentOffsetX: Double?
    var commentOffsetY: Double?
    var highlightFontSize: Double?
    var commentFontSize: Double?
    var commentFontWeight: Double?
    var badgeStroke: Double?
    var badgeShiftX: Double?
    var pagerOffsetX: Double?
    var pagerOffsetY: Double?
    var labelSpacing: Double?
    var commentSpacing: Double?
    var panelPaddingTop: Double?
    var panelPaddingRight: Double?
    var panelPaddingBottom: Double?
    var panelPaddingLeft: Double?
    var itemPaddingLeft: Double?
    var itemPaddingRight: Double?
    var highlightCornerRadius: Double?
    var highlightHeight: Double?
    var panelMinWidth: Double?
    var panelMaxWidth: Double?
    var labelFontFamily: String?
    var commentFontFamily: String?
    var pagerFontFamily: String?
    var markerColorHex: String?
    var highlightLabelColorHex: String?
    var highlightCommentColorHex: String?
    var highlightMarkerColorHex: String?
    var renderTemplate: String?
    var panelGradientEndHex: String?
    var panelGradientAngle: Double?
    var highlightGradientEndHex: String?
    var highlightGradientAngle: Double?
    var glassSheen: Bool?
    var lineSpacing: Double?
    var preeditFontSize: Double?
    var preeditFontWeight: Double?
    var preeditOffsetX: Double?
    var preeditOffsetY: Double?
    var preeditSpacing: Double?
    var preeditPaddingX: Double?
    var preeditHeight: Double?
    var aiBadgeFontSize: Double?
    var aiBadgeFontWeight: Double?
    var aiBadgeOffsetX: Double?
    var aiBadgeOffsetY: Double?
    var aiBadgeSpacing: Double?
    var preeditFontFamily: String?
    var preeditColorHex: String?
    var aiBadgeFontFamily: String?
    var aiBadgeColorHex: String?
    var badgeOffsetX: Double
    var badgeOffsetY: Double
    var badgeScale: Double
    var shadowSpread: Double
    var highlightShadowSpread: Double
    var sceneTheme: String
    var sceneCustomColors: Bool
    var sceneLight: Double
    var sceneShadow: Double
    var sceneSpeed: Double

    init(_ s: AppearanceSettings) {
        fontFamily = s.fontFamily; fontSize = s.fontSize; labelFontSize = s.labelFontSize; boldHighlight = s.boldHighlight
        fontWeight = s.fontWeight; highlightFontWeight = s.highlightFontWeight; labelFontWeight = s.labelFontWeight
        panelBackgroundHex = s.panelBackgroundHex; highlightBackgroundHex = s.highlightBackgroundHex
        textColorHex = s.textColorHex; highlightTextColorHex = s.highlightTextColorHex
        labelColorHex = s.labelColorHex; commentColorHex = s.commentColorHex
        cornerRadius = s.cornerRadius; itemHeight = s.itemHeight; itemPaddingX = s.itemPaddingX; itemSpacing = s.itemSpacing
        panelPaddingX = s.panelPaddingX; panelPaddingY = s.panelPaddingY; showPagination = s.showPagination
        pagerColorHex = s.pagerColorHex; pagerFontSize = s.pagerFontSize
        pagerFontWeight = s.pagerFontWeight; pagerSpacing = s.pagerSpacing
        borderColorHex = s.borderColorHex; borderWidth = s.borderWidth; borderPerSide = s.borderPerSide
        borderTop = s.borderTop; borderRight = s.borderRight; borderBottom = s.borderBottom; borderLeft = s.borderLeft
        borderSegmented = s.borderSegmented; borderRoundCaps = s.borderRoundCaps
        borderCornerTopLeft = s.borderCornerTopLeft; borderCornerTopRight = s.borderCornerTopRight
        borderCornerBottomRight = s.borderCornerBottomRight; borderCornerBottomLeft = s.borderCornerBottomLeft
        borderSpanTop = s.borderSpanTop; borderSpanRight = s.borderSpanRight
        borderSpanBottom = s.borderSpanBottom; borderSpanLeft = s.borderSpanLeft
        highlightBorderColorHex = s.highlightBorderColorHex; highlightBorderWidth = s.highlightBorderWidth
        highlightBorderTop = s.highlightBorderTop; highlightBorderRight = s.highlightBorderRight
        highlightBorderBottom = s.highlightBorderBottom; highlightBorderLeft = s.highlightBorderLeft
        highlightBorderSegmented = s.highlightBorderSegmented; highlightBorderRoundCaps = s.highlightBorderRoundCaps
        highlightBorderCornerTopLeft = s.highlightBorderCornerTopLeft; highlightBorderCornerTopRight = s.highlightBorderCornerTopRight
        highlightBorderCornerBottomRight = s.highlightBorderCornerBottomRight; highlightBorderCornerBottomLeft = s.highlightBorderCornerBottomLeft
        highlightBorderSpanTop = s.highlightBorderSpanTop; highlightBorderSpanRight = s.highlightBorderSpanRight
        highlightBorderSpanBottom = s.highlightBorderSpanBottom; highlightBorderSpanLeft = s.highlightBorderSpanLeft
        shadowMode = s.shadowMode; shadowColorHex = s.shadowColorHex; shadowRadius = s.shadowRadius
        shadowOffsetX = s.shadowOffsetX; shadowOffsetY = s.shadowOffsetY
        highlightShadow = s.highlightShadow; highlightShadowColorHex = s.highlightShadowColorHex
        highlightShadowRadius = s.highlightShadowRadius
        highlightShadowOffsetX = s.highlightShadowOffsetX; highlightShadowOffsetY = s.highlightShadowOffsetY
        labelOffsetX = s.labelOffsetX; labelOffsetY = s.labelOffsetY
        textOffsetX = s.textOffsetX; textOffsetY = s.textOffsetY
        commentOffsetX = s.commentOffsetX; commentOffsetY = s.commentOffsetY
        highlightFontSize = s.highlightFontSize; commentFontSize = s.commentFontSize; commentFontWeight = s.commentFontWeight
        badgeStroke = s.badgeStroke; badgeShiftX = s.badgeShiftX; pagerOffsetX = s.pagerOffsetX
        pagerOffsetY = s.pagerOffsetY; labelSpacing = s.labelSpacing; commentSpacing = s.commentSpacing
        panelPaddingTop = s.panelPaddingTop; panelPaddingRight = s.panelPaddingRight; panelPaddingBottom = s.panelPaddingBottom
        panelPaddingLeft = s.panelPaddingLeft; itemPaddingLeft = s.itemPaddingLeft; itemPaddingRight = s.itemPaddingRight
        highlightCornerRadius = s.highlightCornerRadius; highlightHeight = s.highlightHeight; panelMinWidth = s.panelMinWidth
        panelMaxWidth = s.panelMaxWidth; labelFontFamily = s.labelFontFamily; commentFontFamily = s.commentFontFamily
        pagerFontFamily = s.pagerFontFamily; markerColorHex = s.markerColorHex; highlightLabelColorHex = s.highlightLabelColorHex
        highlightCommentColorHex = s.highlightCommentColorHex; highlightMarkerColorHex = s.highlightMarkerColorHex
        renderTemplate = s.renderTemplate; panelGradientEndHex = s.panelGradientEndHex; panelGradientAngle = s.panelGradientAngle
        highlightGradientEndHex = s.highlightGradientEndHex; highlightGradientAngle = s.highlightGradientAngle; glassSheen = s.glassSheen
        lineSpacing = s.lineSpacing; preeditFontSize = s.preeditFontSize; preeditFontWeight = s.preeditFontWeight
        preeditOffsetX = s.preeditOffsetX; preeditOffsetY = s.preeditOffsetY; preeditSpacing = s.preeditSpacing
        preeditPaddingX = s.preeditPaddingX; preeditHeight = s.preeditHeight; aiBadgeFontSize = s.aiBadgeFontSize
        aiBadgeFontWeight = s.aiBadgeFontWeight; aiBadgeOffsetX = s.aiBadgeOffsetX; aiBadgeOffsetY = s.aiBadgeOffsetY
        aiBadgeSpacing = s.aiBadgeSpacing; preeditFontFamily = s.preeditFontFamily; preeditColorHex = s.preeditColorHex
        aiBadgeFontFamily = s.aiBadgeFontFamily; aiBadgeColorHex = s.aiBadgeColorHex
        badgeOffsetX = s.badgeOffsetX; badgeOffsetY = s.badgeOffsetY; badgeScale = s.badgeScale
        shadowSpread = s.shadowSpread; highlightShadowSpread = s.highlightShadowSpread
        sceneTheme = s.sceneTheme; sceneCustomColors = s.sceneCustomColors
        sceneLight = s.sceneLight; sceneShadow = s.sceneShadow; sceneSpeed = s.sceneSpeed
    }

    // 与外观文件同名的键，缺的键取默认值
    init(from decoder: Decoder) throws {
        self.init(try AppearanceSettings(from: decoder))
    }

    func apply(to s: inout AppearanceSettings) {
        s.fontFamily = fontFamily; s.fontSize = fontSize; s.labelFontSize = labelFontSize; s.boldHighlight = boldHighlight
        s.fontWeight = fontWeight; s.highlightFontWeight = highlightFontWeight; s.labelFontWeight = labelFontWeight
        s.panelBackgroundHex = panelBackgroundHex; s.highlightBackgroundHex = highlightBackgroundHex
        s.textColorHex = textColorHex; s.highlightTextColorHex = highlightTextColorHex
        s.labelColorHex = labelColorHex; s.commentColorHex = commentColorHex
        s.cornerRadius = cornerRadius; s.itemHeight = itemHeight; s.itemPaddingX = itemPaddingX; s.itemSpacing = itemSpacing
        s.panelPaddingX = panelPaddingX; s.panelPaddingY = panelPaddingY; s.showPagination = showPagination
        s.pagerColorHex = pagerColorHex; s.pagerFontSize = pagerFontSize
        s.pagerFontWeight = pagerFontWeight; s.pagerSpacing = pagerSpacing
        s.borderColorHex = borderColorHex; s.borderWidth = borderWidth; s.borderPerSide = borderPerSide
        s.borderTop = borderTop; s.borderRight = borderRight; s.borderBottom = borderBottom; s.borderLeft = borderLeft
        s.borderSegmented = borderSegmented; s.borderRoundCaps = borderRoundCaps
        s.borderCornerTopLeft = borderCornerTopLeft; s.borderCornerTopRight = borderCornerTopRight
        s.borderCornerBottomRight = borderCornerBottomRight; s.borderCornerBottomLeft = borderCornerBottomLeft
        s.borderSpanTop = borderSpanTop; s.borderSpanRight = borderSpanRight
        s.borderSpanBottom = borderSpanBottom; s.borderSpanLeft = borderSpanLeft
        s.highlightBorderColorHex = highlightBorderColorHex; s.highlightBorderWidth = highlightBorderWidth
        s.highlightBorderTop = highlightBorderTop; s.highlightBorderRight = highlightBorderRight
        s.highlightBorderBottom = highlightBorderBottom; s.highlightBorderLeft = highlightBorderLeft
        s.highlightBorderSegmented = highlightBorderSegmented; s.highlightBorderRoundCaps = highlightBorderRoundCaps
        s.highlightBorderCornerTopLeft = highlightBorderCornerTopLeft; s.highlightBorderCornerTopRight = highlightBorderCornerTopRight
        s.highlightBorderCornerBottomRight = highlightBorderCornerBottomRight; s.highlightBorderCornerBottomLeft = highlightBorderCornerBottomLeft
        s.highlightBorderSpanTop = highlightBorderSpanTop; s.highlightBorderSpanRight = highlightBorderSpanRight
        s.highlightBorderSpanBottom = highlightBorderSpanBottom; s.highlightBorderSpanLeft = highlightBorderSpanLeft
        s.shadowMode = shadowMode; s.shadowColorHex = shadowColorHex; s.shadowRadius = shadowRadius
        s.shadowOffsetX = shadowOffsetX; s.shadowOffsetY = shadowOffsetY
        s.highlightShadow = highlightShadow; s.highlightShadowColorHex = highlightShadowColorHex
        s.highlightShadowRadius = highlightShadowRadius
        s.highlightShadowOffsetX = highlightShadowOffsetX; s.highlightShadowOffsetY = highlightShadowOffsetY
        s.labelOffsetX = labelOffsetX; s.labelOffsetY = labelOffsetY
        s.textOffsetX = textOffsetX; s.textOffsetY = textOffsetY
        s.commentOffsetX = commentOffsetX; s.commentOffsetY = commentOffsetY
        s.highlightFontSize = highlightFontSize; s.commentFontSize = commentFontSize; s.commentFontWeight = commentFontWeight
        s.badgeStroke = badgeStroke; s.badgeShiftX = badgeShiftX; s.pagerOffsetX = pagerOffsetX
        s.pagerOffsetY = pagerOffsetY; s.labelSpacing = labelSpacing; s.commentSpacing = commentSpacing
        s.panelPaddingTop = panelPaddingTop; s.panelPaddingRight = panelPaddingRight; s.panelPaddingBottom = panelPaddingBottom
        s.panelPaddingLeft = panelPaddingLeft; s.itemPaddingLeft = itemPaddingLeft; s.itemPaddingRight = itemPaddingRight
        s.highlightCornerRadius = highlightCornerRadius; s.highlightHeight = highlightHeight; s.panelMinWidth = panelMinWidth
        s.panelMaxWidth = panelMaxWidth; s.labelFontFamily = labelFontFamily; s.commentFontFamily = commentFontFamily
        s.pagerFontFamily = pagerFontFamily; s.markerColorHex = markerColorHex; s.highlightLabelColorHex = highlightLabelColorHex
        s.highlightCommentColorHex = highlightCommentColorHex; s.highlightMarkerColorHex = highlightMarkerColorHex
        s.renderTemplate = renderTemplate; s.panelGradientEndHex = panelGradientEndHex; s.panelGradientAngle = panelGradientAngle
        s.highlightGradientEndHex = highlightGradientEndHex; s.highlightGradientAngle = highlightGradientAngle; s.glassSheen = glassSheen
        s.lineSpacing = lineSpacing; s.preeditFontSize = preeditFontSize; s.preeditFontWeight = preeditFontWeight
        s.preeditOffsetX = preeditOffsetX; s.preeditOffsetY = preeditOffsetY; s.preeditSpacing = preeditSpacing
        s.preeditPaddingX = preeditPaddingX; s.preeditHeight = preeditHeight; s.aiBadgeFontSize = aiBadgeFontSize
        s.aiBadgeFontWeight = aiBadgeFontWeight; s.aiBadgeOffsetX = aiBadgeOffsetX; s.aiBadgeOffsetY = aiBadgeOffsetY
        s.aiBadgeSpacing = aiBadgeSpacing; s.preeditFontFamily = preeditFontFamily; s.preeditColorHex = preeditColorHex
        s.aiBadgeFontFamily = aiBadgeFontFamily; s.aiBadgeColorHex = aiBadgeColorHex
        s.badgeOffsetX = badgeOffsetX; s.badgeOffsetY = badgeOffsetY; s.badgeScale = badgeScale
        s.shadowSpread = shadowSpread; s.highlightShadowSpread = highlightShadowSpread
        s.sceneTheme = sceneTheme; s.sceneCustomColors = sceneCustomColors
        s.sceneLight = sceneLight; s.sceneShadow = sceneShadow; s.sceneSpeed = sceneSpeed
    }
}

extension Comparable {
    func clamped(to range: ClosedRange<Self>) -> Self { min(max(self, range.lowerBound), range.upperBound) }
}
