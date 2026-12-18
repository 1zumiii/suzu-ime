/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.kbd.android.view

import android.view.WindowInsets
import androidx.core.view.WindowInsetsCompat
import kotlin.math.max

/**
 * 键盘画到导航栏后面时，底部要让出的高度（像素）。
 *
 * 先用系统实际预留的导航栏与强制手势区：全面屏手势下它只有手势条那么高。
 * 两者都报 0 时才退回到导航栏框架高度（约 48dp），否则手势模式下会多出一排按键高的留白。
 */
internal fun keyboardNavBarInset(
    windowInsets: WindowInsets,
    ignoreGestureInsets: Boolean,
    navBarFrameHeight: () -> Int,
): Int {
    val insets = WindowInsetsCompat.toWindowInsetsCompat(windowInsets)
    val navBars = insets.getInsets(WindowInsetsCompat.Type.navigationBars()).bottom
    val mandatory = insets.getInsets(WindowInsetsCompat.Type.mandatorySystemGestures()).bottom
    val gestures = insets.getInsets(WindowInsetsCompat.Type.systemGestures()).bottom
    if (ignoreGestureInsets) return if (max(gestures, mandatory) > 0) 0 else navBars
    val reserved = max(navBars, mandatory)
    return when {
        reserved > 0 -> reserved
        gestures > 0 -> max(gestures, navBarFrameHeight())
        else -> 0
    }
}
