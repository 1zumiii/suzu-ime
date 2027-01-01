// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

/** 输入会话在主线程发出的事件。 */
interface SessionObserver {
    fun onStartInput(editor: EditorSpec) {}
    fun onSelection(newStart: Int, newEnd: Int, composing: Boolean, jumped: Boolean) {}
    fun onCandidates(available: Boolean) {}
    fun onCommitted(text: String) {}
    fun onFinishInputView() {}

    /** 有会改动文字的按键 */
    fun onKey() {}

    /** 正在预览的文字已不在光标处：应用清空了输入框（如点了发送），或用户把光标点到了别处 */
    fun onPreviewLost() {}

    companion object {
        val NoOp = object : SessionObserver {}
    }
}
