/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.keyboard

import android.graphics.Rect
import android.graphics.Typeface
import android.graphics.drawable.Drawable
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.KeyRootsStyle
import com.osfans.trime.data.theme.ColorManager
import com.osfans.trime.data.theme.ImageCaps

interface KeyLooks {
    fun lookFor(spec: KeySpec, pressed: Boolean, on: Boolean): KeyLook
}

/** 按键视图依赖的全部外部能力，按键本身不接触 Rime 和窗口 */
interface KeyHost {
    val palette: KeyLooks
    val metrics: KeyMetrics

    /** 背景图只透过按键显示时用它画，null 是没有 */
    val imageCaps: ImageCaps? get() = null

    fun state(): KeyState

    fun composingLength(): Int

    fun run(command: KeyCommand)

    fun onKeyDown(spec: KeySpec)

    /** [roots] 不为空时列在 [content] 下面 */
    fun showPreview(viewId: Int, content: String, bounds: Rect, roots: List<String> = emptyList())

    fun dismissPreview(viewId: Int)
}

class KeyMetrics(
    val roundCorner: Float,
    val textSp: Float,
    val longTextSp: Float,
    val cornerSp: Float,
    val horizontalGapPx: Int,
    val verticalGapPx: Int,
    val keyTypeface: Typeface,
    val cornerTypeface: Typeface,
    val hideCorner: Boolean,
    val hideHint: Boolean,
    val rootsStyle: KeyRootsStyle = KeyRootsStyle.LETTER,
)

class KeyLook(val background: Drawable?, val text: Int, val corner: Int)

/** 按键配色，按颜色名取自当前的配色方案（BuiltinTheme 内置浅色和深色两套） */
class KeyPalette : KeyLooks {
    private fun color(name: String?, fallback: () -> Int): Int =
        name?.let { runCatching { ColorManager.getColor(it) }.getOrNull() } ?: fallback()

    private fun drawable(name: String?): Drawable? = name?.let { ColorManager.getDrawable(it) }

    private data class LookKey(val back: String?, val text: String?, val functional: Boolean, val pressed: Boolean, val on: Boolean)

    // 每次重绘都要取配色，ColorManager 每次返回新的 Drawable；按主题和配色方案代号缓存，换主题或方案时清空。
    // 同一个 Drawable 会被多个按键共用，KeyCapView 在绘制前设置圆角和边界，绘制都在主线程，互不影响
    private val looks = HashMap<LookKey, KeyLook>()
    private var generation = -1L
    private var scope: Any? = null

    override fun lookFor(spec: KeySpec, pressed: Boolean, on: Boolean): KeyLook {
        val gen = ColorManager.colorGeneration
        val current = ColorManager.currentScope()
        if (gen != generation || current !== scope) {
            looks.clear()
            generation = gen
            scope = current
        }
        return looks.getOrPut(LookKey(spec.tone.back, spec.tone.text, spec.functional, pressed, on)) {
            resolve(spec, pressed, on)
        }
    }

    private fun resolve(spec: KeySpec, pressed: Boolean, on: Boolean): KeyLook {
        val baseBack = drawable(spec.tone.back) ?: drawable("key_back_color")
        val pressedBack = drawable("hilited_key_back_color")
        val baseText = color(spec.tone.text) { ColorManager.getColor("key_text_color") }
        val pressedText = color("hilited_key_text_color") { baseText }
        val baseCorner = color("key_symbol_color") { baseText }
        val pressedCorner = color("hilited_key_symbol_color") { baseCorner }
        return when {
            on -> if (pressed) {
                KeyLook(drawable("hilited_on_key_back_color") ?: pressedBack, color("hilited_on_key_text_color") { pressedText }, color("hilited_on_key_symbol_color") { pressedCorner })
            } else {
                KeyLook(drawable("on_key_back_color") ?: baseBack, color("on_key_text_color") { baseText }, color("on_key_symbol_color") { baseCorner })
            }
            spec.functional -> if (pressed) {
                KeyLook(drawable("hilited_off_key_back_color") ?: pressedBack, color("hilited_off_key_text_color") { pressedText }, color("hilited_off_key_symbol_color") { pressedCorner })
            } else {
                KeyLook(
                    if (spec.tone.back != null) baseBack else drawable("off_key_back_color") ?: baseBack,
                    color(spec.tone.text) { color("off_key_text_color") { baseText } },
                    color("off_key_symbol_color") { baseCorner },
                )
            }
            pressed -> KeyLook(pressedBack, pressedText, pressedCorner)
            else -> KeyLook(baseBack, baseText, baseCorner)
        }
    }
}
