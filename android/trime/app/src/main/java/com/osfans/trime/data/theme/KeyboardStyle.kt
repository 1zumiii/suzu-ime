// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.data.theme

import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import kotlinx.serialization.Serializable
import kotlin.math.roundToInt

/** 用户自定义的键盘背景和按键样式。默认值就是内置外观。 */
@Serializable
data class KeyboardStyle(
    val background: BackgroundMode = BackgroundMode.DEFAULT,
    val backColor: Int = 0,
    /** 背景图的标记，见 [KeyboardImage] */
    val image: String = "",
    val dim: Int = 0,
    val blur: Int = 0,
    val keyOpacity: Int = 100,
    /** null 用内置的按键底色 */
    val keyColor: Int? = null,
    /** 按键圆角，单位 dp */
    val corner: Int = 6,
    /** 功能键独立底色，null 跟随字母键自动加深或内置颜色 */
    val functionalKeyColor: Int? = null,
    /** 候选栏独立底色，null 沿用内置或透明 */
    val candidateColor: Int? = null,
    /** 候选栏底色的不透明度，null 是没设过，见 [candidateShown] */
    val candidateOpacity: Int? = null,
    /** 背景图只透过按键显示，按键之间是 [gapColor] */
    val keyMask: Boolean = false,
    /** null 用内置的键盘底色 */
    val gapColor: Int? = null,
    /** 遮罩颜色，null 是自动：深色图压暗，浅色图提亮 */
    val dimTint: Int? = null,
    /** 图片只在按键上时按键底色的不透明度 */
    val maskOpacity: Int = 0,
    /** 按键文字颜色，null 按按键深浅自动取 */
    val keyText: Int? = null,
    /** 功能键文字颜色，null 跟随 [keyText]，也没设时自动取 */
    val functionalText: Int? = null,
    /** 候选栏的文字和图标颜色，null 自动取 */
    val candidateText: Int? = null,
    /** 每个候选词的底色，null 用按键底色 */
    val chipColor: Int? = null,
    /** 0 是没有底色 */
    val chipOpacity: Int = 0,
    val chipCorner: Int = 8,
    /** 描边粗细，单位 dp，0 是没有 */
    val chipStroke: Int = 0,
    /** null 跟随候选文字 */
    val chipStrokeColor: Int? = null,
) {
    /** 自定义背景自己决定深浅，不再跟随系统或应用；内置背景时为 null */
    val forcedDark: Boolean?
        get() = when (background) {
            BackgroundMode.DEFAULT -> null
            BackgroundMode.COLOR -> isDark(backColor)
            BackgroundMode.IMAGE -> if (masked && gapColor != null) isDark(gapColor) else KeyboardImage.isDark(image)
        }

    /** 去掉当前背景方式下不起作用的设置，用来判断两份样式看上去是否一样。图片和取景另外比 */
    fun visible(): KeyboardStyle {
        val picture = background == BackgroundMode.IMAGE
        return copy(
            backColor = if (background == BackgroundMode.COLOR) backColor else 0,
            image = "",
            dim = if (picture) dim else 0,
            blur = if (picture) blur else 0,
            dimTint = dimTint.takeIf { picture && dim > 0 },
            keyMask = masked,
            gapColor = gapColor.takeIf { masked },
            maskOpacity = if (masked) maskOpacity else 0,
            keyOpacity = if (masked) 0 else keyOpacity,
            chipColor = chipColor.takeIf { chipOpacity > 0 },
            chipCorner = if (chipShown) chipCorner else 0,
            chipStrokeColor = chipStrokeColor.takeIf { chipStroke > 0 },
        )
    }

    fun coerced() = copy(
        dim = dim.coerceIn(DIM_RANGE),
        blur = blur.coerceIn(BLUR_RANGE),
        keyOpacity = keyOpacity.coerceIn(OPACITY_RANGE),
        maskOpacity = maskOpacity.coerceIn(OPACITY_RANGE),
        candidateOpacity = candidateOpacity?.coerceIn(OPACITY_RANGE),
        corner = corner.coerceIn(CORNER_RANGE),
        chipOpacity = chipOpacity.coerceIn(OPACITY_RANGE),
        chipCorner = chipCorner.coerceIn(CHIP_CORNER_RANGE),
        chipStroke = chipStroke.coerceIn(STROKE_RANGE),
    )

    /** 图片当前是否只在按键上 */
    val masked: Boolean get() = background == BackgroundMode.IMAGE && keyMask

    /** 候选栏底色实际的不透明度。没设过时，自定义背景让出底色，单独选了颜色或内置背景则不透明 */
    val candidateShown: Int
        get() = candidateOpacity ?: if (background != BackgroundMode.DEFAULT && candidateColor == null) 0 else 100

    /** 盖在背景图上的一层，只染图片；文字和按键的配色不看它 */
    val dimColor: Int
        get() = withOpacity(dimTint ?: if (KeyboardImage.isDark(image)) BLACK else WHITE, dim)

    /** 当前模式下按键底色的不透明度 */
    val capOpacity: Int get() = if (masked) maskOpacity else keyOpacity

    fun withCapOpacity(value: Int) = if (masked) copy(maskOpacity = value) else copy(keyOpacity = value)

    /** 换按键颜色。从默认色换成别的颜色时，底色太淡会看不出变化，一并调实 */
    fun withKeyColor(color: Int?, functional: Boolean): KeyboardStyle {
        val old = if (functional) functionalKeyColor else keyColor
        val next = if (functional) copy(functionalKeyColor = color) else copy(keyColor = color)
        return if (old == null && color != null && capOpacity < SOLID_OPACITY) next.withCapOpacity(SOLID_OPACITY) else next
    }

    /** 候选词有没有底色或描边 */
    val chipShown: Boolean get() = chipOpacity > 0 || chipStroke > 0

    /** 换候选词底色。原来没有底色时一并显示出来 */
    fun withChipColor(color: Int?): KeyboardStyle =
        copy(chipColor = color, chipOpacity = if (chipColor == null && color != null && chipOpacity < SOLID_OPACITY) 100 else chipOpacity)

    fun scheme(dark: Boolean): ColorScheme {
        val presets = BuiltinTheme.theme.presetColorSchemes
        val base = presets.getValue(schemeName(dark))
        val defaults = BuiltinTheme.keyBackgroundOverlay(dark)
        val key = keyColor ?: parse(defaults.getValue("key_back_color")) ?: WHITE
        val functional = functionalKeyColor
            ?: keyColor?.let { mix(it, BLACK, FUNCTIONAL_SHADE) }
            ?: parse(defaults.getValue("off_key_back_color")) ?: WHITE
        return buildMap {
            putAll(base)
            putAll(BuiltinTheme.keyBackgroundOverlay(dark, hex(withOpacity(key, capOpacity)), hex(withOpacity(functional, capOpacity))))
            // 长按弹出的候选浮在键盘上，按键再透明它也保持不透明
            put("popup_back_color", hex(key))
            put("popup_text_color", presets.getValue(schemeName(isDark(key))).getValue("key_text_color"))
            // 面板里的格子底下没有图片，按键底色太淡时看到的是面板的背景
            put(CAP_TEXT, (if (capOpacity < SOLID_OPACITY && (masked || keyText == null)) base else base + capText(dark)).getValue("key_text_color"))
            if (background != BackgroundMode.DEFAULT) {
                // 候选栏和展开的候选面板让出底色，背景连成一整块
                put("candidate_separator_color", if (dark) "#24FFFFFF" else "#1F000000")
                put("comment_text_color", if (dark) "#FFB4B9BF" else "#FF5F6368")
            }
            val solid = when {
                background == BackgroundMode.COLOR -> backColor
                masked -> gapColor
                else -> null
            }
            if (background != BackgroundMode.DEFAULT || candidateColor != null || candidateOpacity != null) {
                val bar = candidateColor ?: parse(base.getValue("back_color")) ?: WHITE
                put("candidate_background", if (candidateShown == 0) "#00000000" else hex(withOpacity(bar, candidateShown)))
            }
            if (candidateColor != null && candidateShown >= SOLID_OPACITY) {
                val candScheme = presets.getValue(schemeName(isDark(candidateColor)))
                put("candidate_text_color", candScheme.getValue("candidate_text_color"))
                put("comment_text_color", candScheme.getValue("comment_text_color"))
            }
            val chip = chipColor ?: key
            put(CHIP_BACK, hex(withOpacity(chip, chipOpacity)))
            if (chipOpacity >= SOLID_OPACITY) {
                val chipScheme = presets.getValue(schemeName(isDark(chip)))
                put("candidate_text_color", chipScheme.getValue("candidate_text_color"))
                put("comment_text_color", chipScheme.getValue("comment_text_color"))
            }
            if (candidateText != null) {
                put("candidate_text_color", hex(candidateText))
                put("comment_text_color", hex(withOpacity(candidateText, MINOR_TEXT_OPACITY)))
            }
            put(CHIP_LINE, chipStrokeColor?.let(::hex) ?: getValue("candidate_text_color"))
            if (solid != null) {
                put("keyboard_back_color", hex(solid))
                put("back_color", hex(solid))
            }
        }
    }

    /** 键帽上的字色。选过的颜色直接用，没选过的按底色深浅自动取 */
    fun capText(dark: Boolean): ColorScheme = buildMap {
        putAll(autoCapText(dark))
        keyText?.let {
            LETTER_TEXT_KEYS.forEach { key -> put(key, hex(it)) }
            put("key_symbol_color", hex(withOpacity(it, MINOR_TEXT_OPACITY)))
        }
        (functionalText ?: keyText)?.let {
            FUNCTIONAL_TEXT_KEYS.forEach { key -> put(key, hex(it)) }
            put("off_key_symbol_color", hex(withOpacity(it, MINOR_TEXT_OPACITY)))
        }
    }

    /**
     * 自定义按键颜色时键帽上的字色，只用在画在按键底色上的字；工具栏、面板标题这些直接落在背景上的字不跟着变。
     * 按键底色够实时看按键的深浅，太透明时看到的是背景，沿用背景的字色；图片只在按键上时看图片的深浅。
     */
    private fun autoCapText(dark: Boolean): ColorScheme {
        val flipped = BuiltinTheme.theme.presetColorSchemes.getValue(schemeName(!dark))
        if (capOpacity < SOLID_OPACITY) {
            if (!masked || KeyboardImage.isDark(image) == dark) return emptyMap()
            return (LETTER_TEXT_KEYS + FUNCTIONAL_TEXT_KEYS).associateWith(flipped::getValue)
        }
        val effectiveFunc = functionalKeyColor ?: keyColor?.let { mix(it, BLACK, FUNCTIONAL_SHADE) }
        return buildMap {
            if (keyColor != null && isDark(keyColor) != dark) {
                LETTER_TEXT_KEYS.forEach { put(it, flipped.getValue(it)) }
            }
            if (effectiveFunc != null && isDark(effectiveFunc) != dark) {
                FUNCTIONAL_TEXT_KEYS.forEach { put(it, flipped.getValue(it)) }
            }
        }
    }

    fun save(prefs: AppPrefs.Keyboard) {
        prefs.backgroundImage.setValue(image)
        prefs.backgroundColor.setValue(rgbHex(backColor))
        prefs.backgroundDim.setValue(dim)
        prefs.backgroundBlur.setValue(blur)
        prefs.keyOpacity.setValue(keyOpacity)
        prefs.keyColor.setValue(keyColor?.let(::rgbHex).orEmpty())
        prefs.functionalKeyColor.setValue(functionalKeyColor?.let(::rgbHex).orEmpty())
        prefs.candidateColor.setValue(candidateColor?.let(::rgbHex).orEmpty())
        prefs.candidateOpacity.setValue(candidateOpacity ?: -1)
        prefs.backgroundDimColor.setValue(dimTint?.let(::rgbHex).orEmpty())
        prefs.maskOpacity.setValue(maskOpacity)
        prefs.keyTextColor.setValue(keyText?.let(::rgbHex).orEmpty())
        prefs.functionalTextColor.setValue(functionalText?.let(::rgbHex).orEmpty())
        prefs.candidateTextColor.setValue(candidateText?.let(::rgbHex).orEmpty())
        prefs.chipColor.setValue(chipColor?.let(::rgbHex).orEmpty())
        prefs.chipOpacity.setValue(chipOpacity)
        prefs.chipCorner.setValue(chipCorner)
        prefs.chipStroke.setValue(chipStroke)
        prefs.chipStrokeColor.setValue(chipStrokeColor?.let(::rgbHex).orEmpty())
        prefs.keyMask.setValue(keyMask)
        prefs.gapColor.setValue(gapColor?.let(::rgbHex).orEmpty())
        prefs.keyCorner.setValue(corner)
        prefs.backgroundMode.setValue(background)
    }

    companion object {
        /** 面板里带按键底色的格子用的字色 */
        const val CAP_TEXT = "cap_text_color"

        /** 候选词的底色和描边颜色 */
        const val CHIP_BACK = "candidate_chip_back_color"
        const val CHIP_LINE = "candidate_chip_line_color"

        /** 候选词有底色或描边时，文字两侧留的空和两词之间各让出的一半间距，单位 dp */
        const val CHIP_PADDING = 8
        const val CHIP_GAP = 2

        private const val BLACK = 0xFF000000.toInt()
        private const val WHITE = 0xFFFFFFFF.toInt()
        private const val FUNCTIONAL_SHADE = 0.16f
        private const val SOLID_OPACITY = 50

        /** 角标、注释这类次要文字比正文淡一些 */
        private const val MINOR_TEXT_OPACITY = 70

        private val LETTER_TEXT_KEYS = listOf(
            "key_text_color", "key_symbol_color",
            "tkg", "taoe", "th1", "th2", "th3", "th4",
        )
        private val FUNCTIONAL_TEXT_KEYS = listOf(
            "off_key_text_color", "tenter", "tgn", "tbs",
        )

        val DIM_RANGE = 0..80
        val BLUR_RANGE = 0..25
        val OPACITY_RANGE = 0..100
        val CORNER_RANGE = 0..24
        val CHIP_CORNER_RANGE = 0..14
        val STROKE_RANGE = 0..4

        /** 键帽、面板里的格子和剪贴板条目共用的圆角，单位 dp */
        val cornerDp: Float get() = AppPrefs.defaultInstance().keyboard.keyCorner.getValue().coerceIn(CORNER_RANGE).toFloat()

        /** 影响样式的偏好，任何一项变了都要重新配色 */
        val PREF_KEYS = setOf(
            AppPrefs.Keyboard.BACKGROUND_MODE,
            AppPrefs.Keyboard.BACKGROUND_COLOR,
            AppPrefs.Keyboard.BACKGROUND_IMAGE,
            AppPrefs.Keyboard.BACKGROUND_DIM,
            AppPrefs.Keyboard.BACKGROUND_BLUR,
            AppPrefs.Keyboard.KEY_CORNER,
            AppPrefs.Keyboard.KEY_OPACITY,
            AppPrefs.Keyboard.KEY_COLOR,
            AppPrefs.Keyboard.FUNCTIONAL_KEY_COLOR,
            AppPrefs.Keyboard.CANDIDATE_COLOR,
            AppPrefs.Keyboard.CANDIDATE_OPACITY,
            AppPrefs.Keyboard.BACKGROUND_DIM_COLOR,
            AppPrefs.Keyboard.MASK_OPACITY,
            AppPrefs.Keyboard.KEY_TEXT_COLOR,
            AppPrefs.Keyboard.FUNCTIONAL_TEXT_COLOR,
            AppPrefs.Keyboard.CANDIDATE_TEXT_COLOR,
            AppPrefs.Keyboard.KEY_MASK,
            AppPrefs.Keyboard.GAP_COLOR,
            AppPrefs.Keyboard.CHIP_COLOR,
            AppPrefs.Keyboard.CHIP_OPACITY,
            AppPrefs.Keyboard.CHIP_CORNER,
            AppPrefs.Keyboard.CHIP_STROKE,
            AppPrefs.Keyboard.CHIP_STROKE_COLOR,
        )

        fun from(prefs: AppPrefs.Keyboard): KeyboardStyle {
            val image = prefs.backgroundImage.getValue()
            val color = parse(prefs.backgroundColor.getValue())
            // 图片或颜色用不了（如换机后只导入了设置）时退回内置背景
            val mode = when (prefs.backgroundMode.getValue()) {
                BackgroundMode.IMAGE -> if (KeyboardImage.exists(image)) BackgroundMode.IMAGE else BackgroundMode.DEFAULT
                BackgroundMode.COLOR -> if (color != null) BackgroundMode.COLOR else BackgroundMode.DEFAULT
                BackgroundMode.DEFAULT -> BackgroundMode.DEFAULT
            }
            return KeyboardStyle(
                background = mode,
                backColor = color ?: 0,
                image = image,
                dim = prefs.backgroundDim.getValue().coerceIn(DIM_RANGE),
                blur = prefs.backgroundBlur.getValue().coerceIn(BLUR_RANGE),
                keyOpacity = prefs.keyOpacity.getValue().coerceIn(OPACITY_RANGE),
                keyColor = parse(prefs.keyColor.getValue()),
                functionalKeyColor = parse(prefs.functionalKeyColor.getValue()),
                candidateColor = parse(prefs.candidateColor.getValue()),
                candidateOpacity = prefs.candidateOpacity.getValue().takeIf { it >= 0 }?.coerceIn(OPACITY_RANGE),
                dimTint = parse(prefs.backgroundDimColor.getValue()),
                maskOpacity = prefs.maskOpacity.getValue().coerceIn(OPACITY_RANGE),
                keyText = parse(prefs.keyTextColor.getValue()),
                functionalText = parse(prefs.functionalTextColor.getValue()),
                candidateText = parse(prefs.candidateTextColor.getValue()),
                chipColor = parse(prefs.chipColor.getValue()),
                chipOpacity = prefs.chipOpacity.getValue().coerceIn(OPACITY_RANGE),
                chipCorner = prefs.chipCorner.getValue().coerceIn(CHIP_CORNER_RANGE),
                chipStroke = prefs.chipStroke.getValue().coerceIn(STROKE_RANGE),
                chipStrokeColor = parse(prefs.chipStrokeColor.getValue()),
                keyMask = prefs.keyMask.getValue(),
                gapColor = parse(prefs.gapColor.getValue()),
                corner = prefs.keyCorner.getValue().coerceIn(CORNER_RANGE),
            )
        }

        /** #RRGGBB 或 #AARRGGBB（忽略透明度），其他写法返回 null */
        fun parse(text: String): Int? {
            val digits = text.trim().removePrefix("#")
            if (digits.length != 6 && digits.length != 8) return null
            if (!digits.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }) return null
            return digits.takeLast(6).toInt(16) or BLACK
        }

        fun rgbHex(color: Int): String = "#%06X".format(color and 0xFFFFFF)

        private fun hex(color: Int): String = "#%08X".format(color)

        private fun schemeName(dark: Boolean) = if (dark) BuiltinTheme.DARK_SCHEME else BuiltinTheme.LIGHT_SCHEME

        /** 感知亮度，0 到 1 */
        fun luma(color: Int): Float =
            (0.299f * (color shr 16 and 0xFF) + 0.587f * (color shr 8 and 0xFF) + 0.114f * (color and 0xFF)) / 255f

        fun isDark(color: Int): Boolean = luma(color) < 0.55f

        fun withOpacity(color: Int, percent: Int): Int =
            (color and 0xFFFFFF) or ((percent.coerceIn(0, 100) * 255 / 100f).roundToInt() shl 24)

        private fun mix(from: Int, to: Int, amount: Float): Int {
            fun channel(shift: Int): Int {
                val a = from shr shift and 0xFF
                val b = to shr shift and 0xFF
                return (a + (b - a) * amount).roundToInt() shl shift
            }
            return BLACK or channel(16) or channel(8) or channel(0)
        }
    }
}
