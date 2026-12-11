// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import android.view.View
import android.widget.Toast
import androidx.core.text.bold
import androidx.core.text.buildSpannedString
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ime.keyboard.InputFeedbackManager
import com.osfans.trime.suzu.kbd.isPinned
import com.osfans.trime.suzu.kbd.readWeirdWords
import com.osfans.trime.suzu.kbd.setWeirdWord

internal class CandidateActionMenu(
    private val context: Context,
    private val deleteCandidate: (Int) -> Unit,
    private val candidateAction: (Int, String) -> Unit,
    private val rawInput: () -> String,
) {
    private val menu = KeyboardPopupMenu(context)

    fun show(index: Int, text: String, comment: String, anchor: View, dark: Boolean) {
        dismiss()
        InputFeedbackManager.keyPressVibrate(anchor, longPress = true)
        val title = buildSpannedString { bold { append(text) } }
        // 置顶、降频、隐藏只在当前拼音下生效，与桌面的快捷键（key_binder/*_cand）相同，由核心 cold_word_drop 处理
        val pinned = isPinned(DataManager.userDataDir.resolve("suzu/cold_word_drop.tsv"), text, rawInput())
        val entries = mutableListOf(
            KeyboardPopupMenu.Entry(context.getText(if (pinned) R.string.suzu_unpin_word else R.string.suzu_pin_word)) {
                candidateAction(index, "pin")
            },
            KeyboardPopupMenu.Entry(context.getText(R.string.suzu_reduce_word)) {
                candidateAction(index, "reduce")
            },
            KeyboardPopupMenu.Entry(context.getText(R.string.suzu_hide_word)) {
                candidateAction(index, "hide")
            },
            KeyboardPopupMenu.Entry(context.getText(R.string.forget_this_word)) {
                deleteCandidate(index)
            },
        )
        val file = DataManager.userDataDir.resolve("weird_words.tsv")
        val marked = text in readWeirdWords(file)
        if (marked || '◇' in comment || '◈' in comment) {
            val label = if (marked) R.string.suzu_unmark_word else R.string.suzu_mark_word
            entries += KeyboardPopupMenu.Entry(context.getText(label)) {
                if (setWeirdWord(file, text, !marked, System.currentTimeMillis() / 1000)) {
                    val message = if (marked) R.string.suzu_word_unmarked else R.string.suzu_word_marked
                    Toast.makeText(context, context.getString(message, text), Toast.LENGTH_SHORT).show()
                }
            }
        }
        menu.show(anchor = anchor, dark = dark, entries = entries, title = title)
    }

    fun dismiss() {
        menu.dismiss()
    }
}
