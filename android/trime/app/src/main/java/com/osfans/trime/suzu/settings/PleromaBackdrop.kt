/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.RadialGradient
import android.graphics.Rect
import android.graphics.Shader
import android.graphics.drawable.Drawable
import android.os.SystemClock
import android.provider.Settings
import kotlin.math.PI
import kotlin.math.cos
import kotlin.random.Random

/**
 * 设置界面的页面背景（星图），铺在窗口上，不随列表滚动。与桌面端相同：
 * 中性深灰底，右上紫、左下靛蓝两团微光，18dp 间距的淡紫点阵，两条细弧，以及零星呼吸的星点。
 * 尺寸按宽高的平均值算，手机竖屏时弧线的比例才与桌面的横向窗口接近。
 * [twinkle] 为 false 时不画呼吸的星点，画成图片时用。
 */
class PleromaPageDrawable(ctx: Context, twinkle: Boolean = true) : Drawable() {
    private val density = ctx.resources.displayMetrics.density
    private val animated = twinkle && Settings.Global.getFloat(ctx.contentResolver, Settings.Global.ANIMATOR_DURATION_SCALE, 1f) > 0f
    private val top = Paint().apply { isDither = true }
    private val bottom = Paint().apply { isDither = true }
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = density
    }
    private val dots = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        strokeCap = Paint.Cap.ROUND
        strokeWidth = density * DOT
        color = 0x1CBAA1FF
    }
    private val star = Paint(dots)
    private var grid = FloatArray(0)
    private var stars = emptyList<Star>()
    private var span = 0f

    /** 每 5×5 格一颗，在亮度降到零时换位置 */
    private class Star(val x: Float, val y: Float, val phase: Long, val order: List<Int>)

    private val tick = Runnable { invalidateSelf() }

    override fun onBoundsChange(bounds: Rect) {
        val w = bounds.width().toFloat()
        val h = bounds.height().toFloat()
        if (w <= 0f || h <= 0f) return
        span = (w + h) / 2f
        top.shader = glow(bounds.left + w * 0.84f, bounds.top + h * 0.14f, span * 0.62f, 0x249C7AF7)
        bottom.shader = glow(bounds.left + w * 0.14f, bounds.top + h * 0.88f, span * 0.56f, 0x1C6366F2)
        val step = density * STEP
        val columns = (w / step).toInt() + 1
        val rows = (h / step).toInt() + 1
        grid = FloatArray(columns * rows * 2)
        var i = 0
        for (r in 0 until rows) {
            for (c in 0 until columns) {
                grid[i++] = bounds.left + step * (c + 0.5f)
                grid[i++] = bounds.top + step * (r + 0.5f)
            }
        }
        stars = if (!animated) {
            emptyList()
        } else {
            (0 until rows step CELL).flatMap { r ->
                (0 until columns step CELL).map { c ->
                    Star(
                        bounds.left + step * (c + 0.5f),
                        bounds.top + step * (r + 0.5f),
                        Random.nextLong(PERIOD),
                        (0 until CELL * CELL).shuffled(),
                    )
                }
            }
        }
    }

    private fun glow(x: Float, y: Float, radius: Float, color: Int) =
        RadialGradient(x, y, radius, color, color and 0x00FFFFFF, Shader.TileMode.CLAMP)

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.isEmpty) return
        canvas.drawColor(BASE)
        canvas.drawRect(b, top)
        canvas.drawRect(b, bottom)
        canvas.drawPoints(grid, dots)
        line.color = 0x2EBAA1FF
        canvas.drawCircle(b.left + b.width() * 0.86f, b.top + b.height() * 0.14f, span * 0.50f, line)
        line.color = 0x21BAA1FF
        canvas.drawCircle(b.left + b.width() * 0.05f, b.top + b.height() * 0.95f, span * 0.58f, line)
        if (stars.isEmpty()) return
        val now = SystemClock.uptimeMillis()
        val step = density * STEP
        for (s in stars) {
            val t = now + s.phase
            val at = s.order[(t / PERIOD % s.order.size).toInt()]
            val light = (1 - cos(2 * PI * (t % PERIOD) / PERIOD)) / 2
            star.color = ((light * 0x47).toInt() shl 24) or 0xCFBAFF
            canvas.drawPoint(s.x + at % CELL * step, s.y + at / CELL * step, star)
        }
        // 星点变化很慢，每秒十来帧足够。页面不可见时不再安排下一帧
        unscheduleSelf(tick)
        if (isVisible) scheduleSelf(tick, now + FRAME)
    }

    override fun setVisible(visible: Boolean, restart: Boolean): Boolean {
        val changed = super.setVisible(visible, restart)
        if (!visible) unscheduleSelf(tick) else if (changed) invalidateSelf()
        return changed
    }

    override fun setAlpha(alpha: Int) = Unit

    override fun setColorFilter(colorFilter: ColorFilter?) = Unit

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.OPAQUE

    private companion object {
        const val BASE = 0xFF1F1F22.toInt()
        const val STEP = 18f
        const val DOT = 1.8f
        const val CELL = 5
        const val PERIOD = 3200L
        const val FRAME = 80L
    }
}
