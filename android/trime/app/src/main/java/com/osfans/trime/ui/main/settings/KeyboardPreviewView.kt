/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main.settings

import android.annotation.SuppressLint
import android.content.Context
import com.osfans.trime.R
import android.content.res.Resources
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.Path
import android.graphics.PorterDuffColorFilter
import android.graphics.PorterDuffXfermode
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Typeface
import android.view.View
import androidx.annotation.Keep
import com.mikepenz.iconics.IconicsDrawable
import com.mikepenz.iconics.utils.sizePx
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.PreferenceDelegate
import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.data.theme.ColorScheme
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.ime.keyboard.EnterLabel
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.KeyRect
import com.osfans.trime.ime.keyboard.KeySpec
import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.ime.keyboard.T9Label
import com.osfans.trime.ime.keyboard.Tone
import com.osfans.trime.ime.keyboard.cornerLabel
import com.osfans.trime.ime.keyboard.displayLabel
import com.osfans.trime.ime.keyboard.isIconFont
import com.osfans.trime.ime.keyboard.layoutPage
import com.osfans.trime.ime.keyboard.toIconName
import com.osfans.trime.suzu.settings.RankSettings
import com.osfans.trime.suzu.settings.ShuangpinPrefs
import com.osfans.trime.util.isNightMode

/** 从左往右排，[room] 里放得下前几个；放不下的从最后开始省去 */
internal fun fitting(widths: List<Float>, room: Float): Int {
    var used = 0f
    return widths.takeWhile { used += it; used <= room }.size
}

/** 示意图用深色还是浅色 */
internal fun KeyboardStyle.shownDark(prefs: AppPrefs.Keyboard): Boolean =
    forcedDark ?: when (prefs.colorMode.getValue()) {
        // 设置页可以单独选深浅，键盘跟的是系统
        AppPrefs.Keyboard.ColorMode.FOLLOW_SYSTEM -> Resources.getSystem().configuration.isNightMode()
        AppPrefs.Keyboard.ColorMode.LIGHT -> false
        AppPrefs.Keyboard.ColorMode.DARK -> true
    }

/**
 * 虚拟键盘设置页顶部的示意图：用主键盘的真实布局，按当前的配色、背景、按键样式、键盘高度、
 * 垂直间距和按键提示，等比缩小画出按键区。设置改了立即重画，不画工具栏和候选栏。
 */
@SuppressLint("ViewConstructor")
open class KeyboardPreviewView(context: Context) : View(context) {
    protected val prefs = AppPrefs.defaultInstance().keyboard
    private val page = Pages.sample(nineKey)
    private val t9Label = T9Label()
    private val style = BuiltinTheme.theme.style
    private val state = KeyState(enterLabel = "ic@keyboard_return")

    private val keyTypeface: Typeface = runCatching { BuiltinTheme.theme.fonts.key }.getOrDefault(Typeface.DEFAULT)
    private val cornerTypeface: Typeface = runCatching { BuiltinTheme.theme.fonts.symbol }.getOrDefault(Typeface.DEFAULT)

