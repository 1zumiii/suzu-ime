/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import android.util.Log
import rikka.shizuku.Shizuku

/**
 * 经 Shizuku 以 shell 身份读 WindowManager 记录的宿主状态栏外观，判断当前应用是深色还是浅色。
 * 输入框字色（TextAppearanceInfo）取不到时用它，WebView、Flutter、自绘输入框的应用也有这个信号。
 * 只读 `dumpsys window displays` 里的焦点窗口和状态栏外观区域，不读应用的内容，不截屏。
 * Shizuku 没在运行或没授权时什么都不做，也不弹授权。
 */
object HostAppearance {
    private const val TAG = "SuzuColor"
    private const val COMMAND =
        "dumpsys window displays | grep -E 'Display: mDisplayId=|DisplayFrames w=|mFocusedWindow=|mTopFullscreenOpaqueWindowState=|AppearanceRegion\\{'"

    private val calls = BoundedCalls("SuzuHostAppearance")

    internal suspend fun query(pkg: String): Boolean? =
        calls.run(2000) { track ->
            val method = Shizuku::class.java.getDeclaredMethod(
                "newProcess", Array<String>::class.java, Array<String>::class.java, String::class.java,
            )
            method.isAccessible = true
            val proc = method.invoke(null, arrayOf("sh", "-c", COMMAND), null, null) as Process
            track(proc)
            val out = proc.inputStream.bufferedReader().use { it.readText() }
            if (proc.waitFor() == 0) parse(out, pkg) else null
        }?.onFailure { Log.w(TAG, "读取宿主窗口外观失败：${it.message}") }?.getOrNull()

    private val displayHeader = Regex("""(?m)^[ \t]*Display: mDisplayId=\d+.*$""")
    private val displaySize = Regex("""DisplayFrames w=(\d+) h=(\d+)""")
    private val focusedWindow = Regex("""mFocusedWindow=Window\{(\S+) u\d+ ([^/\s}]+)""")
    private val topOpaqueWindow = Regex("""mTopFullscreenOpaqueWindowState=Window\{(\S+) """)
    private val appearanceRegion = Regex("""AppearanceRegion\{([^}]*?)\s*bounds=\[(-?\d+),(-?\d+)]\[(-?\d+),(-?\d+)]""")

    /**
     * 只使用焦点应用所在显示屏的状态栏外观。分屏或浮窗里，状态栏有时仍只有
     * 一个区域，只有焦点窗口本身提供全屏背景，或该区域覆盖整屏时才采用。
     */
    internal fun parse(dump: String, pkg: String): Boolean? {
        val display = displayHeader.split(dump).drop(1).singleOrNull {
            focusedWindow.find(it)?.groupValues?.get(2) == pkg
        } ?: return null
        val focused = focusedWindow.find(display) ?: return null
        val region = appearanceRegion.findAll(display).distinctBy { it.value }.singleOrNull() ?: return null
        val (appearance, left, top, right, bottom) = region.destructured
        if (top != "0") return null
        val opaque = topOpaqueWindow.find(display)?.groupValues?.get(1)
        if (opaque != null) {
            if (opaque != focused.groupValues[1]) return null
        } else {
            val (width, height) = displaySize.find(display)?.destructured ?: return null
            if (left != "0" || right != width || bottom != height) return null
        }
        val flags = appearance.split(' ', '|')
        return "LIGHT_STATUS_BARS" !in flags
    }
}
