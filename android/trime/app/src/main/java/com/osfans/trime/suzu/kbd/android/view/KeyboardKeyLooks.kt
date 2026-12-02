// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.graphics.drawable.GradientDrawable
import com.osfans.trime.ime.keyboard.KeyLook
import com.osfans.trime.ime.keyboard.KeyLooks
import com.osfans.trime.ime.keyboard.KeySpec
import com.osfans.trime.ime.keyboard.Tone
import com.osfans.trime.suzu.kbd.BuiltinThemes
import com.osfans.trime.suzu.kbd.KeyboardTheme

class KeyboardKeyLooks(
    initialTheme: KeyboardTheme = BuiltinThemes.light,
) : KeyLooks {
    private data class LookKey(
        val tone: Tone,
        val functional: Boolean,
        val pressed: Boolean,
        val on: Boolean,
    )

    private var theme: KeyboardTheme = initialTheme
    private val cache = HashMap<LookKey, KeyLook>()

    fun update(newTheme: KeyboardTheme) {
        theme = newTheme
        cache.clear()
    }

    override fun lookFor(spec: KeySpec, pressed: Boolean, on: Boolean): KeyLook =
        cache.getOrPut(LookKey(spec.tone, spec.functional, pressed, on)) {
            val colors = theme.resolveKey(spec.tone, spec.functional, pressed, on)
            val drawable = GradientDrawable().apply { setColor(colors.back) }
            KeyLook(drawable, colors.text, colors.symbol)
        }
}
