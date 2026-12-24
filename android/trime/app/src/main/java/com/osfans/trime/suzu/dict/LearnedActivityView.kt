/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Shader
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import androidx.core.graphics.ColorUtils
import com.google.android.material.R as MR
import com.osfans.trime.R
import com.osfans.trime.ui.common.themeColor
import java.text.NumberFormat
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/** 每天的学习次数：近 30 天柱状图，或一周一列的热力图。点一天打开当天的词，横着滑动可以逐天查看次数 */
@SuppressLint("ViewConstructor")
internal class LearnedActivityView(
    context: Context,
    private val activity: LearnedActivity,
    private val heatmap: Boolean,
    /** 手指按着的那天和次数，松开后为空 */
    private val onHover: (Pair<Int, Int>?) -> Unit,
    private val onOpen: (Int) -> Unit,
) : View(context) {
    private val density = resources.displayMetrics.density
    private fun dp(v: Float) = v * density

    private val primary = context.themeColor(androidx.appcompat.R.attr.colorPrimary)
    private val onSurface = context.themeColor(MR.attr.colorOnSurface)
    private val faint = context.themeColor(MR.attr.colorOnSurfaceVariant)
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val label = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = faint
        textSize = 11 * resources.displayMetrics.scaledDensity
    }
    private val path = Path()

    private val bars = if (heatmap) emptyList() else activity.bars()
    private var grid = LearnedActivity.Grid(emptyList(), emptyList())
    private var columns = 0
    private var cell = 0f
    private val gap = dp(3f)
    private val left = dp(22f)
    private val top = dp(20f)
    private var hovered: Int? = null

    init {
        contentDescription = context.getString(R.string.suzu_learned_chart)
        isClickable = true
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        if (heatmap) {
            columns = ((w - left + gap) / (dp(14f) + gap)).toInt().coerceIn(1, 53)
            cell = (w - left - gap * (columns - 1)) / columns
            grid = activity.weeks(columns)
            setMeasuredDimension(w, (top + 7 * cell + 6 * gap).toInt() + 1)
        } else {
            setMeasuredDimension(w, dp(150f).toInt())
        }
    }

    override fun onDraw(canvas: Canvas) = if (heatmap) drawGrid(canvas) else drawBars(canvas)

    private fun drawBars(canvas: Canvas) {
        val peak = max(1, bars.maxOf { it.count })
        val head = dp(16f)
        val foot = height - dp(20f)
        val plot = foot - head
        val space = dp(3f)
        val w = (width - space * (bars.size - 1)) / bars.size
        line.strokeWidth = dp(0.75f)
        for (f in listOf(0f, 0.5f, 1f)) {
            line.color = ColorUtils.setAlphaComponent(onSurface, if (f == 1f) 30 else 16)
            canvas.drawLine(0f, head + plot * f, width.toFloat(), head + plot * f, line)
        }
        if (bars.any { it.count > 0 }) {
            label.textAlign = Paint.Align.RIGHT
            canvas.drawText(NumberFormat.getIntegerInstance().format(peak), width.toFloat(), head - dp(4f), label)
        }
        bars.forEachIndexed { i, b ->
            val x = i * (w + space)
            if (b.count > 0) {
                val y = foot - max(dp(5f), plot * b.count / peak)
                val a = if (hovered == null) (if (b.today) 1f else 0.8f) else if (hovered == b.day) 1f else 0.4f
                fill.color = primary   // 渐变会乘上画笔的透明度，先换成不透明的
                fill.shader = LinearGradient(0f, y, 0f, foot, alpha(primary, a), alpha(primary, a * 0.6f), Shader.TileMode.CLAMP)
                val r = min(dp(3.5f), w / 2)
                path.rewind()
                path.addRoundRect(x, y, x + w, foot, floatArrayOf(r, r, r, r, 0f, 0f, 0f, 0f), Path.Direction.CW)
                canvas.drawPath(path, fill)
                fill.shader = null
            } else {
                fill.color = ColorUtils.setAlphaComponent(onSurface, if (hovered == b.day) 56 else 20)
                canvas.drawRoundRect(x, foot - dp(3f), x + w, foot, dp(1.5f), dp(1.5f), fill)
            }
            if (i == 0 || i == 9 || i == 19 || i == bars.lastIndex) {
                label.textAlign = if (i == 0) Paint.Align.LEFT else if (b.today) Paint.Align.RIGHT else Paint.Align.CENTER
                val at = if (i == 0) x else if (b.today) x + w else x + w / 2
                val text = if (b.today) context.getString(R.string.suzu_learned_today) else "${b.day / 100 % 100}/${b.day % 100}"
                canvas.drawText(text, at, height - dp(4f), label)
            }
        }
    }

    private fun drawGrid(canvas: Canvas) {
        label.textAlign = Paint.Align.LEFT
        val months = resources.getStringArray(R.array.suzu_learned_months)
        for (t in grid.ticks) canvas.drawText(months[t.month - 1], left + t.column * (cell + gap), dp(12f), label)
        val weekdays = resources.getStringArray(R.array.suzu_learned_weekdays)
        for (row in 0..6 step 2) {
            canvas.drawText(weekdays[row], 0f, top + row * (cell + gap) + cell / 2 - (label.ascent() + label.descent()) / 2, label)
        }
        val peak = grid.cells.maxOfOrNull { it.count } ?: 0
        val today = grid.cells.lastOrNull()?.day
        line.strokeWidth = dp(1.25f)
        for (c in grid.cells) {
            val x = left + c.column * (cell + gap)
            val y = top + c.row * (cell + gap)
            val tier = LearnedActivity.tier(c.count, peak)
            fill.color = if (tier > 0) alpha(primary, LearnedActivity.tierAlpha[tier]) else ColorUtils.setAlphaComponent(onSurface, 16)
            canvas.drawRoundRect(x, y, x + cell, y + cell, dp(3.5f), dp(3.5f), fill)
            if (c.day == hovered || c.day == today) {
                line.color = ColorUtils.setAlphaComponent(onSurface, if (c.day == hovered) 216 else 107)
                val i = line.strokeWidth / 2
                canvas.drawRoundRect(x + i, y + i, x + cell - i, y + cell - i, dp(3f), dp(3f), line)
            }
        }
    }

    private fun alpha(color: Int, a: Float) = ColorUtils.setAlphaComponent(color, (a * 255).toInt())

    /** 这个位置是哪一天、学了几次 */
    fun hit(x: Float, y: Float): Pair<Int, Int>? {
        if (!heatmap) return bars.getOrNull((x / width * bars.size).toInt().coerceIn(0, bars.lastIndex))?.let { it.day to it.count }
        val column = ((x - left + gap / 2) / (cell + gap)).toInt().coerceIn(0, columns - 1)
        val row = ((y - top + gap / 2) / (cell + gap)).toInt().coerceIn(0, 6)
        return grid.cells.firstOrNull { it.column == column && it.row == row }?.let { it.day to it.count }
    }

    private var downX = 0f
    private var scrubbing = false
    private val slop = ViewConfiguration.get(context).scaledTouchSlop

    private fun hover(at: Pair<Int, Int>?) {
        if (hovered == at?.first) return
        hovered = at?.first
        onHover(at)
        invalidate()
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downX = event.x
                scrubbing = false
                hover(hit(event.x, event.y))
            }
            MotionEvent.ACTION_MOVE -> {
                if (!scrubbing && abs(event.x - downX) > slop) {
                    scrubbing = true
                    parent.requestDisallowInterceptTouchEvent(true)
                }
                if (scrubbing) hover(hit(event.x, event.y))
            }
            MotionEvent.ACTION_UP -> {
                val at = hit(event.x, event.y)
                hover(null)
                // 滑动是在看次数，松手不打开
                if (!scrubbing && at != null && at.second > 0) onOpen(at.first)
            }
            MotionEvent.ACTION_CANCEL -> hover(null)
        }
        return true
    }
}
