/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.os.SystemClock
import android.view.View
import androidx.core.graphics.ColorUtils
import com.osfans.trime.suzu.voice.VoiceInput
import splitties.dimensions.dp
import kotlin.math.sin

/** 听写条上的声波：安静时是一排小点，说话时点按音量拉成竖条，从右往左走。同一排点也用来表示下载进度 */
internal class VoiceWave(context: Context) : View(context) {
    sealed interface Mode {
        data object Still : Mode

        data object Live : Mode

        /** 说完了，等最后一句的结果：声波落回小点，亮处来回走 */
        data object Settling : Mode

        data class Progress(val done: Float) : Mode
    }

    var mode: Mode = Mode.Still
        set(value) {
            if (field == value) return
            if (value == Mode.Live) levels.fill(0f)
            field = value
            invalidate()
        }

    var color = 0
        set(value) {
            field = ColorUtils.setAlphaComponent(value, 0xFF)
            invalidate()
        }

    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val levels = FloatArray(160)   // 从新到旧
    private var pushedAt = 0L
    private val thickness = dp(2.5f)
    private val pitch = dp(6f)

    fun push(level: Float) {
        if (mode != Mode.Live) return
        levels.copyInto(levels, 1, 0, levels.size - 1)
        levels[0] = level
        pushedAt = SystemClock.uptimeMillis()
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        if (width == 0) return
        val now = SystemClock.uptimeMillis()
        val mode = mode
        // 两块录音之间匀速移动，不一格一格地跳
        val moved = if (mode == Mode.Live) ((now - pushedAt) / VoiceInput.BLOCK_MS.toFloat()).coerceIn(0f, 1f) else 1f
        val middle = height / 2f
        val reach = height * 0.58f - thickness
        var i = 0
        while (i < levels.size) {
            val x = width - thickness / 2 + pitch * (1 - moved) - i * pitch
            if (x < thickness / 2) break
            if (mode == Mode.Settling) levels[i] *= SETTLE
            val level = if (i == 0) levels[0] * moved else levels[i]
            val half = (thickness + reach * level) / 2
            val along = x / width
            val light = when (mode) {
                Mode.Still -> DIM
                Mode.Live -> DIM + (1 - DIM) * minOf(1f, level * 2.5f)
                Mode.Settling -> DIM + (1 - DIM) * 0.5f * (1 + sin(along * 7f - now / 180f))
                is Mode.Progress -> if (along <= mode.done) 1f else DIM
            }
            // 左端渐隐，不和名字挤在一起
            val fade = if (mode is Mode.Progress) 1f else minOf(1f, along / FADE)
            paint.color = ColorUtils.setAlphaComponent(color, (light * fade * 0xE6).toInt())
            canvas.drawRoundRect(x - thickness / 2, middle - half, x + thickness / 2, middle + half, thickness / 2, thickness / 2, paint)
            i++
        }
        if (mode == Mode.Live || mode == Mode.Settling) postInvalidateOnAnimation()
    }

    private companion object {
        const val DIM = 0.3f
        const val FADE = 0.3f
        const val SETTLE = 0.86f
    }
}
