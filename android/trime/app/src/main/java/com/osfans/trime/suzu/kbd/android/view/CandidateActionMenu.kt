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
import com.osfans.trime.suzu.kbd.readWeirdWords
import com.osfans.trime.suzu.kbd.setWeirdWord

internal class CandidateActionMenu(
    private val context: Context,
    private val deleteCandidate: (Int) -> Unit,
) {
    private val menu = KeyboardPopupMenu(context)

    fun show(index: Int, text: String, comment: String, anchor: View, dark: Boolean) {
        dismiss()
        InputFeedbackManager.keyPressVibrate(anchor, longPress = true)
        val title = buildSpannedString { bold { append(text) } }
        val entries = mutableListOf(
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
