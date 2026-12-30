// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.GradientDrawable
import android.text.InputType
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.graphics.ColorUtils
import com.google.android.material.R as MR
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor
import kotlin.math.abs
import kotlin.math.roundToInt

internal fun Context.px(dp: Int) = (dp * resources.displayMetrics.density).toInt()

internal fun Context.dpf(dp: Float) = dp * resources.displayMetrics.density

internal fun Context.label(text: CharSequence, size: Float = 13f, color: Int = themeColor(MR.attr.colorOnSurface)) = TextView(this).apply {
    this.text = text
    setTextSize(TypedValue.COMPLEX_UNIT_SP, size)
    setTextColor(color)
}

internal fun Context.iconButton(
    icon: String,
    description: CharSequence,
    iconDp: Int = 18,
    onClick: (View) -> Unit,
) = ImageView(this).apply {
    setImageDrawable(mdi(icon, themeColor(MR.attr.colorOnSurface), iconDp))
    scaleType = ImageView.ScaleType.CENTER
    contentDescription = description
    val ripple = TypedValue()
    context.theme.resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, ripple, true)
    setBackgroundResource(ripple.resourceId)
    setOnClickListener(onClick)
}

/** 精致细轨滑块：5dp 胶囊轨道 + 14dp 圆形拉手，可选彩虹色相底轨 */
internal class SlimSlider(
    context: Context,
    private val range: IntRange,
    initial: Int,
    private val rainbow: Boolean = false,
    private val onChange: (Int) -> Unit,
    private val onEnd: () -> Unit,
) : View(context) {
    var value: Int = initial.coerceIn(range)
        set(v) {
            val clamped = v.coerceIn(range)
            if (field != clamped) {
                field = clamped
                invalidate()
            }
        }

    var dragging = false
        private set
    private val primary = context.themeColor(androidx.appcompat.R.attr.colorPrimary)
    private val trackBg = ColorUtils.setAlphaComponent(context.themeColor(MR.attr.colorOnSurface), 0x28)
    private val thumbStroke = context.themeColor(MR.attr.colorSurface)

    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val activePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = primary }
    private val thumbFillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }
    private val thumbRingPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = context.dpf(2f)
        color = primary
    }
    private val rect = RectF()
    private val padX = context.dpf(9f)
    private val trackH = context.dpf(5f)
    private val thumbR = context.dpf(7f)
    private val thumbRActive = context.dpf(8.5f)
    private var lastWidth = 0
    private val slop = ViewConfiguration.get(context).scaledTouchSlop
    private var downX = 0f
    private var downY = 0f
    private var moved = false

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        val h = context.px(32)
        setMeasuredDimension(w, resolveSize(h, heightMeasureSpec))
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val cy = height / 2f
        val left = padX
        val right = (w - padX).coerceAtLeast(left + 1f)
        val span = (right - left).coerceAtLeast(1f)
        val frac = (value - range.first).toFloat() / (range.last - range.first).coerceAtLeast(1)
        val cx = left + span * frac
        val r = trackH / 2f

        if (rainbow) {
            if (lastWidth != width) {
                lastWidth = width
                trackPaint.shader = LinearGradient(left, cy, right, cy, HUE_COLORS, null, Shader.TileMode.CLAMP)
            }
            rect.set(left, cy - r, right, cy + r)
            canvas.drawRoundRect(rect, r, r, trackPaint)
        } else {
            trackPaint.shader = null
            trackPaint.color = trackBg
            rect.set(left, cy - r, right, cy + r)
            canvas.drawRoundRect(rect, r, r, trackPaint)
            if (cx > left) {
                rect.set(left, cy - r, cx, cy + r)
                canvas.drawRoundRect(rect, r, r, activePaint)
            }
        }

        val radius = if (dragging) thumbRActive else thumbR
        if (rainbow) {
            thumbFillPaint.color = Color.HSVToColor(floatArrayOf(value.toFloat(), 1f, 1f))
            thumbRingPaint.color = Color.WHITE
        } else {
            thumbFillPaint.color = thumbStroke
            thumbRingPaint.color = primary
        }
        canvas.drawCircle(cx, cy, radius, thumbFillPaint)
        canvas.drawCircle(cx, cy, radius - thumbRingPaint.strokeWidth / 2f, thumbRingPaint)
    }

    /** [pressed] 是点一下或刚开始拖，值没变也上报：默认色的滑块停在哪，点那里就能选定 */
    private fun updateFromX(x: Float, pressed: Boolean = false) {
        val left = padX
        val right = (width - padX).coerceAtLeast(left + 1f)
        val frac = ((x - left) / (right - left)).coerceIn(0f, 1f)
        val next = (range.first + frac * (range.last - range.first)).roundToInt().coerceIn(range)
        if (pressed || next != value) {
            value = next
            onChange(next)
        }
    }

    /** 横着拖或点一下才改值；竖着滑是在滚动页面，由外层接走 */
    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (!isEnabled) return false
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downX = event.x
                downY = event.y
                moved = false
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = abs(event.x - downX)
                val dy = abs(event.y - downY)
                if (dx > slop || dy > slop) moved = true
                if (dragging) {
                    updateFromX(event.x)
                } else if (dx > slop && dx > dy) {
                    parent?.requestDisallowInterceptTouchEvent(true)
                    dragging = true
                    updateFromX(event.x, pressed = true)
                    invalidate()
                }
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                if (event.actionMasked == MotionEvent.ACTION_UP && !moved) {
                    dragging = true
                    updateFromX(event.x, pressed = true)
                }
                if (dragging) {
                    dragging = false
                    invalidate()
                    onEnd()
                }
                return true
            }
        }
        return super.onTouchEvent(event)
    }

    private companion object {
        val HUE_COLORS = intArrayOf(
            0xFFFF4D4D.toInt(),
            0xFFFFD84D.toInt(),
            0xFF52E06B.toInt(),
            0xFF4DD8FF.toInt(),
            0xFF5C7CFF.toInt(),
            0xFFD95CFF.toInt(),
            0xFFFF4D4D.toInt(),
        )
    }
}

