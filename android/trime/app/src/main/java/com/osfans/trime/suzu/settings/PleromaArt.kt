/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PixelFormat
import android.graphics.RadialGradient
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.Drawable
import com.osfans.trime.R

/**
 * 组合推理的图形：两个交叠的圆环（Syzygy 标识）。线条纤细，只用一种颜色。
 * 尺寸由 [size] 给出（像素），作为 TextView 的复合图标或 ImageView 内容都可以。
 */
class SyzygyIconDrawable(
    private val color: Int,
    private val size: Int,
) : Drawable() {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        this.color = this@SyzygyIconDrawable.color
    }

    override fun getIntrinsicWidth() = size

    override fun getIntrinsicHeight() = size

    override fun draw(canvas: Canvas) {
        val b = bounds
        val w = b.width().toFloat()
        paint.strokeWidth = w * 0.075f
        val r = w * 0.29f
        val cy = b.exactCenterY()
        val dx = r * 0.62f
        canvas.drawCircle(b.exactCenterX() - dx, cy, r, paint)
        canvas.drawCircle(b.exactCenterX() + dx, cy, r, paint)
    }

    override fun setAlpha(alpha: Int) {
        paint.alpha = alpha
    }

    override fun setColorFilter(colorFilter: ColorFilter?) {
        paint.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}

/** 过三点的圆：返回圆心和半径。三点共线时返回 null */
private fun circleThrough(x1: Float, y1: Float, x2: Float, y2: Float, x3: Float, y3: Float): FloatArray? {
    val d = 2 * (x1 * (y2 - y3) + x2 * (y3 - y1) + x3 * (y1 - y2))
    if (kotlin.math.abs(d) < 1e-3f) return null
    val s1 = x1 * x1 + y1 * y1
    val s2 = x2 * x2 + y2 * y2
    val s3 = x3 * x3 + y3 * y3
    val cx = (s1 * (y2 - y3) + s2 * (y3 - y1) + s3 * (y1 - y2)) / d
    val cy = (s1 * (x3 - x2) + s2 * (x1 - x3) + s3 * (x2 - x1)) / d
    return floatArrayOf(cx, cy, kotlin.math.hypot(x1 - cx, y1 - cy))
}

private fun withAlpha(c: Int, a: Int) = (c and 0x00FFFFFF) or (a.coerceIn(0, 255) shl 24)

/** 沿圆周的非对称色温渐隐：在 peakDeg 最亮（暖金），向两侧分别在 spreadLeft / spreadRight 度内经淡紫灰渐隐到透明 */
internal fun arcSweep(
    cx: Float,
    cy: Float,
    peakDeg: Float,
    spreadLeft: Float,
    spreadRight: Float,
    peakColor: Int,
    midWarm: Int,
    coolTail: Int,
): Shader {
    val fl = spreadLeft / 360f
    val fr = spreadRight / 360f
    val transparent = coolTail and 0x00FFFFFF
    val g = android.graphics.SweepGradient(
        cx,
        cy,
        intArrayOf(
            transparent,
            transparent,
            coolTail,
            midWarm,
            peakColor,
            midWarm,
            coolTail,
            transparent,
            transparent,
        ),
        floatArrayOf(
            0f,
            (0.5f - fl).coerceAtLeast(0.001f),
            0.5f - fl * 0.58f,
            0.5f - fl * 0.24f,
            0.5f,
            0.5f + fr * 0.24f,
            0.5f + fr * 0.58f,
            (0.5f + fr).coerceAtMost(0.999f),
            1f,
        ),
    )
    g.setLocalMatrix(android.graphics.Matrix().apply { setRotate(peakDeg - 180f, cx, cy) })
    return g
}

/** 线条图标的公共部分：24 格坐标系，描边宽度随尺寸缩放 */
abstract class LineIconDrawable(
    color: Int,
    private val size: Int,
) : Drawable() {
    protected val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeJoin = Paint.Join.ROUND
        strokeCap = Paint.Cap.ROUND
        this.color = color
    }

    override fun getIntrinsicWidth() = size

    override fun getIntrinsicHeight() = size

    override fun draw(canvas: Canvas) {
        val u = bounds.width() / 24f
        canvas.save()
        canvas.translate(bounds.left.toFloat(), bounds.top.toFloat())
        canvas.scale(u, u)
        paint.strokeWidth = 1.5f
        drawGlyph(canvas)
        canvas.restore()
    }

    protected abstract fun drawGlyph(canvas: Canvas)

    override fun setAlpha(alpha: Int) {
        paint.alpha = alpha
    }

    override fun setColorFilter(colorFilter: ColorFilter?) {
        paint.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}

