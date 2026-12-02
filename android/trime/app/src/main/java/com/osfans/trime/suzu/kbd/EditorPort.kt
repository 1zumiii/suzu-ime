// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

/** InputConnection 的最小封装，新键盘只通过它改宿主文本 */
interface EditorPort {
    fun commitText(text: String)
    /** Replaces an active selection using the host's composing-text behavior. */
    fun setComposingText(text: String)
    fun finishComposing()
    fun hasSelection(): Boolean
    fun sendKey(keyCode: Int, metaState: Int = 0)
    fun performEditorAction(action: Int)
    fun performContextMenuAction(id: Int): Boolean
    fun replaceBeforeCursor(n: Int, text: String): Boolean
    fun replaceRange(start: Int, end: Int, text: String): Boolean

    /** 受限输入框禁止调用 */
    fun textBeforeCursor(maxChars: Int): String?
}
