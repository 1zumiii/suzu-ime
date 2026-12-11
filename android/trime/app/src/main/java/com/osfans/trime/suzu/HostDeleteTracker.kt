/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

/**
 * 输入法交给宿主的退格是否按预期落地。核心按键时已按会话历史截断一个字，宿主的光标更新必须证明删的正是光标前那个字，
 * 否则上文作废。只在主线程使用，不读宿主。
 *
 * 每次退格前记下预计落点：光标前最后一个字是代理对时前移 2 个单元，否则前移 1 个。按住退格连发时依次往前推。
 * 光标更新要从上一个确认位置出发（退格前的光标，或上一次落地处），正好落在某个预计落点（宿主可能把几次退格合并成
 * 一次更新）才算落地；起点不符、落在别处、代次变了或隔太久都算对不上，清空待核对的退格。
 *
 * 只看位置分不出“退格没生效、随后恰好点到预计落点”：起点与落点都一样。要分清得比对光标后的文字，
 * 这里不为此读宿主，留给真机验证。
 */
class HostDeleteTracker(private val windowMs: Long = 500) {
    enum class Result { NONE, LANDED, MISMATCH }

    private var generation = -1
    private val landings = ArrayDeque<Int>()

    /** 上一个确认位置：第一次退格前的光标，之后是上一次落地处 */
    private var confirmed = -1

    /** 待核对的退格之后光标前的文字，用来推下一个落点 */
    private var remaining = ""
    private var lastAt = 0L

    val pending: Int get() = landings.size

    fun clear() {
        landings.clear()
        remaining = ""
    }

    /**
     * 退格交给宿主之前。before 是已知的光标前文字。
     * 返回 false 表示无法核对：选区未知或非空、光标前文字不知道。调用方应作废上文。
     */
    fun noteDelete(generation: Int, selStart: Int, selEnd: Int, before: String, now: Long): Boolean {
        if (landings.isNotEmpty() && (generation != this.generation || now - lastAt > windowMs)) clear()
        val base: Int
        if (landings.isEmpty()) {
            if (selStart < 0 || selStart != selEnd) return false
            base = selStart
            confirmed = selStart
            remaining = before
        } else {
            base = landings.last()
        }
        if (base == 0) return true // 光标在开头，宿主不会变
        val width = lastCharWidth(remaining)
        if (width == 0 || width > base) {
            clear()
            return false
        }
        this.generation = generation
        landings.addLast(base - width)
        remaining = remaining.dropLast(width)
        lastAt = now
        return true
    }

    /** 宿主报告选区变化 */
    fun onSelection(generation: Int, oldStart: Int, oldEnd: Int, newStart: Int, newEnd: Int, now: Long): Result {
        if (landings.isEmpty()) return Result.NONE
        if (newStart == oldStart && newEnd == oldEnd) return Result.NONE // 选区没变，不说明什么
        val fromConfirmed = oldStart == confirmed && oldEnd == confirmed
        val inTime = generation == this.generation && now - lastAt <= windowMs
        val index = if (inTime && fromConfirmed && newStart == newEnd) {
            landings.indexOf(newStart)
        } else {
            -1
        }
        if (index < 0) {
            clear()
            return Result.MISMATCH
        }
        repeat(index + 1) { landings.removeFirst() }
        confirmed = newStart
        if (landings.isEmpty()) remaining = ""
        return Result.LANDED
    }

    private companion object {
        /** 最后一个码位占几个 UTF-16 单元；文字为空或结尾是落单的代理项时返回 0（不知道） */
        fun lastCharWidth(text: String): Int {
            val last = text.lastOrNull() ?: return 0
            if (!last.isSurrogate()) return 1
            return if (last.isLowSurrogate() && text.length >= 2 && text[text.length - 2].isHighSurrogate()) 2 else 0
        }
    }
}
