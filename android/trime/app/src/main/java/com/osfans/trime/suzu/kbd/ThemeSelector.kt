// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.data.prefs.AppPrefs.Keyboard.ColorMode
import kotlin.math.pow

object ThemeSelector {
    private const val BLACK = 0xFF000000.toInt()
    private const val WHITE = 0xFFFFFFFF.toInt()

    fun isDark(mode: ColorMode, systemNight: Boolean, host: HostColors?): Boolean = when (mode) {
        ColorMode.LIGHT -> false
        ColorMode.DARK -> true
        ColorMode.FOLLOW_SYSTEM -> {
            if (host == null) {
                systemNight
            } else {
                val fromText = host.text?.let(::decideFromText)
                fromText ?: host.background?.let { luminance(it) < 0.5f } ?: systemNight
            }
        }
    }

    /** 仅凭字色判断深浅：能明确判定返回 true(深色)/false(浅色)，中间灰返回 null */
    fun decideFromText(textColor: Int): Boolean? = when {
        luminance(compositeColors(textColor, BLACK)) >= 0.65f -> true
        luminance(compositeColors(textColor, WHITE)) <= 0.18f -> false
        else -> null
    }

    /** 纯 Kotlin 实现 Porter-Duff SRC_OVER 叠加，与 ColorUtils.compositeColors 一致 */
    internal fun compositeColors(foreground: Int, background: Int): Int {
        val fgA = (foreground ushr 24) and 0xFF
        val bgA = (background ushr 24) and 0xFF
        val a = 0xFF - (((0xFF - bgA) * (0xFF - fgA)) / 0xFF)
        if (a == 0) return 0
        val r = compositeComponent((foreground ushr 16) and 0xFF, fgA, (background ushr 16) and 0xFF, bgA, a)
        val g = compositeComponent((foreground ushr 8) and 0xFF, fgA, (background ushr 8) and 0xFF, bgA, a)
        val b = compositeComponent(foreground and 0xFF, fgA, background and 0xFF, bgA, a)
        return (a shl 24) or (r shl 16) or (g shl 8) or b
    }

    private fun compositeComponent(fgC: Int, fgA: Int, bgC: Int, bgA: Int, a: Int): Int =
        ((0xFF * fgC * fgA) + (bgC * bgA * (0xFF - fgA))) / (a * 0xFF)

    /** 纯 Kotlin 实现 sRGB 相对亮度，与 android.graphics.Color.luminance 一致 */
    internal fun luminance(color: Int): Float {
        val r = eotfSrgb(((color ushr 16) and 0xFF) / 255.0)
        val g = eotfSrgb(((color ushr 8) and 0xFF) / 255.0)
        val b = eotfSrgb((color and 0xFF) / 255.0)
        return (0.2126390059 * r + 0.7151686788 * g + 0.0721923154 * b).toFloat()
    }

    private fun eotfSrgb(v: Double): Double =
        if (v <= 0.040449936) v / 12.92 else ((v + 0.055) / 1.055).pow(2.4)
}
