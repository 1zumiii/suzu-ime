/* SPDX-License-Identifier: GPL-3.0-or-later */

package com.osfans.trime.data.theme

import androidx.core.graphics.ColorUtils
import com.osfans.trime.suzu.HostTheme
import kotlin.math.hypot

internal object HostTint {
    fun apply(scheme: ColorScheme, sample: HostTheme.Tint): ColorScheme {
        val lab = DoubleArray(3)
        ColorUtils.colorToLAB(sample.color, lab)
        val chroma = hypot(lab[1], lab[2])
        val scale = if (chroma > 24.0) 24.0 / chroma else 1.0
        val tint = ColorUtils.LABToColor(lab[0], lab[1] * scale, lab[2] * scale)
        val colors = scheme.toMutableMap()

        fun blend(surface: String, strength: Float, vararg foregrounds: String) {
            val base = scheme[surface]?.let(android.graphics.Color::parseColor) ?: return
            var amount = strength * sample.strength
            repeat(5) {
                val mixed = ColorUtils.blendARGB(base, tint, amount)
                if (foregrounds.all { key ->
                    val foreground = scheme[key]?.let(android.graphics.Color::parseColor) ?: return@all true
                    ColorUtils.calculateContrast(foreground, mixed) >= 4.5
                }) {
                    colors[surface] = "#%08X".format(mixed)
                    return
                }
                amount *= 0.5f
            }
        }

        blend("keyboard_back_color", 1f, "key_text_color", "key_symbol_color", "off_key_text_color")
        blend("back_color", 0.65f, "candidate_text_color", "label_color")
        colors["back_color"]?.let { colors["candidate_separator_color"] = it }
        return colors
    }
}
