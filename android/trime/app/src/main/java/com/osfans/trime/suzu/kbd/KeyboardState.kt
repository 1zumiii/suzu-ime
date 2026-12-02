// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.KeyState
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.ime.keyboard.ShiftState

data class KeyboardState(
    val pageId: String = Pages.DEFAULT,
    val shift: ShiftState = ShiftState.Off,
    val asciiMode: Boolean = false,
    val composing: Boolean = false,
    val enterLabel: String = "",
    val showHints: Boolean = true,
    val showSymbols: Boolean = true,
    val panel: Panel = Panel.None,
) {
    /** 交给 KeySpec.displayLabel 等旧函数使用 */
    fun keyState() = KeyState(asciiMode, composing, shift.isActive, enterLabel)
}
