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
    fun endPreview()

    fun selectCandidate(index: Int)
    fun deleteCandidate(index: Int)

    fun commitText(text: String)

    fun replaceBeforeCursor(n: Int, text: String): Boolean

    fun replaceRange(start: Int, end: Int, text: String): Boolean

    /** 点预编辑栏移动光标 */
    fun moveCompositionCursor(position: Int)

    /** 工具栏 AI 开关：返回切换后的目标值 */
    fun toggleAiRerank(): Boolean

    /** 待机时立即加载模型 */
    fun loadAi()
}
