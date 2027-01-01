// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.KeyRoots
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.StateFlow

data class Candidate(val text: String, val comment: String? = null)

data class SchemaSwitch(val name: String, val states: List<String>, val options: List<String>)

fun switchEntryLabel(
    switch: SchemaSwitch,
    settingsOnlySwitches: Set<String>,
    valueOf: (String) -> Boolean,
): String? {
    val labels = switch.states
    if (labels.size <= 1 || switch.name in settingsOnlySwitches) return null
    if (switch.name.isNotEmpty()) {
        if (labels.size != 2) return null
        val (off, on) = labels
        return if (valueOf(switch.name)) "$on → $off" else "$off → $on"
    }
    if (switch.options.size != labels.size) return null
    return labels[switch.options.indexOfFirst(valueOf).coerceAtLeast(0)]
}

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
    /** 引擎还在第一次准备词库时等它；已经好了时马上返回 */
    suspend fun awaitReady()
    suspend fun processKey(keyval: Int, modifiers: Int = 0): EngineResult
    suspend fun simulateSequence(sequence: String): EngineResult
    suspend fun selectCandidate(index: Int): EngineResult
    suspend fun deleteCandidate(index: Int): EngineResult
    /** pin（置顶，已置顶时取消）、hide（隐藏）、reduce（降频），作用在当前输入码下 */
    suspend fun candidateAction(index: Int, action: String): EngineResult
    suspend fun candidatesRange(start: Int, limit: Int): List<Candidate>
    suspend fun schemaSwitches(): List<SchemaSwitch>
    suspend fun applySwitch(changes: Map<String, Boolean>)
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

    /** 已部署的方案是否带九键标记 suzu_t9/compiled（设置页开九键后重新部署才有） */
    suspend fun t9Compiled(): Boolean = false

    /** 已部署的形码方案带的键帽字根。没用形码（含开着九键时）、方案没带时为空 */
    suspend fun keyRoots(): Map<Char, KeyRoots> = emptyMap()

    /** 用 [input] 替换整段输入码（九键拼音栏选音节）。默认实现：清空后按顺序模拟按键 */
    suspend fun replaceInput(input: String): EngineResult {
        clearComposition()
        val escaped = buildString(input.length) {
            for (ch in input) {
                when (ch) {
                    '{' -> append("{braceleft}")
                    '}' -> append("{braceright}")
                    else -> append(ch)
                }
            }
        }
        return simulateSequence(escaped)
    }
}
