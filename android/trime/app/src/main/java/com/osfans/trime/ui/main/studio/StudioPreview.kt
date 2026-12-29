// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.RectF
import android.view.GestureDetector
import android.view.MotionEvent
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.theme.ImageCrop
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.ui.main.settings.KeyboardPreviewView
import kotlin.math.min
import kotlin.math.roundToInt

/** 编辑器左侧的画布：渲染正在编辑的主题，点候选栏、字母键、功能键或空处选中对应的部位，用图片时可拖动背景 */
@SuppressLint("ViewConstructor")
class StudioPreview(
    context: Context,
    initial: StudioDraft,
    private val onSelect: (StudioPart) -> Unit,
    private val onCrop: (ImageCrop) -> Unit,
    private val onCropEnd: () -> Unit,
) : KeyboardPreviewView(context) {
    var draft: StudioDraft = initial
        set(value) {
            field = value
            shown = value.look(ratio)
            invalidate()
        }

    /** 按住“对比”时画的样子，null 画正在编辑的 */
    var compared: StudioDraft? = null
        set(value) {
            field = value
            shown = (value ?: draft).look(ratio)
            invalidate()
        }

    // 父类构造时还没有草稿，画之前总会先赋值
    private var shown: KeyboardStyle = initial.look(ratio)
    private val source = Rect()

    override val look get() = shown
    override val screenWidth get() = resources.displayMetrics.run { min(widthPixels, heightPixels) }
    override val barDp get() = BAR_DP
    override val footDp get() = FOOT_DP
    override val insetDp get() = 0f
    /** 没单独选颜色时，内置外观在当前深浅下的颜色 */
    fun builtinColor(name: String, style: KeyboardStyle = KeyboardStyle()): Int =
        isDark(shown).let { dark -> KeyboardStyle.parse((style.scheme(dark) + style.capText(dark)).getValue(name)) } ?: Color.WHITE

    private val movable get() = compared == null && draft.picture != null && draft.style.background == BackgroundMode.IMAGE

    private val toucher = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true

        override fun onSingleTapUp(e: MotionEvent): Boolean {
            val hit = when {
                barRect.contains(e.x, e.y) -> StudioPart.CANDIDATE
                funcCaps.any { it.contains(e.x, e.y) } -> StudioPart.FUNCTIONAL_KEYS
                letterCaps.any { it.contains(e.x, e.y) } -> StudioPart.LETTER_KEYS
                else -> StudioPart.BACKGROUND
            }
            onSelect(hit)
            return true
        }

        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, distanceX: Float, distanceY: Float): Boolean {
            val image = draft.picture?.bitmap?.takeIf { movable } ?: return false
            onCrop(draft.crop.moved(-distanceX / width, -distanceY / width, image.width, image.height, ratio))
            return true
        }
    }).apply { setIsLongpressEnabled(false) }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        // 在给定的空间里尽量放大，保持比例
        val w = min(MeasureSpec.getSize(widthMeasureSpec).toFloat(), MeasureSpec.getSize(heightMeasureSpec) / ratio)
        setMeasuredDimension(w.roundToInt(), (w * ratio).roundToInt())
    }

    /** 投影和亮边画在卡片外沿，深色主题放在深色页面上也分得开 */
    private val shadow = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.BLACK
        setShadowLayer(dp(16f), 0f, dp(5f), 0xCC000000.toInt())
    }
    private val edge = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = dp(1f)
        color = 0x12FFFFFF
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        canvas.drawRoundRect(1f, 1f, w - 1f, h - 1f, cardRadius, cardRadius, shadow)
        super.onDraw(canvas)
        val half = edge.strokeWidth / 2
        canvas.drawRoundRect(half, half, w - half, h - half, cardRadius - half, cardRadius - half, edge)
    }

    override fun drawImage(canvas: Canvas, look: KeyboardStyle, target: RectF) {
        val from = compared ?: draft
        val picture = from.picture ?: return
        if (look.blur > 0) {
            canvas.drawBitmap(picture.blurred(from.crop, ratio, look.blur), null, target, imagePaint)
            return
        }
        val f = from.crop.frame(picture.bitmap.width, picture.bitmap.height, ratio)
        source.set(f.left.roundToInt(), f.top.roundToInt(), (f.left + f.width).roundToInt(), (f.top + f.height).roundToInt())
        canvas.drawBitmap(picture.bitmap, source, target, imagePaint)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        toucher.onTouchEvent(event)
        if (event.actionMasked == MotionEvent.ACTION_UP || event.actionMasked == MotionEvent.ACTION_CANCEL) onCropEnd()
        return true
    }
}

/** 编辑器里候选栏和键盘下方留白的高度，背景图按连它们在内的整块取景 */
internal const val BAR_DP = 40f
internal const val FOOT_DP = 24f

/** 预设的缩略图，不响应触摸。[picture] 是预设自己的背景图，取景已经裁好 */
@SuppressLint("ViewConstructor")
class PresetThumb(context: Context, private val shown: KeyboardStyle, picture: Bitmap? = null) : KeyboardPreviewView(context) {
    private val picture = if (picture != null && shown.blur > 0) KeyboardImage.blur(picture, shown.blur) else picture

    override val look get() = shown
    override val screenWidth get() = resources.displayMetrics.run { min(widthPixels, heightPixels) }
    override val insetDp get() = 2f

    override fun drawImage(canvas: Canvas, look: KeyboardStyle, target: RectF) {
        picture?.let { drawFilled(canvas, it, target) }
    }
}