    private val keyPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    protected val imagePaint = Paint(Paint.FILTER_BITMAP_FLAG)
    protected val cardRadius = resources.getDimension(R.dimen.settings_card_radius)
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }
    private val cornerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }
    private val rect = RectF()
    private val chip = RectF()
    private val card = Path()
    private val crop = Rect()

    /** 候选栏和两组键帽在视图里的位置，点选时用 */
    protected val barRect = RectF()
    protected val letterCaps = ArrayList<RectF>()
    protected val funcCaps = ArrayList<RectF>()

    /** 要画的样式，编辑器里换成正在编辑的那份 */
    protected open val look: KeyboardStyle get() = KeyboardStyle.from(prefs)

    /** 竖屏键盘的实际宽度，像素 */
    protected open val screenWidth: Int get() = resources.displayMetrics.widthPixels

    /** 按键区上方的候选栏和下方的留白，设置页的示意图不画 */
    protected open val barDp = 0f
    protected open val footDp = 0f

    /** 按键区四周留一点边，靠边的键不被卡片圆角切到 */
    protected open val insetDp = 6f

    /** 非空时，把空格键的“拼音”替换成画板图标 + 此提示文案 */
    var spaceEntryLabel: String? = null

    private val icons = HashMap<String, IconicsDrawable>()

    @Keep
    private val onChange = PreferenceDelegate.OnChangeListener<Any> { _, _ ->
        requestLayout()
        invalidate()
    }

    init {
        listOf(prefs.keyboardHeight, prefs.keyVerticalGap, prefs.colorMode, prefs.hideKeySymbol, prefs.hideKeyHint)
            .forEach { it.registerOnChangeListener(onChange) }
        KeyboardStyle.PREF_KEYS.forEach { prefs.preferenceDelegates[it]?.registerOnChangeListener(onChange) }
    }

    /** 示意图宽度和屏幕宽度之比，键盘的高度、间距和字号都按它缩小 */
    private val scale: Float
        get() = if (width > 0) (width - 2 * dp(insetDp)) / screenWidth else 1f

    protected fun dp(v: Float) = v * resources.displayMetrics.density

    private fun sp(v: Float) = v * resources.displayMetrics.scaledDensity

    /** 整块键盘的高宽比，连下方的留白。背景图按它取景 */
    val ratio: Float
        get() = dp(prefs.keyboardHeight.getValue() + barDp + footDp) / screenWidth

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(w, cardHeight(w.toFloat()).toInt())
    }

    /** 画出来的部分的高宽比：下方的留白不画 */
    protected val shownRatio: Float get() = dp(prefs.keyboardHeight.getValue() + barDp) / screenWidth

    /** 四周留出边距后，里面仍按实际键盘的比例 */
    protected fun cardHeight(w: Float): Float = dp(insetDp).let { (w - 2 * it) * shownRatio + 2 * it }

    /** 背景图铺满的范围。不画的留白也算在内，超出卡片的由卡片裁掉 */
    private fun imageArea() = RectF(0f, 0f, width.toFloat(), maxOf(height.toFloat(), width * ratio))

    protected fun isDark(look: KeyboardStyle): Boolean = look.shownDark(prefs)

    /** 卡片边上一圈淡淡的亮线，深色主题放在深色页面上也分得开 */
    protected fun drawEdge(canvas: Canvas) {
        val line = dp(1f)
        keyPaint.style = Paint.Style.STROKE
        keyPaint.strokeWidth = line
        keyPaint.color = 0x12FFFFFF
        rect.set(line / 2, line / 2, width - line / 2, height - line / 2)
        canvas.drawRoundRect(rect, cardRadius - line / 2, cardRadius - line / 2, keyPaint)
        keyPaint.style = Paint.Style.FILL
    }

    private fun drawBackground(canvas: Canvas, look: KeyboardStyle, color: Int) {
        rect.set(0f, 0f, width.toFloat(), height.toFloat())
        if (look.background != AppPrefs.Keyboard.BackgroundMode.IMAGE || look.masked) {
            keyPaint.color = color
            canvas.drawRoundRect(rect, cardRadius, cardRadius, keyPaint)
            return
        }
        card.rewind()
        card.addRoundRect(rect, cardRadius, cardRadius, Path.Direction.CW)
        canvas.save()
        canvas.clipPath(card)
        drawImage(canvas, look, imageArea())
        canvas.drawColor(look.dimColor)
        canvas.restore()
    }

    /** 图片只透过键帽显示：先画出键帽的形状，再把整张图叠进去 */
    private fun drawMasked(canvas: Canvas, look: KeyboardStyle, caps: List<RectF>, radius: Float) {
        rect.set(0f, 0f, width.toFloat(), height.toFloat())
        val layer = canvas.saveLayer(rect, null)
        keyPaint.color = Color.BLACK
        caps.forEach { canvas.drawRoundRect(it, radius, radius, keyPaint) }
        imagePaint.xfermode = PorterDuffXfermode(PorterDuff.Mode.SRC_IN)
        drawImage(canvas, look, imageArea())
        imagePaint.xfermode = null
        canvas.drawColor(look.dimColor, PorterDuff.Mode.SRC_ATOP)
        canvas.restoreToCount(layer)
    }

    protected open fun drawImage(canvas: Canvas, look: KeyboardStyle, target: RectF) {
        KeyboardImage.bitmap(look)?.let { drawFilled(canvas, it, target) }
    }

    /** 和键盘上一样，居中裁满 */
    protected fun drawFilled(canvas: Canvas, image: Bitmap, target: RectF) {
        val k = maxOf(target.width() / image.width, target.height() / image.height)
        val w = (target.width() / k).toInt()
        val h = (target.height() / k).toInt()
        val x = (image.width - w) / 2
        val y = (image.height - h) / 2
        crop.set(x, y, x + w, y + h)
        canvas.drawBitmap(image, crop, target, imagePaint)
    }

    private fun drawBar(canvas: Canvas, look: KeyboardStyle, s: ColorScheme, k: Float, barHeight: Float, inset: Float) {
        keyPaint.color = s.color("candidate_background", "back_color")
        canvas.save()
        card.rewind()
        card.addRoundRect(0f, 0f, width.toFloat(), height.toFloat(), cardRadius, cardRadius, Path.Direction.CW)
        canvas.clipPath(card)
        canvas.drawRect(0f, 0f, width.toFloat(), barHeight, keyPaint)
        canvas.restore()
        textPaint.typeface = keyTypeface
        textPaint.textSize = sp(style.candidateTextSize) * k
        val m = textPaint.fontMetrics
        val pad = dp((KeyboardStyle.CHIP_PADDING + KeyboardStyle.CHIP_GAP).toFloat()) * k
        val middle = (inset + barHeight) / 2
        var x = inset + pad
        textPaint.color = s.color("candidate_text_color", "text_color")
        val widths = SAMPLE.map { textPaint.measureText(it) + 2 * pad }
        SAMPLE.take(fitting(widths, width - 2 * inset - pad)).forEachIndexed { i, word ->
            val w = widths[i]
            if (look.chipShown) drawChip(canvas, look, s, k, x, x + w, middle)
            canvas.drawText(word, x + w / 2, middle - (m.ascent + m.descent) / 2, textPaint)
            x += w
        }
    }

    private fun drawChip(canvas: Canvas, look: KeyboardStyle, s: ColorScheme, k: Float, left: Float, right: Float, middle: Float) {
        val gap = dp(KeyboardStyle.CHIP_GAP.toFloat()) * k
        val half = dp(style.candidateViewHeight / 2f) * k
        val line = dp(look.chipStroke.toFloat()) * k
        val radius = dp(look.chipCorner.toFloat()) * k
        chip.set(left + gap, middle - half, right - gap, middle + half)
        keyPaint.color = s.color(KeyboardStyle.CHIP_BACK, "back_color")
        canvas.drawRoundRect(chip, radius, radius, keyPaint)
        if (line <= 0) return
        chip.inset(line / 2, line / 2)
        keyPaint.color = s.color(KeyboardStyle.CHIP_LINE, "text_color")
        keyPaint.style = Paint.Style.STROKE
        keyPaint.strokeWidth = line
        canvas.drawRoundRect(chip, radius, radius, keyPaint)
        keyPaint.style = Paint.Style.FILL
    }

    private fun ColorScheme.color(name: String?, fallback: String): Int =
        runCatching { Color.parseColor(this[name] ?: this.getValue(fallback)) }.getOrDefault(Color.TRANSPARENT)

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val look = look
        val dark = isDark(look)
        val s = look.scheme(dark) + look.capText(dark)
        val k = scale
        val gapX = dp(style.horizontalGap.toFloat()) * k / 2
        val fullGapY = dp(prefs.keyVerticalGap.getValue().toFloat()) * k / 2
        val gapY = if (page.id == Pages.T9) minOf(fullGapY, gapX * 3 / 2) else fullGapY
        val radius = dp(look.corner.toFloat()) * k
        // 整块键盘的底色，圆角卡片
        drawBackground(canvas, look, s.color("keyboard_back_color", "keyboard_back_color"))
        val inset = dp(insetDp)
        // 候选栏的底色铺到卡片上沿，字让出边距
        val barHeight = if (barDp > 0) inset + dp(barDp) * k else 0f
        if (barHeight > 0) {
            barRect.set(0f, 0f, width.toFloat(), barHeight)
            drawBar(canvas, look, s, k, barHeight, inset)
        } else {
            barRect.setEmpty()
        }
        val top = if (barHeight > 0) barHeight else inset
        letterCaps.clear()
        funcCaps.clear()
        val keys = layoutPage(page, (width - 2 * inset).toInt(), (height - top - inset).toInt())
        if (look.masked) {
            val caps = keys.filter { pickSlot(it.spec) <= 0 }.map {
                RectF(it.x + gapX, it.y + gapY, it.x + it.width - gapX, capBottom(it, keys) - gapY).apply { offset(inset, top) }
            }
            drawMasked(canvas, look, caps, radius)
        }
        canvas.save()
        canvas.translate(inset, top)
        for (key in keys) {
            val spec = key.spec
            val isFunc = isFunctionalKey(spec)
            rect.set(key.x + gapX, key.y + gapY, key.x + key.width - gapX, key.y + key.height - gapY)
            val fallbackBack = if (isFunc) "off_key_back_color" else "key_back_color"
            keyPaint.color = s.color(spec.tone.back, fallbackBack)
            // 九键的拼音栏三格连成一整条，由第一格画
            if (Color.alpha(keyPaint.color) > 0 && pickSlot(spec) <= 0) {
                chip.set(rect.left, rect.top, rect.right, capBottom(key, keys) - gapY)
                canvas.drawRoundRect(chip, radius, radius, keyPaint)
            }
            val hitRect = RectF(rect).apply { offset(inset, top) }
            if (isFunc) funcCaps += hitRect else letterCaps += hitRect

            val fallbackText = if (isFunc) "off_key_text_color" else "key_text_color"
            val textColor = s.color(spec.tone.text, fallbackText)
            val label = spec.displayLabel(state).let { if (it == EnterLabel) state.enterLabel else it }
            val size = sp(
                spec.textSp.takeIf { it > 0 }
                    ?: if (label.length > 1 && !label.isIconFont) style.keyLongTextSize else style.keyTextSize,
            ) * k
            val entryText = if (spec.tone == Tone.Kg) spaceEntryLabel else null
            if (!entryText.isNullOrEmpty()) {
                val entrySize = sp(14f) * k
                textPaint.color = textColor
                textPaint.textSize = entrySize
                textPaint.typeface = keyTypeface
                val iconSize = (entrySize * 1.15f).toInt().coerceAtLeast(1)
                val gap = dp(5f) * k
                val textW = textPaint.measureText(entryText)
                val totalW = iconSize + gap + textW
                val startX = rect.centerX() - totalW / 2f
                val icon = icons.getOrPut("palette_outline") { IconicsDrawable(context, "cmd_palette_outline") }
                icon.sizePx = iconSize
                icon.colorFilter = PorterDuffColorFilter(textColor, PorterDuff.Mode.SRC_IN)
                val iconTop = (rect.centerY() - iconSize / 2f).toInt()
                icon.setBounds(startX.toInt(), iconTop, startX.toInt() + iconSize, iconTop + iconSize)
                icon.draw(canvas)
                val m = textPaint.fontMetrics
                canvas.drawText(entryText, startX + iconSize + gap + textW / 2f, rect.centerY() - (m.ascent + m.descent) / 2f, textPaint)
            } else if (spec.isT9 && label.isNotEmpty() && !label.isIconFont) {
                drawT9(canvas, spec, label, textColor, s.color(cornerColor(isFunc, s), "key_text_color"), k)
                continue
            } else if (label.isIconFont) {
                val icon = icons.getOrPut(label) { IconicsDrawable(context, label.toIconName()) }
                icon.sizePx = size.toInt()
                icon.colorFilter = PorterDuffColorFilter(textColor, PorterDuff.Mode.SRC_IN)
                val half = size.toInt() / 2
                icon.setBounds(rect.centerX().toInt() - half, rect.centerY().toInt() - half, rect.centerX().toInt() + half, rect.centerY().toInt() + half)
                icon.draw(canvas)
            } else if (label.isNotEmpty()) {
                textPaint.color = textColor
                textPaint.textSize = size
                textPaint.typeface = keyTypeface
                val m = textPaint.fontMetrics
                canvas.drawText(label, rect.centerX(), rect.centerY() - (m.ascent + m.descent) / 2f, textPaint)
            }

            val corner = spec.cornerLabel(state)
            if (corner.isNotEmpty() && !prefs.hideKeySymbol.getValue()) {
                cornerPaint.color = s.color(cornerColor(isFunc, s), "key_text_color")
                cornerPaint.textSize = sp(spec.cornerSp.takeIf { it > 0f } ?: style.symbolTextSize) * k
                cornerPaint.typeface = cornerTypeface
                canvas.drawText(corner, rect.centerX(), rect.top - cornerPaint.fontMetrics.top, cornerPaint)
            }
        }
        canvas.restore()
    }

    private fun cornerColor(functional: Boolean, s: ColorScheme) =
        if (functional && "off_key_symbol_color" in s) "off_key_symbol_color" else "key_symbol_color"

    /** 九键拼音栏的第几格，其他键是 -1 */
    private fun pickSlot(spec: KeySpec) = (spec.composing as? KeyCommand.T9Pick)?.slot ?: -1

    /** 键帽所占的格子的下沿；拼音栏的第一格一直到最后一格 */
    private fun capBottom(key: KeyRect, keys: List<KeyRect>): Int =
        (if (pickSlot(key.spec) == 0) keys.last { pickSlot(it.spec) >= 0 } else key).run { y + height }

    private fun drawT9(canvas: Canvas, spec: KeySpec, label: String, color: Int, digitColor: Int, k: Float) {
        textPaint.color = color
        textPaint.typeface = keyTypeface
        textPaint.textSize = sp(T9Label.textSp(spec, label, style.keyLongTextSize)) * k
        cornerPaint.color = digitColor
        cornerPaint.typeface = cornerTypeface
        cornerPaint.textSize = sp(T9Label.DIGIT_SP) * k
        val digit = if (prefs.hideKeySymbol.getValue()) "" else spec.cornerLabel(state)
        t9Label.draw(
            canvas, label, digit, rect.centerX(), rect.centerY(),
            maxWidth = rect.width() * T9Label.WIDTH_SHARE, maxHeight = rect.height() * T9Label.HEIGHT_SHARE,
            gap = dp(T9Label.GAP_DP) * k, text = textPaint, corner = cornerPaint,
        )
        // 其他地方都按居中画字
        textPaint.textAlign = Paint.Align.CENTER
    }

    private fun isFunctionalKey(spec: KeySpec): Boolean =
        spec.functional || spec.tone == Tone.Gn || spec.tone == Tone.Bs || spec.tone == Tone.Enter

    companion object {
        private val SAMPLE = listOf("方寸", "绘境", "Lite", "背景", "候选", "预设")

        /** 示意图画九键还是 26 键，之后新建的示意图生效 */
        private var nineKey = false

        /** 按设置里的九键开关决定画哪种，返回是否变了。打开有示意图的界面时调用 */
        fun syncLayout(): Boolean {
            val on = runCatching { RankSettings.loadAll()[ShuangpinPrefs.KEY_T9] == 1.0 }.getOrDefault(false)
            return (on != nineKey).also { nineKey = on }
        }
    }
}
