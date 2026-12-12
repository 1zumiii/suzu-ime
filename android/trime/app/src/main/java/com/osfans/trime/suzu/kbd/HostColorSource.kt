// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch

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

/** 在输入会话的主线程使用。输入框、昼夜或偏好改变时取消旧请求，包括同一包名的请求。 */
internal class HostPalette(
    private val scope: CoroutineScope,
    private val enabled: () -> Boolean,
    private val source: HostColorSource,
    private val cache: HostColorCache,
    private val fixedDark: (String) -> Boolean? = { null },
    private val render: (HostColors?, Boolean) -> Unit,
) {
    private var pending: Job? = null

    fun cancel() {
        pending?.cancel()
        pending = null
    }

    fun show(editor: EditorSpec, night: Boolean, refresh: Boolean = false) {
        fixedDark(editor.packageName)?.let { dark ->
            cancel()
            // 无宿主颜色时，渲染器使用第二个参数作为配色，系统昼夜仍由 InputSession 保存。
            render(null, dark)
            return
        }
        if (editor.packageName.isBlank()) {
            cancel()
            render(null, night)
            return
        }
        val cached = if (enabled()) cache.get(editor.packageName, night) else null
        render(cached, night)
        if (refresh || (cached == null && pending?.isActive != true)) request(editor, night)
    }

    fun request(editor: EditorSpec, night: Boolean) {
        cancel()
        if (!enabled() || editor.packageName.isBlank() || fixedDark(editor.packageName) != null) return
        pending = scope.launch {
            val colors = try {
                source.query(editor)
            } catch (e: CancellationException) {
                throw e
            } catch (_: Exception) {
                null
            } ?: return@launch
            if (!isActive || !enabled() || fixedDark(editor.packageName) != null) return@launch
            if (colors.background == null && colors.text?.let(ThemeSelector::decideFromText) == null) return@launch
            cache.put(editor.packageName, night, colors)
            render(colors, night)
        }
    }
}
