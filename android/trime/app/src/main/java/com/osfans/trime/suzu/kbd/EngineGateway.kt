// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import kotlinx.coroutines.flow.StateFlow

data class Candidate(val text: String, val comment: String? = null)

data class EngineSnapshot(
    val preedit: String = "",
    val cursor: Int = 0,
    val candidates: List<Candidate> = emptyList(),
    val pageIndex: Int = 0,
    val isLastPage: Boolean = true,
    val asciiMode: Boolean = false,
    val rawInput: String = "",
)

data class EngineResult(
    val handled: Boolean,
    val commits: List<String> = emptyList(),
)

/** Rime 与 AI 都在它后面。挂起函数在引擎线程执行 */
interface EngineGateway {
    val snapshot: StateFlow<EngineSnapshot>
    suspend fun processKey(keyval: Int, modifiers: Int = 0): EngineResult
    suspend fun simulateSequence(sequence: String): EngineResult
    suspend fun selectCandidate(index: Int): EngineResult
    suspend fun changePage(backward: Boolean): EngineResult
    suspend fun moveCursor(position: Int)
    suspend fun clearComposition()
    suspend fun commitComposition(): EngineResult
    suspend fun setOption(name: String, value: Boolean)
    suspend fun setContext(textBeforeCursor: String)
}
