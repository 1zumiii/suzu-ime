// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.KeyState

/** 渲染层收到的更新，按类型区分，便于统计副作用 */
sealed interface RenderUpdate {
    data class Palette(val colors: HostColors?, val night: Boolean) : RenderUpdate
    data class Visual(val showHints: Boolean, val showSymbols: Boolean) : RenderUpdate
    data class Page(val pageId: String) : RenderUpdate
    data class Keys(val state: KeyState) : RenderUpdate

    /** 键帽上标的字根变了 */
    data object Roots : RenderUpdate
    data class PanelChanged(val panel: Panel) : RenderUpdate
    data class Preedit(val text: String, val cursor: Int) : RenderUpdate
    data class Candidates(
        val items: List<Candidate>,
        val pageIndex: Int,
        val isLastPage: Boolean,
        val highlighted: Int = 0,
        val total: Int = -1,
    ) : RenderUpdate
    data class Composition(val composition: com.osfans.trime.suzu.kbd.Composition) : RenderUpdate
    data class Options(val options: Map<String, Boolean>) : RenderUpdate
}

interface KeyboardRenderer {
    fun create()
    fun attach()
    fun detach()
    fun apply(update: RenderUpdate)
}
