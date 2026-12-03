// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

data class HostColors(val background: Int?, val text: Int?)

/** 取宿主配色，可能很慢、可能失败、结果可能晚于下一次切换输入框才到 */
interface HostColorSource {
    suspend fun query(editor: EditorSpec): HostColors?
}

/**
 * 宿主配色缓存，键由包名和昼夜模式组成。持久化实现让进程重启后第一次进入 App 也能直接用上次的配色，
 * 否则键盘和自动填充建议卡片只能先按系统深浅色猜（卡片样式在系统请求时就定下，之后改不了）。
 */
interface HostColorCache {
    fun get(pkg: String, night: Boolean): HostColors?

    fun put(pkg: String, night: Boolean, colors: HostColors)

    class InMemory : HostColorCache {
        private val map = mutableMapOf<Pair<String, Boolean>, HostColors>()

        override fun get(pkg: String, night: Boolean) = map[pkg to night]

        override fun put(pkg: String, night: Boolean, colors: HostColors) {
            map[pkg to night] = colors
        }
    }
}
