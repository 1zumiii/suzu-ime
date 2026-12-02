// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.SymbolGroup

sealed interface Panel {
    data object None : Panel
    data class Symbols(val group: SymbolGroup) : Panel
    data class Clipboard(val tab: Int = 0) : Panel
    data class Segments(val text: String) : Panel
    data object Switches : Panel
    data object Editor : Panel
    data object Candidates : Panel
}
