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
    /** 删掉光标前 before 个、光标后 after 个 UTF-16 单元，再在光标处写入 text（光标换词：原词跨过或紧挨光标） */
    fun replaceAroundCursor(before: Int, after: Int, text: String): Boolean

    /** 受限输入框禁止调用 */
    fun textBeforeCursor(maxChars: Int): String?
}
