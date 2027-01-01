// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect
import androidx.core.graphics.PaintCompat
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.KeyRootsStyle
import kotlin.math.max

/** 带字根的键帽上的字：字母或长按符号，和字根。每个键一份，尺寸和内容不变时沿用排好的结果 */
internal class KeyRootsLabel {
    /** 影响排版的全部条件 */
    private data class Input(
        val width: Int,
        val height: Int,
        val style: KeyRootsStyle,
        val roots: KeyRoots,
        val corner: String,
        val most: Int,
        val metrics: KeyMetrics,
    )

    private var input: Input? = null
    private var texts = emptyList<String>()
    private var bright = 0    // 前几个是代表字根
    private var layout: KeyRootsLayout? = null
    private val bounds = Rect()

    /**
     * 画在 [left]、[top] 起的键帽上。三支画笔的字体、字号和颜色由调用方设好，[root] 的字号是字根最大的字号，
     * [minRoot] 是最小的。完整字根里，代表字根用字母的颜色。
     */
    fun draw(
        canvas: Canvas,
        left: Float,
        top: Float,
        width: Int,
        height: Int,
        label: String,
        corner: String,
        style: KeyRootsStyle,
        roots: KeyRoots,
        metrics: KeyMetrics,
        pad: Float,
        minRoot: Float,
        text: Paint,
        cornerPaint: Paint,
        root: Paint,
    ) {
        val maxRoot = root.textSize
        val now = Input(width, height, style, roots, corner, KeyRoots.most, metrics)
        val placed = layout.takeIf { now == input } ?: run {
            val main = visible(roots.main, root)
            texts = if (style == KeyRootsStyle.MAIN) main else visible(roots.all, root)
            bright = if (style == KeyRootsStyle.MAIN) 0 else main.size
            val cap = measure(width.toFloat(), height.toFloat(), corner, pad, minRoot.coerceAtMost(maxRoot), maxRoot, text, cornerPaint)
            (if (style == KeyRootsStyle.MAIN || texts.isEmpty()) KeyRootsLayout.main(cap, texts.size) else KeyRootsLayout.all(cap, texts.size, now.most)).also {
                layout = it
                input = now
            }
        }
        canvas.save()
        canvas.translate(left, top)
        if (placed.letterScale > 0) {
            text.textSize *= placed.letterScale
            canvas.drawText(label, placed.letterX, placed.baseline, text)
        }
        if (corner.isNotEmpty() && placed.cornerScale > 0) {
            cornerPaint.textSize *= placed.cornerScale
            canvas.drawText(corner, placed.cornerX, -cornerPaint.fontMetrics.top, cornerPaint)
        }
        val grid = placed.grid
        val dim = root.color
        for (i in 0 until grid.shown) {
            root.color = if (i < bright) text.color else dim
            root.textSize = grid.size
            val w = root.measureText(texts[i])
            if (w > grid.size * RootGrid.PITCH_X) root.textSize = grid.size * grid.size / w   // 一项写了几个字
            canvas.drawText(texts[i], grid.centerX(i), grid.centerY(i) + root.textSize * HAN_CENTER, root)
        }
        canvas.restore()
    }

    private fun measure(
        width: Float, height: Float, corner: String, pad: Float, minRoot: Float, maxRoot: Float, text: Paint, cornerPaint: Paint,
    ): CapMetrics {
        text.getTextBounds(TALL, 0, TALL.length, bounds)
        val line = text.fontMetrics
        return CapMetrics(
            width = width,
            height = height,
            letterSize = text.textSize,
            ascent = -bounds.top.toFloat(),
            descent = max(0, bounds.bottom).toFloat(),
            baseline = height / 2 - (line.ascent + line.descent) / 2,
            cornerWidth = if (corner.isEmpty()) 0f else cornerPaint.measureText(corner),
            cornerBottom = if (corner.isEmpty()) 0f else -cornerPaint.fontMetrics.top + cornerPaint.textSize * CORNER_DROP,
            minRoot = minRoot,
            maxRoot = maxRoot,
            pad = pad,
        )
    }

    companion object {
        /** 有上伸和下伸笔画的字母，量出各个字母共用的高度 */
        private const val TALL = "bdhlgpqy"

        /** 汉字的中心在基线上方多高，按字号算 */
        private const val HAN_CENTER = 0.38f

        /** 括号等符号伸到基线下面多少 */
        private const val CORNER_DROP = 0.15f

        /** 去掉字体里没有的字，免得显示成方框 */
        fun visible(roots: List<String>, paint: Paint) = roots.filter { root ->
            var i = 0
            while (i < root.length) {
                val n = Character.charCount(root.codePointAt(i))
                if (!PaintCompat.hasGlyph(paint, root.substring(i, i + n))) return@filter false
                i += n
            }
            true
        }
    }
}