/** 精致圆角矩形分段选择器（compact=true 时自适应宽度，适合放在行内工具栏右侧） */
internal fun Context.segmentBar(
    labels: List<CharSequence>,
    selected: Int,
    compact: Boolean = false,
    onSelect: (Int) -> Unit,
): View {
    val primary = themeColor(androidx.appcompat.R.attr.colorPrimary)
    val onPrimary = themeColor(MR.attr.colorOnPrimary)
    val onSurface = themeColor(MR.attr.colorOnSurfaceVariant)
    val containerBg = ColorUtils.setAlphaComponent(themeColor(MR.attr.colorOnSurface), 0x16)
    val bar = LinearLayout(this).apply {
        orientation = LinearLayout.HORIZONTAL
        val p = px(2)
        setPadding(p, p, p, p)
        background = GradientDrawable().apply {
            cornerRadius = dpf(8f)
            setColor(containerBg)
        }
    }
    val buttons = ArrayList<TextView>()
    fun render(active: Int) {
        buttons.forEachIndexed { idx, tv ->
            val on = idx == active
            tv.setTextColor(if (on) onPrimary else onSurface)
            tv.background = if (on) {
                GradientDrawable().apply {
                    cornerRadius = dpf(6f)
                    setColor(primary)
                }
            } else {
                null
            }
        }
    }
    val itemH = px(22)
    val itemPadH = if (compact) px(10) else px(6)
    labels.forEachIndexed { idx, text ->
        val tv = TextView(this).apply {
            this.text = text
            gravity = Gravity.CENTER
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
            includeFontPadding = false
            setPadding(itemPadH, 0, itemPadH, 0)
            setOnClickListener {
                render(idx)
                onSelect(idx)
            }
        }
        buttons += tv
        val lp = if (compact) {
            LinearLayout.LayoutParams(WRAP_CONTENT, itemH)
        } else {
            LinearLayout.LayoutParams(0, itemH, 1f)
        }
        bar.addView(tv, lp)
    }
    render(selected)
    return bar
}