/** 基础模型：线框四面体（底座稳定），背面那条棱淡一些 */
class BaseModelIconDrawable(color: Int, size: Int) : LineIconDrawable(color, size) {
    override fun drawGlyph(canvas: Canvas) {
        val path = Path().apply {
            moveTo(12f, 2.5f); lineTo(3f, 16.5f); lineTo(11f, 21.5f); lineTo(21f, 16.5f); close()
            moveTo(12f, 2.5f); lineTo(11f, 21.5f)
        }
        canvas.drawPath(path, paint)
        val a = paint.alpha
        paint.alpha = a * 2 / 5
        canvas.drawLine(3f, 16.5f, 21f, 16.5f, paint)
        paint.alpha = a
    }
}

/** 协同模型：八芒星，四长四短 */
class PartnerModelIconDrawable(color: Int, size: Int) : LineIconDrawable(color, size) {
    override fun drawGlyph(canvas: Canvas) {
        val path = Path()
        for (k in 0 until 16) {
            val ang = Math.toRadians(22.5 * k - 90).toFloat()
            val r = when {
                k % 4 == 0 -> 10f
                k % 2 == 0 -> 5.8f
                else -> 2.3f
            }
            val x = 12f + r * kotlin.math.cos(ang)
            val y = 12f + r * kotlin.math.sin(ang)
            if (k == 0) path.moveTo(x, y) else path.lineTo(x, y)
        }
        path.close()
        canvas.drawPath(path, paint)
    }
}

/**
 * 组合卡片背景：中性深灰底色上，三条极细圆弧在右上偏右的交汇点构成“朔望日食”光效。
 * 背后两段细弧与暖香槟金日冕光晕被前景主天体暗色剪影自然遮挡，只在天体边缘上方透出柔和晕光；
 * 前景弧线在交汇点呈奶白香槟金高光，向两侧平滑过渡为幽微淡紫灰并完全隐入暗部，不干扰左侧文字阅读。
 * 三个圆均以交汇点为锚点按卡片高度定半径，不同屏幕与宽高比下交汇关系始终严丝合缝。
 */
