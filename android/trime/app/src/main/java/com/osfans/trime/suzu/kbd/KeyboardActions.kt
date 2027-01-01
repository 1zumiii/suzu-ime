// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.KeyCommand

interface KeyboardActions {
    fun onKey(command: KeyCommand)

    fun showPanel(panel: Panel)
    fun closePanel()
    fun cycleColorMode()

    suspend fun loadCandidates(start: Int, limit: Int): List<Candidate>
    fun loadSwitches(onLoaded: (List<SchemaSwitch>, Map<String, Boolean>) -> Unit)
    fun applySwitch(changes: Map<String, Boolean>)
    fun previewComposing(text: String)
    fun commitPreview(text: String)
    fun endPreview()

    fun selectCandidate(index: Int)
    fun deleteCandidate(index: Int)
    /** pin（置顶，已置顶时取消）、hide（隐藏）、reduce（降频） */
    fun candidateAction(index: Int, action: String)

    fun commitText(text: String)

    fun replaceBeforeCursor(n: Int, text: String): Boolean

    fun replaceAroundCursor(before: Int, after: Int, text: String): Boolean

    /** 点预编辑栏移动光标 */
    fun moveCompositionCursor(position: Int)

    /** 应用 AI 徽标的启停目标。待机时再次开启会立即加载模型。 */
    fun setAiRerankEnabled(enabled: Boolean)
}
