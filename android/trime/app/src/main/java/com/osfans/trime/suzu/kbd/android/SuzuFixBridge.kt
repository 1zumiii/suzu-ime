// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import com.osfans.trime.suzu.SuzuFix
import com.osfans.trime.suzu.SuzuPredict
import com.osfans.trime.suzu.kbd.EditorSpec
import com.osfans.trime.suzu.kbd.SessionObserver

object SuzuFixBridge : SessionObserver {
    override fun onStartInput(editor: EditorSpec) {
        SuzuFix.reset(editor.isRestricted)
        SuzuPredict.reset(editor.isRestricted)
    }

    override fun onSelection(newStart: Int, newEnd: Int, composing: Boolean, jumped: Boolean) {
        SuzuFix.onSelection(newStart, newEnd, composing, jumped)
        SuzuPredict.onSelection(newStart, newEnd, composing, jumped)
    }

    override fun onCandidates(available: Boolean) {
        if (available) {
            SuzuFix.onTyping()
            SuzuPredict.onTyping()
        }
    }

    override fun onCommitted(text: String) {
        SuzuFix.onCommit(text)
        SuzuPredict.onCommit(text)
    }

    override fun onFinishInputView() {
        SuzuFix.clear()
        SuzuPredict.clear()
    }
}
