// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.StateFlow

data class Candidate(val text: String, val comment: String? = null)

data class Composition(
    val text: String = "",
    val cursor: Int = 0,
    val selStart: Int = 0,
    val selEnd: Int = 0,
)

enum class OutOfBand { SchemaChanged, Deployed }

data class EngineSnapshot(
    val preedit: String = "",
    val cursor: Int = 0,
    val candidates: List<Candidate> = emptyList(),
    val pageIndex: Int = 0,
    val isLastPage: Boolean = true,
    val asciiMode: Boolean = false,
    val rawInput: String = "",
    val composition: Composition = Composition(),
    val highlighted: Int = 0,
    val total: Int = -1,
    val options: Map<String, Boolean> = emptyMap(),
    val isComposing: Boolean = preedit.isNotEmpty() || composition.text.isNotEmpty(),
)

data class EngineResult(
    val handled: Boolean,
    val commits: List<String> = emptyList(),
)

/** Rime 与 AI 都在它后面。挂起函数在引擎线程执行 */
interface EngineGateway {
    val snapshot: StateFlow<EngineSnapshot>
    val outOfBand: Flow<OutOfBand>
    suspend fun processKey(keyval: Int, modifiers: Int = 0): EngineResult
    suspend fun simulateSequence(sequence: String): EngineResult
    suspend fun selectCandidate(index: Int): EngineResult
    suspend fun deleteCandidate(index: Int): EngineResult
    suspend fun changePage(backward: Boolean): EngineResult
    suspend fun moveCursor(position: Int)
    suspend fun clearComposition()
    suspend fun commitComposition(): EngineResult
    suspend fun setOption(name: String, value: Boolean)
    /** 上文已改变且非空时返回 true。 */
    suspend fun setContext(textBeforeCursor: String): Boolean

    /** 读取运行选项的当前值，结果并入 snapshot.options。工具栏建好后调用一次 */
    suspend fun readOptions(names: Set<String>)

    /** 重新读取 asciiMode，组字和候选保持不变 */
    suspend fun refresh()
}
