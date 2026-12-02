// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import com.osfans.trime.core.RimeMessage
import com.osfans.trime.suzu.kbd.Candidate
import com.osfans.trime.suzu.kbd.Composition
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
        var composition = previous.composition
        var candidates = previous.candidates
        var pageIndex = previous.pageIndex
        var isLastPage = previous.isLastPage
        var highlighted = previous.highlighted
        var total = previous.total
        var asciiMode = previous.asciiMode
        var isComposing = previous.isComposing
        var options: MutableMap<String, Boolean>? = null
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
                    val comp = message.data
                    cursor = comp.cursorPos
                    composition = Composition(
                        text = comp.preedit ?: "",
                        cursor = comp.cursorPos,
                        selStart = comp.selStart,
                        selEnd = comp.selEnd,
                    )
                }
                is RimeMessage.PagedCandidatesMessage -> {
                    val paged = message.data
                    candidates = paged.candidates.map { Candidate(it.text, it.comment.ifEmpty { null }) }
                    pageIndex = if (paged.hasPrevPage) 1 else 0
                    isLastPage = !paged.hasNextPage
                    highlighted = paged.highlighted
                    total = -1
                }
                is RimeMessage.BulkCandidatesMessage -> {
                    val bulk = message.data
                    candidates = bulk.candidates.map { Candidate(it.text, it.comment.ifEmpty { null }) }
                    pageIndex = 0
                    highlighted = bulk.highlighted
                    total = bulk.total
                    isLastPage = when {
                        bulk.candidates.isEmpty() -> true
                        bulk.total >= 0 -> bulk.candidates.size >= bulk.total
                        else -> false
                    }
                }
                is RimeMessage.StatusMessage -> {
                    asciiMode = message.data.isAsciiMode
                    isComposing = message.data.isComposing
                }
                is RimeMessage.OptionMessage -> {
                    val map = options ?: previous.options.toMutableMap().also { options = it }
                    map[message.data.option] = message.data.value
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
            composition = composition,
            highlighted = highlighted,
            total = total,
            options = options?.toMap() ?: previous.options,
            isComposing = isComposing,
        )
        return snapshot to EngineResult(handled = handled, commits = commits)
    }
}
