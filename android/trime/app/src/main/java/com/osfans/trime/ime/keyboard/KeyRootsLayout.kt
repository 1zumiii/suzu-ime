// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.keyboard

import kotlin.math.ceil
import kotlin.math.max
import kotlin.math.min

/** 键帽的尺寸与字的大小，单位都是像素。坐标从键帽（不含按键间隙）的左上角算起 */
internal data class CapMetrics(
    val width: Float,
    val height: Float,
    /** 字母的字号，与字形在基线上、下伸出的最大高度 */
    val letterSize: Float,
    val ascent: Float,
    val descent: Float,
    /** 没有字根时字母的基线 */
    val baseline: Float,
    /** 长按符号的宽度和下沿，不显示时为 0 */
    val cornerWidth: Float,
    val cornerBottom: Float,
    val minRoot: Float,
    val maxRoot: Float,
    val pad: Float,
)

/** 一块排得整整齐齐的字根：从左到右、从上到下，只排前 [shown] 个 */
internal data class RootGrid(val size: Float, val columns: Int, val shown: Int, val left: Float, val top: Float) {
    val rows get() = if (shown == 0) 0 else (shown + columns - 1) / columns
    val width get() = min(columns, shown) * size * PITCH_X
    val height get() = rows * size * PITCH_Y

    fun centerX(index: Int) = left + (index % columns + 0.5f) * size * PITCH_X

    fun centerY(index: Int) = top + (index / columns + 0.5f) * size * PITCH_Y

    companion object {
        const val PITCH_X = 1.06f
        const val PITCH_Y = 1.1f
        private const val STEPS = 16

        fun capacity(size: Float, width: Float, height: Float) =
            if (width <= 0 || height <= 0) 0 else (width / (size * PITCH_X)).toInt() * (height / (size * PITCH_Y)).toInt()

        /** 在区域正中排 [count] 个，字尽量大；最小的字号也放不下时省略后面的 */
        fun fit(count: Int, left: Float, top: Float, width: Float, height: Float, minSize: Float, maxSize: Float): RootGrid {
            val size = (0..STEPS).map { maxSize + (minSize - maxSize) * it / STEPS }
                .firstOrNull { capacity(it, width, height) >= count } ?: minSize
            val shown = min(count, capacity(size, width, height))
            if (shown <= 0) return RootGrid(size, 1, 0, left, top)
            val most = (width / (size * PITCH_X)).toInt()
            val rows = ceil(shown / most.toFloat()).toInt()
            val grid = RootGrid(size, ceil(shown / rows.toFloat()).toInt(), shown, left, top)
            return grid.copy(left = left + (width - grid.width) / 2, top = top + (height - grid.height) / 2)
        }
    }
}

/** 带字根的键帽上，字母、长按符号和字根各放在哪里。三者互不重叠，也不超出键帽。[letterScale]、[cornerScale] 为 0 时不画 */
internal data class KeyRootsLayout(
    val letterX: Float,
    val baseline: Float,
    val letterScale: Float,
    val cornerX: Float,
    val cornerScale: Float,
    val grid: RootGrid,
) {
    companion object {
        /** 字母占的宽度，按最宽的字母留，各键的字母才对得齐 */
        private const val SLOT = 0.9f

        /** 键帽太矮时，字母缩到比这还小就把长按符号移开 */
        private const val SMALL = 0.68f

        /** 代表字根放在字母下面时，字母最多缩到这么小，再小就改放右边 */
        private const val LEAST = 0.8f

        fun main(cap: CapMetrics, count: Int): KeyRootsLayout = with(cap) {
            // 按键帽决定放法，不看字根个数，一排键才一致
            val band = maxRoot * RootGrid.PITCH_Y
            val rootTop = height - pad - band
            val scale = min(1f, (rootTop - max(pad, cornerBottom)) / (ascent + descent))
            if (scale < LEAST) return beside(cap, count)
            KeyRootsLayout(
                letterX = width / 2,
                baseline = min(baseline, rootTop - descent * scale),
                letterScale = scale,
                cornerX = width / 2,
                cornerScale = 1f,
                grid = RootGrid.fit(count, pad, rootTop, width - pad * 2, band, minRoot, maxRoot),
            )
        }

        /**
         * 只排字根，字母看按下时的气泡。字号按字根最多的键有 [most] 个来定，各键才一样大。
         * 长按符号占了地方、字根排不全时不画符号
         */
        fun all(cap: CapMetrics, count: Int, most: Int = count): KeyRootsLayout = with(cap) {
            val across = width - pad * 2
            val full = max(count, most)
            val below = max(pad, cornerBottom)
            val marked = cornerWidth > 0 && RootGrid.capacity(minRoot, across, height - pad - below) >= full
            val top = if (marked) below else pad
            val room = height - pad - top
            val size = RootGrid.fit(full, pad, top, across, room, minRoot, maxRoot).size
            KeyRootsLayout(
                letterX = width / 2,
                baseline = baseline,
                letterScale = 0f,
                cornerX = width / 2,
                cornerScale = if (marked) shrink(across, cornerWidth) else 0f,
                grid = RootGrid.fit(count, pad, top, across, room, size, size),
            )
        }

        /** 字母在左、字根在右，两者挨着、整体居中 */
        private fun beside(cap: CapMetrics, count: Int): KeyRootsLayout = with(cap) {
            val ink = ascent + descent
            val cell = maxRoot * RootGrid.PITCH_X
            val widest = min(1f, (width - pad * 3 - cell) / (letterSize * SLOT))
            val below = max(pad, cornerBottom)
            val stacked = min(widest, (height - pad - below) / ink)
            // 键帽太矮，长按符号下面放不下字母：符号移到字根上面
            val stack = stacked >= min(widest, SMALL)
            val scale = if (stack) stacked else min(widest, (height - pad * 2) / ink)
            val slot = letterSize * SLOT * scale
            val x = pad * 2 + slot
            val top = if (stack) pad else below
            val grid = RootGrid.fit(count, x, top, width - pad - x, height - pad - top, minRoot, maxRoot)
            val room = width - pad - x
            val used = min(room, maxOf(grid.width, cell, if (stack) 0f else cornerWidth))
            val shift = (room - used) / 2
            val area = if (stack) below to height - pad else pad to height - pad
            val cornerScale = shrink(if (stack) slot else room, cornerWidth)
            KeyRootsLayout(
                letterX = pad + shift + slot / 2,
                baseline = (area.first + area.second - ink * scale) / 2 + ascent * scale,
                letterScale = scale,
                cornerX = if (stack) pad + shift + slot / 2 else x + shift + used / 2,
                cornerScale = cornerScale,
                grid = grid.copy(left = x + shift + (used - grid.width) / 2),
            )
        }

        private fun shrink(room: Float, width: Float) = if (width <= room) 1f else room / width
    }
}
