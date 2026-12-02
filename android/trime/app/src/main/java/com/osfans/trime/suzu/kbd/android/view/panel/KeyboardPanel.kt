// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.view.View
import com.osfans.trime.ime.keyboard.KeyState

internal interface KeyboardPanel {
    val view: View
    val title: String get() = ""
    val barView: View? get() = null
    val showTitle: Boolean get() = true
    val animated: Boolean get() = true
    fun onOpen() {}
    fun onClose() {}
    fun refreshColors()
    fun applyKeys(state: KeyState) {}
}
