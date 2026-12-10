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
 * 组合卡片背景：深紫灰底色上，三条极细圆弧在右上偏右的交汇点构成“朔望日食”光效。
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
    private val matrix = android.graphics.Matrix()

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.isEmpty) return
        rect.set(b)
        val l = rect.left
        val t = rect.top
        val w = rect.width()
        val h = rect.height()

        // 1. 底色：与深靛紫背景和谐统一的深靛暮紫渐变，右上叠一层淡紫提亮
        fill.shader = LinearGradient(
            l,
            t,
            l + w * 0.18f,
            t + h,
            intArrayOf(0xFF1F1C36.toInt(), 0xFF262242.toInt(), 0xFF352E56.toInt()),
            floatArrayOf(0f, 0.52f, 1f),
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
            intArrayOf(0x66403763, 0x00403763),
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
            intArrayOf(0xF0201C36.toInt(), 0xCC24203D.toInt(), 0x592C2748, 0x00342E54),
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

    /** 沿圆周的非对称色温渐隐：在 peakDeg 最亮（暖金），向两侧分别在 spreadLeft / spreadRight 度内经淡紫灰渐隐到透明 */
    private fun arcSweep(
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
        matrix.setRotate(peakDeg - 180f, cx, cy)
        g.setLocalMatrix(matrix)
        return g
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

/**
 * Pleroma 主题的页面背景，铺在窗口上，不随列表滚动：
 * 深靛紫色底，叠加柔和的靛紫层次雾光与若隐若现的大尺度几何圆弧纹理；
 * 底部以一抹极克制的双弧暖香槟金微光与顶部 Syzygy 卡片遥相呼应，让整个页面的层次自然来自背景。
 */
class PleromaPageDrawable(ctx: Context) : Drawable() {
    private val density = ctx.resources.displayMetrics.density
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val haze = Paint(Paint.ANTI_ALIAS_FLAG).apply { isDither = true }
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
    }
    private val shadowClip = Path()
    private val matrix = android.graphics.Matrix()

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.isEmpty) return
        val w = b.width().toFloat()
        val h = b.height().toFloat()
        val l = b.left.toFloat()
        val t = b.top.toFloat()

        // 1. 深靛紫底色渐变
        fill.shader = LinearGradient(
            l,
            t,
            l,
            t + h,
            intArrayOf(0xFF111022.toInt(), 0xFF16152F.toInt(), 0xFF191734.toInt(), 0xFF15142C.toInt()),
            floatArrayOf(0f, 0.35f, 0.72f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, fill)

        // 2. 柔和的靛紫空间雾光：让前景微透明哑光卡片自然浮出层次
        haze.shader = RadialGradient(
            l + w * 0.88f,
            t + h * 0.14f,
            w * 0.95f,
            intArrayOf(0x6B2F2A56, 0x002F2A56),
            floatArrayOf(0f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, haze)

        haze.shader = RadialGradient(
            l + w * 0.08f,
            t + h * 0.48f,
            w * 0.85f,
            intArrayOf(0x75282452, 0x00282452),
            floatArrayOf(0f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, haze)

        haze.shader = RadialGradient(
            l + w * 0.12f,
            t + h * 0.84f,
            w * 0.95f,
            intArrayOf(0x85373162.toInt(), 0x2E252147, 0x00191734),
            floatArrayOf(0f, 0.50f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, haze)

        haze.shader = RadialGradient(
            l + w * 0.52f,
            t + h * 0.72f,
            w * 0.65f,
            intArrayOf(0x383B3468, 0x003B3468),
            floatArrayOf(0f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, haze)

        // 3. 若隐若现的大尺度几何圆弧纹理（穿过半透明卡片背后，提供通透纵深）
        line.shader = null
        line.strokeWidth = density * 0.75f
        line.color = 0x1CB8AEEC
        canvas.drawCircle(l + w * 0.62f, t + h * 0.32f, w * 0.58f, line)

        line.color = 0x179E95D8
        canvas.drawCircle(l + w * 1.15f, t + h * 0.56f, w * 1.18f, line)

        line.color = 0x14A69CE0
        canvas.drawCircle(l - w * 0.42f, t + h * 0.76f, w * 1.05f, line)

        // 4. 底部双弧日食微光呼应（极克制，避免抢前景控件的戏）
        val bfx = l + w * 0.46f
        val bfy = t + h * 0.93f
        val br1 = w * 1.42f
        val bang1Deg = -110f
        val bang1 = Math.toRadians(bang1Deg.toDouble())
        val bc1x = bfx - br1 * kotlin.math.cos(bang1).toFloat()
        val bc1y = bfy - br1 * kotlin.math.sin(bang1).toFloat()

        val br2 = w * 0.74f
        val bang2Deg = -76f
        val bang2 = Math.toRadians(bang2Deg.toDouble())
        val bc2x = bfx - br2 * kotlin.math.cos(bang2).toFloat()
        val bc2y = bfy - br2 * kotlin.math.sin(bang2).toFloat()

        // 底部交点背后的微弱暖晕
        haze.shader = RadialGradient(
            bfx,
            bfy - density * 4f,
            w * 0.34f,
            intArrayOf(0x38D4A282, 0x147B5E78, 0x00181632),
            floatArrayOf(0f, 0.45f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, haze)

        // 底部背景淡弧
        line.strokeWidth = density * 0.7f
        line.shader = pageArcSweep(bc2x, bc2y, bang2Deg, 52f, 30f, 0x38A89EDB, 0x1CA89EDB, 0x00A89EDB)
        canvas.drawCircle(bc2x, bc2y, br2, line)

        // 底部主弧暗部剪影遮挡下半光晕
        canvas.save()
        shadowClip.reset()
        shadowClip.addCircle(bc1x, bc1y, br1, Path.Direction.CW)
        canvas.clipPath(shadowClip)
        haze.shader = RadialGradient(
            bfx,
            bfy + density * 24f,
            w * 0.65f,
            intArrayOf(0xD9141228.toInt(), 0x7316142C, 0x0016142C),
            floatArrayOf(0f, 0.5f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(b, haze)
        canvas.restore()

        // 底部主弧暖香槟金细边高光
        line.strokeWidth = density * 2.6f
        line.shader = pageArcSweep(bc1x, bc1y, bang1Deg, 26f, 24f, 0x3DE8B48A, 0x14E8B48A, 0x00E8B48A)
        canvas.drawCircle(bc1x, bc1y, br1, line)

        line.strokeWidth = density * 0.85f
        line.shader = pageArcSweep(bc1x, bc1y, bang1Deg, 36f, 36f, 0xE0FFE6CA.toInt(), 0x70C6A8B8, 0x1A8E86B8)
        canvas.drawCircle(bc1x, bc1y, br1, line)
    }

    private fun pageArcSweep(
        cx: Float,
        cy: Float,
        peakDeg: Float,
        spreadLeft: Float,
        spreadRight: Float,
        peakColor: Int,
        midColor: Int,
        tailColor: Int,
    ): Shader {
        val fl = spreadLeft / 360f
        val fr = spreadRight / 360f
        val transparent = tailColor and 0x00FFFFFF
        val g = android.graphics.SweepGradient(
            cx,
            cy,
            intArrayOf(
                transparent,
                transparent,
                tailColor,
                midColor,
                peakColor,
                midColor,
                tailColor,
                transparent,
                transparent,
            ),
            floatArrayOf(
                0f,
                (0.5f - fl).coerceAtLeast(0.001f),
                0.5f - fl * 0.55f,
                0.5f - fl * 0.22f,
                0.5f,
                0.5f + fr * 0.22f,
                0.5f + fr * 0.55f,
                (0.5f + fr).coerceAtMost(0.999f),
                1f,
            ),
        )
        matrix.setRotate(peakDeg - 180f, cx, cy)
        g.setLocalMatrix(matrix)
        return g
    }

    override fun setAlpha(alpha: Int) {
        fill.alpha = alpha
    }

    override fun setColorFilter(colorFilter: ColorFilter?) {
        fill.colorFilter = colorFilter
    }

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.OPAQUE
}

/**
 * Pleroma 主题下推理方式切换按钮的外层胶囊轨道：深靛紫微透明哑光材质 + 克制淡紫细边。
 */
class InferenceToggleTrackDrawable(
    private val density: Float,
) : Drawable() {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = 0xB81E1D36.toInt()
    }
    private val stroke = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        color = 0x2EA69CD8
    }
    private val rect = RectF()

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.isEmpty) return
        rect.set(b)
        val r = rect.height() / 2f
        canvas.drawRoundRect(rect, r, r, fill)
        stroke.strokeWidth = density
        val inset = density / 2f
        rect.inset(inset, inset)
        canvas.drawRoundRect(rect, r - inset, r - inset, stroke)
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

/**
 * Pleroma 主题下推理方式切换按钮的选中段胶囊：轻盈柔散的紫色光晕 + 微透明暮紫渐变 + 柔和淡紫边线。
 */
class InferenceToggleSelectedDrawable(
    private val density: Float,
) : Drawable() {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        isDither = true
    }
    private val glow = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
    }
    private val rim = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
    }
    private val rect = RectF()

    override fun draw(canvas: Canvas) {
        val b = bounds
        if (b.isEmpty) return
        rect.set(b)
        val r = rect.height() / 2f

        // 1. 轻盈柔散的紫色外光晕（多级低透明度过渡，边缘无硬阶梯）
        val glowLayers = arrayOf(
            floatArrayOf(10f, 0x08.toFloat()),
            floatArrayOf(7f, 0x0F.toFloat()),
            floatArrayOf(4.5f, 0x17.toFloat()),
            floatArrayOf(2.4f, 0x20.toFloat()),
        )
        for (layer in glowLayers) {
            glow.color = withAlpha(0xA892F2, layer[1].toInt())
            glow.strokeWidth = density * layer[0]
            canvas.drawRoundRect(rect, r, r, glow)
        }

        // 2. 微透明暮紫柔和渐变填充（通透不死板）
        fill.shader = LinearGradient(
            rect.left,
            rect.top,
            rect.left,
            rect.bottom,
            intArrayOf(0xB85F5094.toInt(), 0xA842376E.toInt(), 0xB44E4382.toInt()),
            floatArrayOf(0f, 0.50f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRoundRect(rect, r, r, fill)

        // 3. 柔和渐变的淡紫细描边（上微亮、下更淡，不生硬）
        rim.strokeWidth = density
        val inset = rim.strokeWidth / 2f
        rect.inset(inset, inset)
        rim.shader = LinearGradient(
            rect.left,
            rect.top,
            rect.left,
            rect.bottom,
            intArrayOf(0x88E2D8FF.toInt(), 0x4CB8ABE8, 0x68D2C6FA),
            floatArrayOf(0f, 0.5f, 1f),
            Shader.TileMode.CLAMP,
        )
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
}