/** 轻量无框圆角小操作按钮（小图标 + 短文案，总高 26dp） */
internal fun Context.actionChip(
    icon: String,
    text: CharSequence,
    onClick: () -> Unit,
): View {
    val fg = themeColor(MR.attr.colorOnSurface)
    val bg = ColorUtils.setAlphaComponent(fg, 0x14)
    return LinearLayout(this).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        setPadding(px(9), 0, px(10), 0)
        background = GradientDrawable().apply {
            cornerRadius = dpf(8f)
            setColor(bg)
        }
        addView(
            ImageView(context).apply {
                setImageDrawable(context.mdi(icon, fg, 14))
            },
            LinearLayout.LayoutParams(px(14), px(14)).apply { marginEnd = px(4) },
        )
        addView(
            TextView(context).apply {
                this.text = text
                setTextSize(TypedValue.COMPLEX_UNIT_SP, 12f)
                setTextColor(fg)
                includeFontPadding = false
            },
        )
        setOnClickListener { onClick() }
    }
}

/** 输入一个值。横屏时不让输入法铺满全屏，仍能看到编辑器 */
internal fun Context.askValue(title: CharSequence, value: String, number: Boolean, onValue: (String) -> Unit) {
    val field = EditText(this).apply {
        setText(value)
        selectAll()
        isSingleLine = true
        inputType = if (number) InputType.TYPE_CLASS_NUMBER else InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI or EditorInfo.IME_ACTION_DONE
    }
    val body = FrameLayout(this).apply {
        setPadding(px(24), px(8), px(24), 0)
        addView(field)
    }
    MaterialAlertDialogBuilder(this)
        .setTitle(title)
        .setView(body)
        .setNegativeButton(android.R.string.cancel, null)
        .setPositiveButton(android.R.string.ok) { _, _ -> onValue(field.text.toString()) }
        .show()
    field.requestFocus()
}

/** 一行数值：名称、细轨滑块、减、数字（点按可输入）、加 */
@SuppressLint("ViewConstructor")
internal class ValueRow(
    context: Context,
    private val name: CharSequence,
    value: Int,
    private val range: IntRange,
    private val unit: String,
    private val step: Int,
    private val onChange: (Int) -> Unit,
    private val onEnd: () -> Unit,
) : LinearLayout(context) {
    private var now = value.coerceIn(range)
    private val reading = context.label("", 12.5f, color = context.themeColor(androidx.appcompat.R.attr.colorPrimary)).apply { gravity = Gravity.CENTER }
    private val slider = SlimSlider(context, range, now, onChange = { set(it) }, onEnd = onEnd).apply { contentDescription = name }
    private val parts: List<View>

    init {
        gravity = Gravity.CENTER_VERTICAL
        val less = context.iconButton("minus", context.getString(R.string.studio_less, name), iconDp = 15) { nudge(-step) }
        val more = context.iconButton("plus", context.getString(R.string.studio_more, name), iconDp = 15) { nudge(step) }
        parts = listOf(slider, less, reading, more)
        addView(context.label(name, 12.5f), LayoutParams(context.px(68), WRAP_CONTENT))
        addView(slider, LayoutParams(0, WRAP_CONTENT, 1f))
        addView(less, LayoutParams(context.px(28), context.px(32)))
        addView(reading, LayoutParams(context.px(44), context.px(32)))
        addView(more, LayoutParams(context.px(28), context.px(32)))
        reading.setOnClickListener {
            context.askValue(name, now.toString(), number = true) { text ->
                text.toIntOrNull()?.let {
                    set(it)
                    onEnd()
                }
            }
        }
        reading.text = "$now$unit"
    }

    /** 值在别处变了，只更新显示；null 是现在不能调 */
    fun show(value: Int?) {
        parts.forEach { it.isEnabled = value != null }
        alpha = if (value == null) 0.4f else 1f
        if (value == null || slider.dragging) return
        now = value.coerceIn(range)
        slider.value = now
        reading.text = "$now$unit"
    }

    private fun set(v: Int) {
        now = v.coerceIn(range)
        slider.value = now
        reading.text = "$now$unit"
        onChange(now)
    }

    private fun nudge(by: Int) {
        set(now + by)
        onEnd()
    }
}

