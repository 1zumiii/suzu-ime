// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import android.graphics.Rect
import android.view.KeyEvent
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.ImageCaps
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.ime.keyboard.InputFeedbackManager
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.KeyHost
import com.osfans.trime.ime.keyboard.KeyMetrics
import com.osfans.trime.ime.keyboard.KeySpec
import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.ime.keyboard.Nav
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.KeyboardTheme
import splitties.dimensions.dp

class ControllerKeyHost(
    private val context: Context,
    private val theme: Theme,
    private val prefs: AppPrefs,
    private val actions: () -> KeyboardActions,
    private val keyStateProvider: () -> KeyState,
    private val preeditProvider: () -> String,
    private val preview: KeyPreview,
) : KeyHost {
    private val keyLooks = KeyboardKeyLooks()
    override val palette get() = keyLooks
    override var imageCaps: ImageCaps? = null

    private var showHints: Boolean = !prefs.keyboard.hideKeyHint.getValue()
    private var showSymbols: Boolean = !prefs.keyboard.hideKeySymbol.getValue()

    override var metrics: KeyMetrics = buildMetrics()
        private set

    fun updateTheme(newTheme: KeyboardTheme) {
        keyLooks.update(newTheme)
    }

    fun updateVisual(showHints: Boolean, showSymbols: Boolean) {
        this.showHints = showHints
        this.showSymbols = showSymbols
        metrics = buildMetrics()
    }

    fun refreshMetrics() {
        metrics = buildMetrics()
    }

    override fun state(): KeyState = keyStateProvider()

    override fun composingLength(): Int = preeditProvider().count { !it.isWhitespace() }

    override fun run(command: KeyCommand) {
        actions().onKey(command)
    }

    override fun onKeyDown(spec: KeySpec) {
        val code = feedbackCode(spec.command)
        InputFeedbackManager.keyPressSound(code)
        InputFeedbackManager.keyPressSpeak(code)
    }

    override fun showPreview(viewId: Int, content: String, bounds: Rect, roots: List<String>) {
        preview.show(viewId, content, bounds, roots)
    }

    override fun dismissPreview(viewId: Int) {
        preview.dismiss(viewId)
    }

    private fun buildMetrics(): KeyMetrics {
        val style = theme.style
        return KeyMetrics(
            roundCorner = KeyboardStyle.cornerDp,
            textSp = style.keyTextSize,
            longTextSp = style.keyLongTextSize.takeIf { it > 0 } ?: style.keyTextSize,
            cornerSp = style.symbolTextSize.takeIf { it > 0 } ?: style.keyTextSize,
            horizontalGapPx = context.dp(style.horizontalGap),
            verticalGapPx = context.dp(prefs.keyboard.keyVerticalGap.getValue()),
            keyTypeface = theme.fonts.key,
            cornerTypeface = theme.fonts.symbol,
            hideCorner = !showSymbols,
            hideHint = !showHints,
            rootsStyle = prefs.keyboard.keyRoots.getValue(),
        )
    }

    companion object {
        fun feedbackCode(command: KeyCommand?): Int = when (command) {
            is KeyCommand.Char -> when (val c = command.char.lowercaseChar()) {
                in 'a'..'z' -> KeyEvent.KEYCODE_A + (c - 'a')
                in '0'..'9' -> KeyEvent.KEYCODE_0 + (c - '0')
                else -> KeyEvent.KEYCODE_UNKNOWN
            }
            is KeyCommand.Special -> when (command.nav) {
                Nav.Backspace -> KeyEvent.KEYCODE_DEL
                Nav.Return -> KeyEvent.KEYCODE_ENTER
                Nav.Space -> KeyEvent.KEYCODE_SPACE
                else -> KeyEvent.KEYCODE_UNKNOWN
            }
            else -> KeyEvent.KEYCODE_UNKNOWN
        }
    }
}
