/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

/**
 * 光标换词一次查询共用的绝对期限：查词库、各次打分都只用剩余时间，过期后不再发新请求。
 * 守护进程里已经在算的一批算完才释放，这里只保证不再追加
 */
class SwapDeadline(totalMs: Long, private val now: () -> Long = { System.nanoTime() / 1_000_000 }) {
    private val at = now() + totalMs

    fun remaining(): Long = at - now()

    fun expired(): Boolean = remaining() <= 0

    /** 这次请求最多等多久：cap 与剩余时间中小的那个；已过期时为 0 */
    fun budget(cap: Int): Int = remaining().coerceIn(0, cap.toLong()).toInt()
}
