// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import com.osfans.trime.core.RimeMessage
import com.osfans.trime.suzu.kbd.Candidate
import com.osfans.trime.suzu.kbd.EngineResult
import com.osfans.trime.suzu.kbd.EngineSnapshot

object RimeOutput {
    fun map(
        previous: EngineSnapshot,
        handled: Boolean,
        messages: List<RimeMessage<*>>,
        rawInput: String,
    ): Pair<EngineSnapshot, EngineResult> {
        var preedit = previous.preedit
        var cursor = previous.cursor
        var candidates = previous.candidates
        var pageIndex = previous.pageIndex
        var isLastPage = previous.isLastPage
        var asciiMode = previous.asciiMode
        val commits = mutableListOf<String>()

        for (message in messages) {
            when (message) {
                is RimeMessage.CommitTextMessage -> {
                    val text = message.data.text
                    if (!text.isNullOrEmpty()) {
                        commits += text
                    }
                }
                is RimeMessage.InlinePreeditMessage -> {
                    preedit = message.data
                }
                is RimeMessage.CompositionMessage -> {
                    cursor = message.data.cursorPos
                }
                is RimeMessage.PagedCandidatesMessage -> {
                    val paged = message.data
                    candidates = paged.candidates.map { Candidate(it.text, it.comment.ifEmpty { null }) }
                    pageIndex = if (paged.hasPrevPage) 1 else 0
                    isLastPage = !paged.hasNextPage
                }
                is RimeMessage.BulkCandidatesMessage -> {
                    val bulk = message.data
                    candidates = bulk.candidates.map { Candidate(it.text, it.comment.ifEmpty { null }) }
                    pageIndex = 0
                    isLastPage = when {
                        bulk.candidates.isEmpty() -> true
                        bulk.total >= 0 -> bulk.candidates.size >= bulk.total
                        else -> false
                    }
                }
                is RimeMessage.StatusMessage -> {
                    asciiMode = message.data.isAsciiMode
                }
                is RimeMessage.OptionMessage -> {
                    if (message.data.option == "ascii_mode") {
                        asciiMode = message.data.value
                    }
                }
                is RimeMessage.KeyMessage -> Unit
                else -> Unit
            }
        }

        val snapshot = EngineSnapshot(
            preedit = preedit,
            cursor = cursor,
            candidates = candidates,
            pageIndex = pageIndex,
            isLastPage = isLastPage,
            asciiMode = asciiMode,
            rawInput = rawInput,
        )
        return snapshot to EngineResult(handled = handled, commits = commits)
    }
}
