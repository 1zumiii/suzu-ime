// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.data.theme.ColorKey
import com.osfans.trime.data.theme.ColorScheme
import com.osfans.trime.data.theme.ColorTable
import com.osfans.trime.ime.keyboard.Tone

data class KeyColors(val back: Int, val text: Int, val symbol: Int)

data class ThemeMetrics(
    val roundCornerDp: Float,
    val keyTextSp: Float,
    val keyLongTextSp: Float,
    val symbolTextSp: Float,
    val horizontalGapDp: Int,
)

class KeyboardTheme(
    val dark: Boolean,
    val keyboardBack: Int,
    val candidateText: Int,
    val candidateComment: Int,
    val metrics: ThemeMetrics,
    private val scheme: Map<String, Int>, // 已解析回退规则的颜色名到颜色值
) {
    private fun color(name: String?, fallback: () -> Int): Int =
        name?.let { scheme[it] } ?: fallback()

    fun resolveKey(tone: Tone, functional: Boolean, pressed: Boolean, on: Boolean): KeyColors {
        val baseBack = color(tone.back) { scheme.getValue("key_back_color") }
        val pressedBack = color("hilited_key_back_color") { baseBack }
        val baseText = color(tone.text) { scheme.getValue("key_text_color") }
        val pressedText = color("hilited_key_text_color") { baseText }
        val baseCorner = color("key_symbol_color") { baseText }
        val pressedCorner = color("hilited_key_symbol_color") { baseCorner }
        return when {
            on -> if (pressed) {
                KeyColors(
                    back = color("hilited_on_key_back_color") { pressedBack },
                    text = color("hilited_on_key_text_color") { pressedText },
                    symbol = color("hilited_on_key_symbol_color") { pressedCorner },
                )
            } else {
                KeyColors(
                    back = color("on_key_back_color") { baseBack },
                    text = color("on_key_text_color") { baseText },
                    symbol = color("on_key_symbol_color") { baseCorner },
                )
            }
            functional -> if (pressed) {
                KeyColors(
                    back = color("hilited_off_key_back_color") { pressedBack },
                    text = color("hilited_off_key_text_color") { pressedText },
                    symbol = color("hilited_off_key_symbol_color") { pressedCorner },
                )
            } else {
                KeyColors(
                    back = if (tone.back != null) baseBack else color("off_key_back_color") { baseBack },
                    text = color(tone.text) { color("off_key_text_color") { baseText } },
                    symbol = color("off_key_symbol_color") { baseCorner },
                )
            }
            pressed -> KeyColors(pressedBack, pressedText, pressedCorner)
            else -> KeyColors(baseBack, baseText, baseCorner)
        }
    }
}

object BuiltinThemes {
    val light: KeyboardTheme by lazy { of(dark = false, keyBackground = true) }
    val dark: KeyboardTheme by lazy { of(dark = true, keyBackground = true) }

    fun scheme(dark: Boolean, keyBackground: Boolean = true): ColorScheme {
        val theme = BuiltinTheme.theme
        val schemeName = if (dark) BuiltinTheme.DARK_SCHEME else BuiltinTheme.LIGHT_SCHEME
        val baseScheme = theme.presetColorSchemes.getValue(schemeName)
        return if (keyBackground) {
            baseScheme + BuiltinTheme.keyBackgroundOverlay(dark)
        } else {
            baseScheme
        }
    }

    fun of(dark: Boolean, keyBackground: Boolean = true): KeyboardTheme {
        val theme = BuiltinTheme.theme
        val activeScheme = scheme(dark = dark, keyBackground = keyBackground)

        val resolved = LinkedHashMap<String, Int>()
        val allKeys = LinkedHashSet<String>().apply {
            ColorKey.entries.forEach { add(it.key) }
            addAll(activeScheme.keys)
        }
        for (key in allKeys) {
            val raw = ColorTable.resolveRaw(key, activeScheme, theme.fallbackColors) ?: continue
            parseColorIntOrNull(raw)?.let { resolved[key] = it }
        }

        val style = theme.style
        val metrics = ThemeMetrics(
            roundCornerDp = style.roundCorner,
            keyTextSp = style.keyTextSize,
            keyLongTextSp = style.keyLongTextSize.takeIf { it > 0f } ?: style.keyTextSize,
            symbolTextSp = style.symbolTextSize.takeIf { it > 0f } ?: style.keyTextSize,
            horizontalGapDp = style.horizontalGap,
        )

        return KeyboardTheme(
            dark = dark,
            keyboardBack = resolved.getValue("keyboard_back_color"),
            candidateText = resolved.getValue("candidate_text_color"),
            candidateComment = resolved.getValue("comment_text_color"),
            metrics = metrics,
            scheme = resolved,
        )
    }

    internal fun parseColorIntOrNull(raw: String): Int? {
        val trimmed = raw.trim()
        val hex = when {
            trimmed.startsWith("#") -> trimmed.substring(1)
            trimmed.startsWith("0x", ignoreCase = true) -> trimmed.substring(2)
            else -> return null
        }
        val normalized = when (hex.length) {
            1, 2 -> "%02x000000".format(hex.toLongOrNull(16) ?: return null)
            in 3..5 -> "ff%06x".format(hex.toLongOrNull(16) ?: return null)
            6 -> "ff$hex"
            7 -> "0$hex"
            8 -> hex
            else -> return null
        }
        return normalized.toLongOrNull(16)?.toInt()
    }
}
