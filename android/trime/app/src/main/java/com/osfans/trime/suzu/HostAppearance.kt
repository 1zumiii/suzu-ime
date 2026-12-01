/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import android.content.Context
import android.util.Log
import rikka.shizuku.Shizuku
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

/**
 * 经 Shizuku 以 shell 身份读 WindowManager 记录的宿主状态栏外观，判断当前应用是深色还是浅色。
 * 输入框字色（TextAppearanceInfo）取不到时用它，WebView、Flutter、自绘输入框的应用也有这个信号。
 * 只读 `dumpsys window displays` 里的焦点窗口和状态栏外观区域，不读应用的内容，不截屏。
 * Shizuku 没在运行或没授权时什么都不做，也不弹授权。
 */
object HostAppearance {
    private const val TAG = "SuzuColor"
    private const val COMMAND = "dumpsys window displays | grep -E 'mFocusedWindow=|AppearanceRegion\\{'"
    private const val RETRY_DELAY_MS = 250L

    /** 单线程，查询排队执行，回调里自己判断结果是否已经过时 */
    private val executor = Executors.newSingleThreadScheduledExecutor { Thread(it, "SuzuHostAppearance").apply { isDaemon = true } }
    private val watchdog = Executors.newSingleThreadScheduledExecutor { Thread(it, "SuzuHostAppearanceTimeout").apply { isDaemon = true } }
    fun query(
        context: Context,
        pkg: String,
        isCurrent: () -> Boolean,
        onResult: (Boolean?, HostTheme.Colors?) -> Unit,
    ) {
        if (!packageName.matches(pkg)) return
        fun check(previous: Snapshot?) {
            if (!isCurrent()) return
            val availability = AiDaemonLauncher.availability()
            val dump = if (availability == AiDaemonLauncher.Availability.READY) {
                runCatching { readOutput(COMMAND) }.onFailure { Log.w(TAG, "读取宿主窗口外观失败") }.getOrNull()
            } else {
                null
            }
            val dark = dump?.let { parse(it, pkg) }
            if (!isCurrent()) return
            val component = dump?.let { focusedRegex.find(it)?.groupValues?.get(1) }
                ?.takeIf { it.substringBefore('/') == pkg && '/' in it }
            val task = component?.let {
                runCatching {
                    readOutput("dumpsys activity -p $pkg recents | grep -E 'Recent #[0-9]+: Task|topActivity=|taskDescription \\{'")
                        ?.let { output -> parseTaskColors(output, it) }
                }.getOrNull()
            }
            if (!isCurrent()) return
            val colors = runCatching { HostTheme.resolve(context, pkg, component, task) }
                .getOrElse { HostTheme.Colors(null, null, task) }
            val observed = Snapshot(dark, colors, component)
            val result = if (previous == null) observed else previous.updatedWith(observed)
            if (!isCurrent()) return
            if (result != previous) onResult(result.dark, result.colors)
            if (previous == null && availability != AiDaemonLauncher.Availability.NEEDS_PERMISSION &&
                observed.needsRetry()
            ) {
                executor.schedule({ check(observed) }, RETRY_DELAY_MS, TimeUnit.MILLISECONDS)
            }
        }
        executor.execute { check(null) }
    }

    internal data class Snapshot(
        val dark: Boolean?,
        val colors: HostTheme.Colors?,
        val component: String?,
    ) {
        fun needsRetry() = dark == null || colors?.task == null

        fun updatedWith(next: Snapshot): Snapshot {
            if (component != null) {
                if (next.component == null) return this
                if (next.component != component) return next
            }
            val previous = colors
            val latest = next.colors
            val merged = when {
                previous == null -> latest
                latest == null -> previous
                else -> HostTheme.Colors(
                    latest.light ?: previous.light,
                    latest.dark ?: previous.dark,
                    latest.task ?: previous.task,
                )
            }
            return Snapshot(next.dark ?: dark, merged, next.component)
        }
    }

    private fun readOutput(command: String): String? {
        val method = Shizuku::class.java.getDeclaredMethod(
            "newProcess", Array<String>::class.java, Array<String>::class.java, String::class.java,
        )
        method.isAccessible = true
        val proc = method.invoke(null, arrayOf("sh", "-c", command), null, null) as Process
        val killer = watchdog.schedule({ proc.destroy() }, 2, TimeUnit.SECONDS)
        try {
            val result = proc.inputStream.bufferedReader().use { it.readText() }
            return if (proc.waitFor(2, TimeUnit.SECONDS) && proc.exitValue() == 0) result else null
        } finally {
            killer.cancel(false)
            proc.destroy()
        }
    }

    private val packageName = Regex("""[A-Za-z0-9_]+(\.[A-Za-z0-9_]+)*""")
    private val focusedRegex = Regex("""mFocusedWindow=Window\{\S+ u\d+ ([^\s}]+)""")
    private val regionRegex = Regex("""AppearanceRegion\{([^}]*?)\s*bounds=\[(-?\d+),(-?\d+)]""")
    private val taskHeader = Regex("""\* Recent #\d+: Task\{""")
    private val taskColors = Regex("""\b(colorBackground|colorPrimary)=#([0-9a-fA-F]{8})\b""")

    internal fun parseTaskColors(dump: String, focusedComponent: String): HostTheme.Palette? {
        fun flatten(component: String): String {
            val pkg = component.substringBefore('/')
            val activity = component.substringAfter('/')
            return if (activity.startsWith('.')) "$pkg/$pkg$activity" else component
        }
        val focused = flatten(focusedComponent)
        val task = taskHeader.split(dump).drop(1).singleOrNull { block ->
            val activity = block.lineSequence().map { it.trim() }
                .firstOrNull { it.startsWith("topActivity={") && it.endsWith('}') }
                ?.removePrefix("topActivity={")?.removeSuffix("}")
            activity?.let(::flatten) == focused
        } ?: return null
        val colors = taskColors.findAll(task).associate { match ->
            match.groupValues[1] to match.groupValues[2].toLong(16).toInt().takeIf { it ushr 24 == 255 }
        }
        val background = colors["colorBackground"]
        val primary = colors["colorPrimary"]
        return if (background != null || primary != null) HostTheme.Palette(background, primary) else null
    }

    /**
     * 从 dumpsys 输出判断 [pkg] 的深浅色。只在焦点窗口属于 [pkg] 时给结果。
     * 取顶边从 0 开始的外观区域（状态栏所在），有 LIGHT_STATUS_BARS 就是浅色应用，没有就是深色。
     * 导航栏外观不用：键盘弹出时导航栏归输入法管。
     */
    internal fun parse(dump: String, pkg: String): Boolean? {
        if (focusedRegex.find(dump)?.groupValues?.get(1)?.substringBefore('/') != pkg) return null
        val region =
            regionRegex.findAll(dump).firstOrNull { it.groupValues[3].toIntOrNull() == 0 }
                ?: return null
        val flags = region.groupValues[1].split(' ', '|').filter { it.isNotBlank() }
        return "LIGHT_STATUS_BARS" !in flags
    }
}
