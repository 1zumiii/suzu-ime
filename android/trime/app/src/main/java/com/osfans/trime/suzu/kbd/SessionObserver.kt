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

    companion object {
        val NoOp = object : SessionObserver {}
    }
}
