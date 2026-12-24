// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.candidates

import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.text.SpannableString
import android.text.Spanned
import android.text.style.ReplacementSpan
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * AI 标记：Suzu 模型的标记在注释里写作 ◇，画成 logo 里的 ◈（空心菱形套实心小菱形）。
 * 它和万象语法模型（❖）都参与了同一个候选时，画成 ◇ 里套一个 ❖，只占一个标记的位置（[combo]）。
 * 大小和位置取画笔里 ◇ 的字形，颜色和透明度跟随画笔，暗标记照常变淡。与 Mac 的 BadgeGlyph 画法相同。
 */
class BadgeSpan(
    val combo: Boolean,
) : ReplacementSpan() {
    override fun getSize(
        paint: Paint,
        text: CharSequence?,
        start: Int,
        end: Int,
        fm: Paint.FontMetricsInt?,
    ): Int {
        fm?.let { paint.getFontMetricsInt(it) }
        return paint.measureText(OUTER).roundToInt()
    }

    override fun draw(
        canvas: Canvas,
        text: CharSequence?,
        start: Int,
        end: Int,
        x: Float,
        top: Int,
        y: Int,
        bottom: Int,
        paint: Paint,
    ) {
        val ink = Rect()
        paint.getTextBounds(OUTER, 0, OUTER.length, ink)
        val width = paint.measureText(OUTER)
        val side = if (ink.height() > 0) min(width, ink.height().toFloat()) else width * 0.8f
        val cx = x + width / 2
        val cy = if (ink.height() > 0) y + ink.exactCenterY() else y - side / 2
        val stroke = max(1f, paint.textSize * 0.055f)
        val r = side / 2 - stroke * 0.71f // 尖角沿对角线伸出 √2/2 倍线宽

        val oldStyle = paint.style
        val oldWidth = paint.strokeWidth
        val oldJoin = paint.strokeJoin
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = stroke
        paint.strokeJoin = Paint.Join.MITER
        canvas.drawPath(diamond(cx, cy, r), paint)
        paint.style = Paint.Style.FILL
        if (combo) {
            // 里面的 ❖：半径为外框的一半，四瓣各是一个小菱形，瓣间留缝
            val petal = r * 0.5f / 2
            val gap = max(0.5f, stroke * 0.45f)
            val pr = max(0.5f, petal - gap / 2)
            for ((dx, dy) in PETALS) {
                canvas.drawPath(diamond(cx + dx * petal, cy + dy * petal, pr), paint)
            }
        } else {
            canvas.drawPath(diamond(cx, cy, r * 0.45f), paint)
        }
        paint.style = oldStyle
        paint.strokeWidth = oldWidth
        paint.strokeJoin = oldJoin
    }

    private fun diamond(
        cx: Float,
        cy: Float,
        r: Float,
    ) = Path().apply {
        moveTo(cx, cy - r)
        lineTo(cx + r, cy)
        lineTo(cx, cy + r)
        lineTo(cx - r, cy)
        close()
    }

    companion object {
        private const val OUTER = "◇"
        private val PETALS = listOf(1f to 0f, -1f to 0f, 0f to 1f, 0f to -1f)
        private val MARKS = Regex("❖\\s*[◇◈]|[◇◈]")

        /** 把注释里的 ◇、◈ 以及相邻的 ❖ 与 ◇ 换成画好的标记；都没有时原样返回 */
        fun apply(comment: String): CharSequence {
            val matches = MARKS.findAll(comment).toList()
            if (matches.isEmpty()) return comment
            val s = SpannableString(comment)
            for (m in matches) {
                s.setSpan(BadgeSpan(combo = '❖' in m.value), m.range.first, m.range.last + 1, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            }
            return s
        }
    }
}
