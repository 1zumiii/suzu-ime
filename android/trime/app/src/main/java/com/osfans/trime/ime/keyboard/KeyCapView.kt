/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.keyboard

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.Rect
import android.graphics.drawable.GradientDrawable
import android.os.SystemClock
import com.mikepenz.iconics.IconicsDrawable
import com.mikepenz.iconics.utils.sizePx
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.KeyRootsStyle
import com.osfans.trime.util.sp
import splitties.dimensions.dp

/** 单个按键：把手势转成对 [host] 的调用，并按传入的状态绘制 */
@SuppressLint("ViewConstructor")
class KeyCapView(
    context: Context,
    private val spec: KeySpec,
    private val host: KeyHost,
    /** 这一页的键可以标形码字根 */
    private val showsRoots: Boolean = false,
) : GestureFrame(context) {
    private var keyPressed = false
    private var holdingVoice = false
    private var heldAt = 0L

    override fun isPressed() = keyPressed

    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }
    private val cornerPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }
    private var icon: IconicsDrawable? = null
    private var iconName: String? = null
    private var voiceIcon: IconicsDrawable? = null
    private val location = intArrayOf(0, 0)
    private val bounds = Rect()
    private val t9Label = T9Label()
    private val rootsLabel by lazy { KeyRootsLabel() }
    private val rootPaint by lazy { Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER } }

    init {
        setWillNotDraw(false)
        isRepeatable = spec.repeats
        isSlideCursor = spec.slideCursor
        hasLongPress = spec.long != null
        hasDouble = spec.double != null || spec.isShift
        swipeBehaviors = buildSet {
            if (spec.swipeUp != null) add(KeyBehavior.SWIPE_UP)
            if (spec.swipeDown != null) add(KeyBehavior.SWIPE_DOWN)
            if (spec.swipeLeft != null) add(KeyBehavior.SWIPE_LEFT)
            if (spec.swipeRight != null) add(KeyBehavior.SWIPE_RIGHT)
        }
        if (spec.long == KeyCommand.HoldVoice) {
            minLongPressMs = VOICE_HOLD_MS
            // 正在打拼音时按久了也是选词
            longPressAllowed = { !host.state().composing }
        }
        // 长按退格：开始时候选区有拼音，这一次长按最多删光拼音，不接着删已经上屏的字
        if ((spec.command as? KeyCommand.Special)?.nav == Nav.Backspace) {
            onRepeatStart = {
                // 状态更新比连按慢半拍，只看“是否还在输入”会多删一个上屏的字，所以同时按拼音的字母数限定次数
                val startedComposing = host.state().composing
                var left = host.composingLength()
                val keepRepeating: () -> Boolean = { !startedComposing || (left-- > 0 && host.state().composing) }
                keepRepeating
            }
        }

        onPress = {
            setKeyPressed(true)
            host.onKeyDown(spec)
            val roots = keyRoots(host.state())?.all.orEmpty()
            showPreview(spec.previewText(host.state()), if (roots.isEmpty()) roots else KeyRootsLabel.visible(roots, rootPaint))
        }
        onRelease = { behavior, fromLongPress ->
            if (fromLongPress) {
                // 连按循环每一下都以 CLICK 送来；松手时补发的 LONG_CLICK 不再执行，否则会多删一个字或多移一格
                if (isRepeatable && behavior == KeyBehavior.CLICK) spec.activeCommand(host.state())?.let(host::run)
                releaseVoice(brief = SystemClock.uptimeMillis() - heldAt < VOICE_BRIEF_MS)
            } else {
                commandFor(behavior)?.let(host::run)
                setKeyPressed(false)
                host.dismissPreview(id)
            }
        }
        onSwipe = { behavior ->
            setKeyPressed(true)
            commandFor(behavior)?.defaultLabel(host.state())?.let(::showPreview)
        }
        onSlide = { delta, _, _ ->
            when {
                delta > 0 -> host.run(KeyCommand.Special(Nav.Right))
                delta < 0 -> host.run(KeyCommand.Special(Nav.Left))
            }
        }
        onLongClick = {
            spec.long?.let(host::run)
            // 按住说话时键帽一直是按下的样子，松手才弹起
            holdingVoice = spec.long == KeyCommand.HoldVoice
            heldAt = SystemClock.uptimeMillis()
            if (!holdingVoice) setKeyPressed(false)
            host.dismissPreview(id)
        }
        onCancel = {
            releaseVoice(brief = false)
            setKeyPressed(false)
            host.dismissPreview(id)
        }
    }

    private fun releaseVoice(brief: Boolean) {
        if (!holdingVoice) return
        holdingVoice = false
        setKeyPressed(false)
        host.run(KeyCommand.ReleaseVoice(brief))
    }

    private fun commandFor(behavior: KeyBehavior): KeyCommand? = when (behavior) {
        KeyBehavior.CLICK -> spec.activeCommand(host.state())
        KeyBehavior.DOUBLE_CLICK -> spec.double ?: if (spec.isShift) KeyCommand.ShiftLock else null
        KeyBehavior.SWIPE_UP -> spec.swipeUp
        KeyBehavior.SWIPE_DOWN -> spec.swipeDown
        KeyBehavior.SWIPE_LEFT -> spec.swipeLeft
        KeyBehavior.SWIPE_RIGHT -> spec.swipeRight
        else -> null
    }

    private fun setKeyPressed(pressed: Boolean) {
        if (keyPressed != pressed) {
            keyPressed = pressed
            invalidate()
        }
    }

    /** 这个键现在要标的字根，不标时为 null。编码以外的字母键也给空的一份，字母与旁边的键对齐 */
    private fun keyRoots(state: KeyState): KeyRoots? {
        val style = host.metrics.rootsStyle
        if (!showsRoots || style == KeyRootsStyle.LETTER || state.asciiMode) return null
        val key = (spec.command as? KeyCommand.Char)?.char ?: return null
        val table = KeyRoots.current
        return table[key] ?: KeyRoots.NONE.takeIf { table.isNotEmpty() && style == KeyRootsStyle.MAIN && key in 'a'..'z' }
    }

    private fun showPreview(text: String, roots: List<String> = emptyList()) {
        if (text.isEmpty()) return
        getLocationInWindow(location)
        bounds.set(location[0], location[1], location[0] + width, location[1] + height)
        val content = if (text.isIconFont) text else String(Character.toChars(text.codePointAt(0)))
        host.showPreview(id, content, bounds, roots)
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val state = host.state()
        val look = host.palette.lookFor(spec, keyPressed, spec.isShift && state.shifted)
        look.background?.let {
            val radius = dp(host.metrics.roundCorner)
            if (it is GradientDrawable) it.cornerRadius = radius
            // 拼音栏的内侧圆角延伸到各自的裁剪区外，三个触摸区域仍独立响应。
            val slot = (spec.composing as? KeyCommand.T9Pick)?.slot
            val top = if (slot != null && slot > 0) -radius.toInt() - 1 else paddingTop
            val bottom = if (slot != null && slot < T9.SLOTS - 1) height + radius.toInt() + 1 else height - paddingBottom
            it.setBounds(paddingLeft, top, width - paddingRight, bottom)
            host.imageCaps?.draw(canvas, this, it.bounds, radius)
            it.draw(canvas)
        }
        val label = spec.displayLabel(state)
        val corner = if (host.metrics.hideCorner) "" else spec.cornerLabel(state)
        if (spec.long == KeyCommand.HoldVoice) {
            drawVoiceLabel(canvas, label, look.text)
            return
        }
        if (spec.isT9 && label.isNotEmpty() && !label.isIconFont) {
            drawT9Text(canvas, label, corner, look)
            return
        }
        keyRoots(state)?.let {
            drawRoots(canvas, label, corner, it, look)
            return
        }
        if (label.isNotEmpty()) drawLabel(canvas, label, look.text)
        if (corner.isNotEmpty()) drawCorner(canvas, corner, look.corner, isTop = true)
        val hint = spec.hint.orEmpty()
        if (hint.isNotEmpty() && !host.metrics.hideHint) drawCorner(canvas, hint, look.corner, isTop = false)
    }

    private val centerX get() = (width - paddingLeft - paddingRight) / 2f + paddingLeft

    /** 按实际字形居中，给长音节和低高度键盘留出边距。 */
    private fun drawT9Text(canvas: Canvas, label: String, digit: String, look: KeyLook) {
        textPaint.color = look.text
        textPaint.typeface = host.metrics.keyTypeface
        textPaint.textSize = sp(T9Label.textSp(spec, label, host.metrics.longTextSp))
        cornerPaint.color = look.corner
        cornerPaint.typeface = host.metrics.cornerTypeface
        cornerPaint.textSize = sp(T9Label.DIGIT_SP)
        t9Label.draw(
            canvas, label, digit, centerX, height / 2f,
            maxWidth = (width - paddingLeft - paddingRight) * T9Label.WIDTH_SHARE,
            maxHeight = (height - paddingTop - paddingBottom) * T9Label.HEIGHT_SHARE,
            gap = dp(T9Label.GAP_DP), text = textPaint, corner = cornerPaint,
        )
    }

    private fun drawRoots(canvas: Canvas, label: String, corner: String, roots: KeyRoots, look: KeyLook) {
        val metrics = host.metrics
        textPaint.color = look.text
        textPaint.typeface = metrics.keyTypeface
        textPaint.textSize = sp(metrics.textSp)
        for (paint in arrayOf(cornerPaint, rootPaint)) {
            paint.color = look.corner
            paint.typeface = metrics.cornerTypeface
        }
        cornerPaint.textSize = sp(metrics.cornerSp)
        rootPaint.textSize = sp(if (metrics.rootsStyle == KeyRootsStyle.ALL) ROOT_ALL_SP else ROOT_MAX_SP)
        rootsLabel.draw(
            canvas, paddingLeft.toFloat(), paddingTop.toFloat(), width - paddingLeft - paddingRight, height - paddingTop - paddingBottom,
            label, corner, metrics.rootsStyle, roots, metrics, pad = dp(ROOT_PAD_DP), minRoot = dp(ROOT_MIN_DP),
            text = textPaint, cornerPaint = cornerPaint, root = rootPaint,
        )
    }

    private fun drawLabel(canvas: Canvas, label: String, color: Int) {
        val isIcon = label.isIconFont
        val size = sp(
            spec.textSp.takeIf { it > 0 }
                ?: if (label.length > 1 && !isIcon) host.metrics.longTextSp else host.metrics.textSp,
        )
        if (isIcon) {
            drawIcon(canvas, label, size.toInt(), color)
            return
        }
        textPaint.color = color
        textPaint.textSize = size
        textPaint.typeface = host.metrics.keyTypeface
        val metrics = textPaint.fontMetrics
        val centerY = (height - paddingTop - paddingBottom) / 2f + paddingTop
        canvas.drawText(label, centerX, centerY - (metrics.ascent + metrics.descent) / 2f, textPaint)
    }

    private fun drawIcon(canvas: Canvas, label: String, size: Int, color: Int) {
        val name = label.toIconName()
        val drawable = icon.takeIf { iconName == name }
            ?: IconicsDrawable(context, name).apply { sizePx = size }.also {
                icon = it
                iconName = name
            }
        drawable.colorFilter = PorterDuffColorFilter(color, PorterDuff.Mode.SRC_IN)
        val half = size / 2
        val cx = centerX.toInt()
        val cy = ((height - paddingTop - paddingBottom) / 2f + paddingTop).toInt()
        drawable.setBounds(cx - half, cy - half, cx + half, cy + half)
        drawable.draw(canvas)
    }

    /** 空格键：文字和右边的话筒合在一起居中，提示按住可以说话 */
    private fun drawVoiceLabel(canvas: Canvas, label: String, color: Int) {
        val textSize = sp(spec.textSp)
        textPaint.color = color
        textPaint.textSize = textSize
        textPaint.typeface = host.metrics.keyTypeface
        val textWidth = textPaint.measureText(label)
        val iconSize = textSize.toInt()
        val gap = dp(VOICE_ICON_GAP_DP)
        val left = centerX - (textWidth + gap + iconSize) / 2
        val centerY = (height - paddingTop - paddingBottom) / 2f + paddingTop
        val metrics = textPaint.fontMetrics
        canvas.drawText(label, left + textWidth / 2, centerY - (metrics.ascent + metrics.descent) / 2f, textPaint)
        val drawable = voiceIcon
            ?: IconicsDrawable(context, "ic@microphone".toIconName()).apply { sizePx = iconSize }.also { voiceIcon = it }
        drawable.colorFilter = PorterDuffColorFilter(color, PorterDuff.Mode.SRC_IN)
        val x = (left + textWidth + gap).toInt()
        val y = (centerY - iconSize / 2f).toInt()
        drawable.setBounds(x, y, x + iconSize, y + iconSize)
        drawable.draw(canvas)
    }

    private fun drawCorner(canvas: Canvas, text: String, color: Int, isTop: Boolean) {
        cornerPaint.color = color
        cornerPaint.textSize = sp(spec.cornerSp.takeIf { it > 0f } ?: host.metrics.cornerSp)
        cornerPaint.typeface = host.metrics.cornerTypeface
        val metrics = cornerPaint.fontMetrics
        val y = if (isTop) paddingTop - metrics.top else height - paddingBottom - metrics.bottom
        canvas.drawText(text, centerX, y, cornerPaint)
    }

    private companion object {
        /** 空格按得最多，长按听写要比别的键按得久 */
        const val VOICE_HOLD_MS = 500

        /** 开始听之后这么快就松手，当作误触 */
        const val VOICE_BRIEF_MS = 300L

        const val VOICE_ICON_GAP_DP = 4f

        /** 字根的字号范围，只排字根时可以大些；与键帽边缘、字母的间距 */
        const val ROOT_MAX_SP = 11f
        const val ROOT_ALL_SP = 15f
        const val ROOT_MIN_DP = 7f
        const val ROOT_PAD_DP = 2f
    }
}