/** 选颜色：一排紧凑色块，下面是色相（彩虹轨）、饱和度、明度细轨滑块和可输入的色值。[builtin] 不为空时最前面多一个“默认”，没选颜色时滑块停在它给的颜色上 */
internal class ColorPanel(
    context: Context,
    private val swatches: List<String>,
    initial: Int?,
    private val builtin: (() -> Int)?,
    private val onColor: (Int?) -> Unit,
    private val onEnd: () -> Unit,
) : LinearLayout(context) {
    private var color: Int? = initial
    private val hsv = FloatArray(3)
    private val sliders: List<SlimSlider>
    private val code = context.label("", 12.5f, color = context.themeColor(androidx.appcompat.R.attr.colorPrimary))
    private val row = LinearLayout(context)
    private val chips = ArrayList<Pair<Int?, GradientDrawable>>()

    init {
        orientation = VERTICAL
        if (builtin != null) chip(null)
        swatches.mapNotNull(KeyboardStyle::parse).forEach(::chip)
        addView(HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            isHorizontalFadingEdgeEnabled = true
            setFadingEdgeLength(context.px(16))
            addView(row)
        })
        val specs = listOf(
            Triple(R.string.color_hue, 0..360, true),
            Triple(R.string.color_saturation, 0..100, false),
            Triple(R.string.color_brightness, 0..100, false),
        )
        sliders = specs.map { (name, range, isHue) ->
            SlimSlider(context, range, 0, rainbow = isHue, onChange = { dragged(isHue) }, onEnd = onEnd).apply {
                contentDescription = context.getString(name)
            }
        }
        specs.forEachIndexed { i, (name, _, _) ->
            addView(LinearLayout(context).apply {
                gravity = Gravity.CENTER_VERTICAL
                addView(context.label(context.getString(name), 12.5f), LayoutParams(context.px(68), WRAP_CONTENT))
                addView(sliders[i], LayoutParams(0, WRAP_CONTENT, 1f))
                if (i == 0) {
                    code.gravity = Gravity.CENTER
                    addView(code, LayoutParams(context.px(76), context.px(32)))
                } else {
                    addView(View(context), LayoutParams(context.px(76), 1))
                }
            })
        }
        code.setOnClickListener {
            context.askValue(context.getString(R.string.color_value), KeyboardStyle.rgbHex(shown), number = false) { text ->
                KeyboardStyle.parse(text)?.let(::pick)
            }
        }
        show()
    }

    private fun chip(value: Int?) {
        val shape = GradientDrawable().apply {
            shape = GradientDrawable.OVAL
            setColor(value ?: Color.TRANSPARENT)
        }
        chips += value to shape
        val view = ImageView(context).apply {
            background = shape
            scaleType = ImageView.ScaleType.CENTER
            if (value == null) setImageDrawable(context.mdi("palette_outline", context.themeColor(MR.attr.colorOnSurface), 16))
            contentDescription = value?.let(KeyboardStyle::rgbHex) ?: context.getString(R.string.default_)
            setOnClickListener { pick(value) }
        }
        row.addView(view, LayoutParams(context.px(28), context.px(28)).apply {
            topMargin = context.px(6)
            bottomMargin = context.px(6)
            marginEnd = context.px(8)
        })
    }

    private fun pick(value: Int?) {
        color = value
        onColor(value)
        show()
        onEnd()
    }

    private val shown get() = color ?: builtin?.invoke() ?: Color.WHITE

    private fun dragged(hue: Boolean) {
        // 白、灰、黑没有色相，拖色相时补一点饱和度和明度，不然看不出变化
        if (hue && sliders[1].value == 0) sliders[1].value = 40
        if (hue && sliders[2].value == 0) sliders[2].value = 60
        hsv[0] = sliders[0].value.toFloat()
        hsv[1] = sliders[1].value / 100f
        hsv[2] = sliders[2].value / 100f
        color = Color.HSVToColor(hsv)
        mark()
        onColor(color)
    }

    private fun show() {
        Color.colorToHSV(shown, hsv)
        sliders[0].value = hsv[0].roundToInt().coerceIn(0, 360)
        sliders[1].value = (hsv[1] * 100).roundToInt().coerceIn(0, 100)
        sliders[2].value = (hsv[2] * 100).roundToInt().coerceIn(0, 100)
        mark()
    }

    private fun mark() {
        code.text = color?.let(KeyboardStyle::rgbHex) ?: context.getString(R.string.default_)
        chips.forEach { (value, shape) ->
            val on = value == color
            shape.setStroke(
                context.px(if (on) 2 else 1),
                context.themeColor(if (on) androidx.appcompat.R.attr.colorPrimary else MR.attr.colorOutlineVariant),
            )
        }
    }
}

internal fun fillWidth(top: Int = 0) = LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT).apply { topMargin = top }