class PleromaCardDrawable(
    private val start: Int,
    private val end: Int,
    private val stroke: Int,
    private val ring: Int,
    private val gold: Int,
    private val radius: Float,
    private val density: Float,
) : Drawable() {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val surface = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val rim = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
    }
    private val border = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        color = stroke
    }
    private val rect = RectF()
    private val clip = Path()
    private val planetClip = Path()

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.isEmpty) return
        rect.set(b)
        val l = rect.left
        val t = rect.top
        val w = rect.width()
        val h = rect.height()

        // 1. 底色：与其他卡片相同的中性深灰，右上叠一层淡紫提亮
        fill.shader = LinearGradient(
            l,
            t,
            l + w * 0.18f,
            t + h,
            intArrayOf(start, end),
            null,
            Shader.TileMode.CLAMP,
        )
        canvas.drawRoundRect(rect, radius, radius, fill)

        canvas.save()
        clip.reset()
        clip.addRoundRect(rect, radius, radius, Path.Direction.CW)
        canvas.clipPath(clip)

        surface.shader = RadialGradient(
            l + w * 0.84f,
            t + h * 0.16f,
            h * 0.88f,
            intArrayOf(0x3D6A55B8, 0x006A55B8),
            floatArrayOf(0f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(rect, surface)

        // 朔望交汇点（三个圆精确共点于此）
        val fx = l + w * 0.836f
        val fy = t + h * 0.315f

        // 圆 1：前景主天体弧线
        val r1 = h * 0.62f
        val ang1Deg = -76.5f
        val ang1 = Math.toRadians(ang1Deg.toDouble())
        val c1x = fx - r1 * kotlin.math.cos(ang1).toFloat()
        val c1y = fy - r1 * kotlin.math.sin(ang1).toFloat()

        // 圆 2：左上弯向交汇点的背景细弧
        val r2 = h * 0.55f
        val ang2Deg = -22.7f
        val ang2 = Math.toRadians(ang2Deg.toDouble())
        val c2x = fx - r2 * kotlin.math.cos(ang2).toFloat()
        val c2y = fy - r2 * kotlin.math.sin(ang2).toFloat()

        // 圆 3：由交汇点弯向右上边缘的背景细弧
        val r3 = h * 0.38f
        val ang3Deg = -125.4f
        val ang3 = Math.toRadians(ang3Deg.toDouble())
        val c3x = fx - r3 * kotlin.math.cos(ang3).toFloat()
        val c3y = fy - r3 * kotlin.math.sin(ang3).toFloat()

        // 2. 背景日冕光晕（位于前景天体之后）：宽范围暖紫金雾 + 贴近弧线的香槟金日冕
        surface.shader = RadialGradient(
            fx - h * 0.04f,
            fy - h * 0.02f,
            h * 0.42f,
            intArrayOf(0x38C99E86, 0x177E6478, 0x003A3048),
            floatArrayOf(0f, 0.45f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(rect, surface)

        surface.shader = RadialGradient(
            fx - h * 0.025f,
            fy - h * 0.015f,
            h * 0.19f,
            intArrayOf(0x70F5CFA8, 0x33C9987A, 0x007A5E6A),
            floatArrayOf(0f, 0.44f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(rect, surface)

        // 3. 背景两条极细弧线：靠近交点处染淡暖金，远离交点渐隐为幽微淡紫灰
        rim.strokeWidth = density * 0.65f
        rim.shader = arcSweep(
            cx = c2x,
            cy = c2y,
            peakDeg = ang2Deg,
            spreadLeft = 62f,
            spreadRight = 10f,
            peakColor = 0x9EF0CCAA.toInt(),
            midWarm = 0x52C8AEAA,
            coolTail = 0x22867E9E,
        )
        canvas.drawCircle(c2x, c2y, r2, rim)

        rim.shader = arcSweep(
            cx = c3x,
            cy = c3y,
            peakDeg = ang3Deg,
            spreadLeft = 10f,
            spreadRight = 50f,
            peakColor = 0x94F0CCAA.toInt(),
            midWarm = 0x4AC8AEAA,
            coolTail = 0x1E867E9E,
        )
        canvas.drawCircle(c3x, c3y, r3, rim)

        // 4. 前景主天体暗色剪影：自然遮挡下半日冕与背景弧线延伸段，左侧平滑融回底色
        canvas.save()
        planetClip.reset()
        planetClip.addCircle(c1x, c1y, r1, Path.Direction.CW)
        canvas.clipPath(planetClip)

        surface.shader = RadialGradient(
            fx - h * 0.06f,
            fy + h * 0.14f,
            h * 0.62f,
            intArrayOf(0xF02B2A33.toInt(), 0xCC2C2B34.toInt(), 0x592E2C37, 0x0032303C),
            floatArrayOf(0f, 0.40f, 0.75f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(rect, surface)

        // 极微弱的镜头溢光：仅在最亮弧段正下方透出一点暖意
        surface.shader = RadialGradient(
            fx - h * 0.01f,
            fy + h * 0.008f,
            h * 0.095f,
            intArrayOf(0x4DDFA884, 0x1A8A646B, 0x0024203D),
            floatArrayOf(0f, 0.45f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(rect, surface)
        canvas.restore()

        // 5. 前景主弧线边缘高光：窄范围柔和金晕 + 锐利纤细边缘线
        rim.strokeWidth = density * 2.8f
        rim.shader = arcSweep(
            cx = c1x,
            cy = c1y,
            peakDeg = ang1Deg,
            spreadLeft = 26f,
            spreadRight = 18f,
            peakColor = 0x4DF0BA8E,
            midWarm = 0x18F0BA8E,
            coolTail = 0x00F0BA8E,
        )
        canvas.drawCircle(c1x, c1y, r1, rim)

        rim.strokeWidth = density * 0.85f
        rim.shader = arcSweep(
            cx = c1x,
            cy = c1y,
            peakDeg = ang1Deg,
            spreadLeft = 68f,
            spreadRight = 30f,
            peakColor = 0xF2FFE4C4.toInt(),
            midWarm = 0x80CFAEA8.toInt(),
            coolTail = 0x26847DA0,
        )
        canvas.drawCircle(c1x, c1y, r1, rim)

        // 6. 交汇点沿弧线切线方向拉长的微芒（克制的日食钻石环）
        canvas.save()
        canvas.translate(fx, fy)
        canvas.rotate(ang1Deg + 90f)
        canvas.scale(1.8f, 0.7f)
        surface.shader = RadialGradient(
            0f,
            0f,
            h * 0.022f,
            intArrayOf(0xC7FFF3E2.toInt(), 0x52F5C79B, 0x00E8AE82),
            floatArrayOf(0f, 0.45f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawCircle(0f, 0f, h * 0.022f, surface)
        canvas.restore()

        canvas.restore()

        // 7. 卡片纤细描边
        border.strokeWidth = density
        val inset = density / 2f
        rect.inset(inset, inset)
        canvas.drawRoundRect(rect, radius - inset, radius - inset, border)
    }

    override fun setAlpha(alpha: Int) {
        fill.alpha = alpha
    }

    override fun setColorFilter(colorFilter: ColorFilter?) {
        fill.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}

/** 切换控件的外层轨道：微亮的哑光底和细边，与桌面端一致 */
class ToggleTrackDrawable(
    private val density: Float,
    private val radius: Float,
) : Drawable() {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0x14FFFFFF }
    private val stroke = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        color = 0x1FFFFFFF
    }
    private val rect = RectF()

    override fun draw(canvas: Canvas) {
        rect.set(bounds)
        canvas.drawRoundRect(rect, radius, radius, fill)
        stroke.strokeWidth = density
        rect.inset(density / 2f, density / 2f)
        canvas.drawRoundRect(rect, radius - density / 2f, radius - density / 2f, stroke)
    }

    override fun setAlpha(alpha: Int) = Unit

    override fun setColorFilter(colorFilter: ColorFilter?) {
        fill.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}

/** 选中的胶囊：渐变底、浅色细边和一圈柔光，与桌面端一致。交织自上而下是紫色，汇流从左到右由紫到金 */
class FusedToggleDrawable(
    private val density: Float,
    private val henosis: Boolean = false,
) : Drawable() {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val glow = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val rim = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        color = 0x61FFFFFF
    }
    private val rect = RectF()

    override fun onBoundsChange(bounds: Rect) {
        fill.shader = LinearGradient(
            bounds.left.toFloat(),
            bounds.top.toFloat(),
            if (henosis) bounds.right.toFloat() else bounds.left.toFloat(),
            if (henosis) bounds.top.toFloat() else bounds.bottom.toFloat(),
            0xFF9B7BF7.toInt(),
            if (henosis) 0xFFE6B96A.toInt() else 0xFF613BC7.toInt(),
            Shader.TileMode.CLAMP,
        )
    }

    override fun draw(canvas: Canvas) {
        rect.set(bounds)
        val r = rect.height() / 2f
        for (i in GLOW.indices step 2) {
            glow.color = withAlpha(if (henosis) 0xC49AB0 else 0x9B7BF7, GLOW[i + 1])
            glow.strokeWidth = density * GLOW[i]
            canvas.drawRoundRect(rect, r, r, glow)
        }
        canvas.drawRoundRect(rect, r, r, fill)
        rim.strokeWidth = density * 0.8f
        val inset = rim.strokeWidth / 2f
        rect.inset(inset, inset)
        canvas.drawRoundRect(rect, r - inset, r - inset, rim)
    }

    override fun setAlpha(alpha: Int) {
        fill.alpha = alpha
    }

    override fun setColorFilter(colorFilter: ColorFilter?) {
        fill.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.TRANSLUCENT

    private companion object {
        /** 由宽到窄的描边宽度（dp）与不透明度，叠出柔光 */
        val GLOW = intArrayOf(10, 14, 7, 22, 4, 34)
    }
}
