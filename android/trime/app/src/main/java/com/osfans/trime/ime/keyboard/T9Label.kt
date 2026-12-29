// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect

/** 九键键帽上的字：数字在上、字母在下，整块按实际字形居中。键盘和设置页的示意图共用 */
internal class T9Label {
    private val glyphBounds = Rect()
    private val digitBounds = Rect()

    /** 两支画笔的字体、字号和颜色由调用方设好。放不进 [maxWidth]、[maxHeight] 时整体缩小 */
    fun draw(
        canvas: Canvas,
        label: String,
        digit: String,
        centerX: Float,
        centerY: Float,
        maxWidth: Float,
        maxHeight: Float,
        gap: Float,
        text: Paint,
        corner: Paint,
    ) {
        text.textAlign = Paint.Align.LEFT
        text.getTextBounds(label, 0, label.length, glyphBounds)
        var blockHeight = glyphBounds.height().toFloat()
        if (digit.isNotEmpty()) {
            corner.getTextBounds(digit, 0, digit.length, digitBounds)
            blockHeight += gap + digitBounds.height()
        }
        val scale = minOf(1f, maxWidth / text.measureText(label), maxHeight / blockHeight)
        canvas.save()
        canvas.translate(centerX, centerY)
        canvas.scale(scale, scale)
        if (digit.isNotEmpty()) canvas.drawText(digit, 0f, -blockHeight / 2 - digitBounds.top, corner)
        canvas.drawText(label, -glyphBounds.exactCenterX(), blockHeight / 2 - glyphBounds.bottom, text)
        canvas.restore()
    }

    companion object {
        const val DIGIT_SP = 11f
        const val GAP_DP = 3f
        const val WIDTH_SHARE = 0.88f
        const val HEIGHT_SHARE = 0.82f

        fun textSp(spec: KeySpec, label: String, longTextSp: Float): Float = when {
            spec.composing is KeyCommand.T9Pick && label.first().isLetter() -> 17f
            spec.slideCursor -> 16f
            spec.textSp > 0 -> spec.textSp
            label.length > 1 -> longTextSp
            else -> 21f
        }
    }
}
