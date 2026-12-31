/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.Drawable
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.sin

/** 推理模式三档，顺序与切换条一致 */
enum class InferenceTier {
    /** 原初（Arche）：一个模型 */
    SINGLE,

    /** 交织（Syzygy）：两个模型 */
    SYZYGY,

    /** 汇流（Henosis）：两个模型加 Ennoia 精排 */
    HENOSIS,
    ;

    /** 卡片标识用的强调色 */
    val accent get() = if (this == HENOSIS) GOLD else VIOLET

    fun icon(color: Int, size: Int): Drawable = when (this) {
        SINGLE -> StarIconDrawable(color, size)
        SYZYGY -> SyzygyIconDrawable(color, size)
        HENOSIS -> RingsIconDrawable(color, size)
    }

    companion object {
        const val GOLD = 0xFFF5CF87.toInt()
        const val VIOLET = 0xFFC8B2FF.toInt()
    }
}

/** 原初：四角星 */
class StarIconDrawable(color: Int, size: Int) : LineIconDrawable(color, size) {
    override fun drawGlyph(canvas: Canvas) {
        val path = Path().apply {
            moveTo(12f, 3f)
            quadTo(13f, 11f, 21f, 12f)
            quadTo(13f, 13f, 12f, 21f)
            quadTo(11f, 13f, 3f, 12f)
            quadTo(11f, 11f, 12f, 3f)
            close()
        }
        paint.style = Paint.Style.FILL_AND_STROKE
        paint.strokeWidth = 0.8f
        canvas.drawPath(path, paint)
    }
}

/** 汇流与精排模型：同心双环 */
class RingsIconDrawable(color: Int, size: Int) : LineIconDrawable(color, size) {
    override fun drawGlyph(canvas: Canvas) {
        canvas.drawCircle(12f, 12f, 9f, paint)
        canvas.drawCircle(12f, 12f, 4.6f, paint)
    }
}

/** 权重条：交织是两段颜色，中间留缝；汇流是由紫到金的整条渐变 */
class WeightBarDrawable(
    private val weightA: Int,
    private val henosis: Boolean,
    private val density: Float,
) : Drawable() {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val rect = RectF()
    private val clip = Path()

    override fun draw(canvas: Canvas) {
        rect.set(bounds)
        if (rect.isEmpty) return
        val r = rect.height() / 2f
        if (henosis) {
            paint.shader = LinearGradient(
                rect.left, 0f, rect.right, 0f,
                intArrayOf(0xFF8B6CFF.toInt(), 0xFFC89EFF.toInt(), 0xFFF5CF87.toInt(), 0xFFD8B5C0.toInt()),
                floatArrayOf(0f, 0.38f, 0.80f, 1f),
                Shader.TileMode.CLAMP,
            )
            canvas.drawRoundRect(rect, r, r, paint)
            return
        }
        canvas.save()
        clip.reset()
        clip.addRoundRect(rect, r, r, Path.Direction.CW)
        canvas.clipPath(clip)
        val x = rect.left + rect.width() * weightA.coerceIn(0, 100) / 100f
        val gap = if (weightA in 1..99) density else 0f
        paint.shader = null
        paint.color = 0xFF9B7BF7.toInt()
        canvas.drawRect(rect.left, rect.top, x - gap, rect.bottom, paint)
        paint.color = 0xFF70B8F2.toInt()
        canvas.drawRect(x + gap, rect.top, rect.right, rect.bottom, paint)
        canvas.restore()
    }

    override fun setAlpha(alpha: Int) = Unit

    override fun setColorFilter(colorFilter: ColorFilter?) = Unit

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}

/**
 * 原初与汇流的卡片背景，与桌面端同一套画法：原初是一道地平弧和一颗孤星，汇流是三道弧线汇入右上的日食金环。
 * 尺寸按卡片高与宽中较小的一边算，卡片变高时图形仍留在右上，不压到下面的文字。
 */
