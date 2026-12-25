import AppKit
import Foundation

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
    var textGlowColorHex: String?
    var textGlowSize: Double?
    var textGlowStrength: Double?
    var highlightTextGlowColorHex: String?
    var highlightTextGlowSize: Double?
    var highlightTextGlowStrength: Double?
    var nodeStyles: [String: NodeValue]?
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
        textGlowColorHex = s.textGlowColorHex; textGlowSize = s.textGlowSize; textGlowStrength = s.textGlowStrength
        highlightTextGlowColorHex = s.highlightTextGlowColorHex; highlightTextGlowSize = s.highlightTextGlowSize
        highlightTextGlowStrength = s.highlightTextGlowStrength; nodeStyles = s.nodeStyles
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
        s.textGlowColorHex = textGlowColorHex; s.textGlowSize = textGlowSize; s.textGlowStrength = textGlowStrength
        s.highlightTextGlowColorHex = highlightTextGlowColorHex; s.highlightTextGlowSize = highlightTextGlowSize
        s.highlightTextGlowStrength = highlightTextGlowStrength; s.nodeStyles = nodeStyles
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