class InferenceSceneDrawable(
    private val tier: InferenceTier,
    private val radius: Float,
    private val density: Float,
) : Drawable() {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
    }
    private val rect = RectF()
    private val clip = Path()

    override fun draw(canvas: Canvas) {
        rect.set(bounds)
        if (rect.isEmpty) return
        val henosis = tier == InferenceTier.HENOSIS
        fill.shader = LinearGradient(
            rect.left, rect.top, rect.right, rect.bottom,
            if (henosis) intArrayOf(0xFF2C2440.toInt(), 0xFF1F1D2A.toInt(), 0xFF2B2520.toInt())
            else intArrayOf(0xFF2B2640.toInt(), 0xFF24222E.toInt(), 0xFF201F28.toInt()),
            floatArrayOf(0f, 0.55f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.save()
        clip.reset()
        clip.addRoundRect(rect, radius, radius, Path.Direction.CW)
        canvas.clipPath(clip)
        canvas.drawRect(rect, fill)
        val unit = min(rect.height(), rect.width() * 0.62f)
        val x = rect.left + rect.width() * 0.82f
        if (henosis) drawHenosis(canvas, x, rect.top + unit * 0.35f, unit) else drawArche(canvas, x, rect.top + unit * 0.38f, unit)
        canvas.restore()
        line.shader = null
        line.color = if (henosis) 0x38F5CF87 else 0x33C8B2FF
        line.strokeWidth = density
        val inset = density / 2f
        rect.inset(inset, inset)
        canvas.drawRoundRect(rect, radius - inset, radius - inset, line)
    }

    private fun drawArche(canvas: Canvas, x: Float, y: Float, u: Float) {
        glow(canvas, x, y, u * 0.62f, intArrayOf(0x52C89EFF, 0x1C8B6CFF, 0x008B6CFF), floatArrayOf(0f, 0.48f, 1f))
        arc(canvas, x, y, u * 0.96f, -80f, 32f, 24f, 3.4f, 0x38C89EFF, 0x12C89EFF, 0x00C89EFF)
        arc(canvas, x, y, u * 0.96f, -80f, 72f, 36f, 1.15f, 0xDBEDE6FF.toInt(), 0x47FFFFFF, 0x14FFFFFF)
        glow(canvas, x, y, u * 0.030f, intArrayOf(0xF2FFFFFF.toInt(), 0x61C89EFF, 0x00C89EFF), floatArrayOf(0f, 0.55f, 1f))
    }

    private fun drawHenosis(canvas: Canvas, x: Float, y: Float, u: Float) {
        val ring = u * 0.145f
        glow(canvas, x, y, u * 0.62f, intArrayOf(0x5CF5CF87, 0x2ED99E70, 0x248B6CFF, 0x008B6CFF), floatArrayOf(0f, 0.26f, 0.56f, 1f))
        // 外圈淡环，再是冰蓝、星紫两道细弧，最后是鎏金主弧
        sweep(canvas, x, y, ring * 2.3f, -50f, 135f, 110f, 0.9f, 0x3DF5CF87, 0x1FC89EFF, 0x00C89EFF)
        arc(canvas, x, y, u * 0.72f, -18f, 66f, 14f, 1.1f, 0xADF5E0BD.toInt(), 0x5C70B8F2, 0x1470B8F2)
        arc(canvas, x, y, u * 0.56f, -132f, 14f, 58f, 1.1f, 0xADF5E0BD.toInt(), 0x5CC89EFF, 0x148B6CFF)
        arc(canvas, x, y, u * 0.88f, -74f, 32f, 22f, 4f, 0x4DF5CF87, 0x18F5CF87, 0x00F5CF87)
        arc(canvas, x, y, u * 0.88f, -74f, 68f, 36f, 1.3f, 0xF2FFF0D1.toInt(), 0x6BF5CF87, 0x1FC89EFF)
        // 日食：暗核、环外辉光、金环和切点微芒
        fill.shader = RadialGradient(
            x, y, ring,
            intArrayOf(0xF01A1726.toInt(), 0xD6241F33.toInt(), 0x5CF5CF87),
            floatArrayOf(0f, 0.74f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawCircle(x, y, ring, fill)
        line.shader = null
        line.color = 0x3DF5CF87
        line.strokeWidth = density * 4.5f
        canvas.drawCircle(x, y, ring, line)
        sweep(canvas, x, y, ring, GLINT, 175f, 175f, 1.4f, 0xFAFFF7E6.toInt(), 0x8CF5CF87.toInt(), 0x38C89EFF)
        val rad = Math.toRadians(GLINT.toDouble())
        canvas.save()
        canvas.translate(x + ring * cos(rad).toFloat(), y + ring * sin(rad).toFloat())
        canvas.rotate(GLINT + 90f)
        canvas.scale(2f, 0.68f)
        glow(canvas, 0f, 0f, u * 0.036f, intArrayOf(0xF0FFFFFF.toInt(), 0x73F5CF87, 0x00F5CF87), floatArrayOf(0f, 0.42f, 1f))
        canvas.restore()
    }

    private fun glow(canvas: Canvas, x: Float, y: Float, r: Float, colors: IntArray, stops: FloatArray) {
        fill.shader = RadialGradient(x, y, r, colors, stops, Shader.TileMode.CLAMP)
        canvas.drawCircle(x, y, r, fill)
    }

    /** 经过 (x, y) 的大圆弧：在该点最亮，圆心由 [deg] 方向的半径反推 */
    private fun arc(
        canvas: Canvas, x: Float, y: Float, r: Float, deg: Float, left: Float, right: Float, width: Float, peak: Int, mid: Int, tail: Int,
    ) {
        val rad = Math.toRadians(deg.toDouble())
        sweep(canvas, x - r * cos(rad).toFloat(), y - r * sin(rad).toFloat(), r, deg, left, right, width, peak, mid, tail)
    }

    private fun sweep(
        canvas: Canvas, cx: Float, cy: Float, r: Float, deg: Float, left: Float, right: Float, width: Float, peak: Int, mid: Int, tail: Int,
    ) {
        line.strokeWidth = density * width
        line.color = 0xFFFFFFFF.toInt()
        line.shader = arcSweep(cx, cy, deg, left, right, peak, mid, tail)
        canvas.drawCircle(cx, cy, r, line)
    }

    override fun setAlpha(alpha: Int) = Unit

    override fun setColorFilter(colorFilter: ColorFilter?) = Unit

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT

    private companion object {
        /** 日食环上最亮的切点 */
        const val GLINT = -42f
    }
}
