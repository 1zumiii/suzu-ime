// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import com.osfans.trime.core.RimeApi
import com.osfans.trime.core.RimeConfig
import com.osfans.trime.core.RimeMessage
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.ime.keyboard.T9
import com.osfans.trime.suzu.SuzuAppContext
import com.osfans.trime.suzu.kbd.Candidate
import com.osfans.trime.suzu.kbd.EngineGateway
import com.osfans.trime.suzu.kbd.EngineResult
import com.osfans.trime.suzu.kbd.EngineSnapshot
import com.osfans.trime.suzu.kbd.OutOfBand
import com.osfans.trime.suzu.kbd.SchemaSwitch
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.flow

class RimeEngineGateway(
    private val rime: RimeSession,
    private val savedSwitchNames: () -> Set<String> = {
        RimeConfig.openConfig("default").use { it.getList("switcher/save_options", RimeConfig::getString).toSet() }
    },
    private val saveSwitchValues: (Map<String, Boolean>) -> Unit = { values ->
        RimeConfig.openUserConfig("user").use { config ->
            values.forEach { (name, value) -> config.setBool("var/option/$name", value) }
        }
    },
) : EngineGateway {
    private val _snapshot = MutableStateFlow(EngineSnapshot())
    override val snapshot: StateFlow<EngineSnapshot> = _snapshot.asStateFlow()

    override val outOfBand: Flow<OutOfBand> = flow {
        val messages = rime.runOnReady { messageFlow }
        messages.collect { message ->
            when (message) {
                is RimeMessage.SchemaMessage -> emit(OutOfBand.SchemaChanged)
                is RimeMessage.DeployMessage -> {
                    if (message.data == RimeMessage.DeployMessage.State.Success) {
                        emit(OutOfBand.Deployed)
                    }
                }
                else -> Unit
            }
        }
    }

    override suspend fun processKey(keyval: Int, modifiers: Int): EngineResult =
        runCaptured { processKey(keyval, modifiers.toUInt()) }

    override suspend fun simulateSequence(sequence: String): EngineResult =
        runCaptured { simulateKeySequence(sequence) }

    override suspend fun selectCandidate(index: Int): EngineResult =
        runCaptured { selectCandidate(index, global = true) }

    override suspend fun deleteCandidate(index: Int): EngineResult =
        runCaptured { deleteCandidate(index, global = true) }

    override suspend fun candidateAction(index: Int, action: String): EngineResult =
        runCaptured { candidateAction(index, action) }

    override suspend fun candidatesRange(start: Int, limit: Int): List<Candidate> =
        rime.runOnReady {
            // 九键下候选的拼音注释只给编码栏用（见 T9Display），展开的候选面板里也不显示
            val hidePinyin = Pages.t9Enabled
            getCandidates(start, limit).map { Candidate(it.text, it.comment?.takeUnless { c -> hidePinyin && T9.isPinyin(c) }) }
        }

    override suspend fun schemaSwitches(): List<SchemaSwitch> =
        rime.runOnReady { currentSchema().switches.map { SchemaSwitch(it.name, it.states, it.options) } }

    override suspend fun applySwitch(changes: Map<String, Boolean>) {
        runCaptured {
            val saved = savedSwitchNames()
            changes.forEach { (name, value) -> setRuntimeOption(name, value) }
            val valuesToSave = changes.filterKeys { it in saved }
            if (valuesToSave.isNotEmpty()) saveSwitchValues(valuesToSave)
            true
        }
    }

    override suspend fun changePage(backward: Boolean): EngineResult =
        runCaptured { changeCandidatePage(backward) }

    override suspend fun commitComposition(): EngineResult =
        runCaptured { commitComposition() }

    override suspend fun moveCursor(position: Int) {
        runCaptured {
            moveCursorPos(position)
            true
        }
    }

    override suspend fun clearComposition() {
        runCaptured {
            clearComposition()
            true
        }
    }

    override suspend fun setOption(name: String, value: Boolean) {
        runCaptured {
            if (name == "ai_ctx_reset" && value) {
                notifyHostEdit(3, 1)
            }
            setRuntimeOption(name, value)
            true
        }
    }

    override suspend fun setContext(textBeforeCursor: String): Boolean =
        SuzuAppContext.set(textBeforeCursor)

    override suspend fun readOptions(names: Set<String>) {
        if (names.isEmpty()) return
        val (values, messages) = rime.runOnReady {
            withMessageCapture {
                names.associateWith { name -> getRuntimeOption(name) }
            }
        }
        val prev = _snapshot.value
        val (mapped, _) = RimeOutput.map(
            previous = prev,
            handled = true,
            messages = messages,
            rawInput = prev.rawInput,
        )
        val mergedOptions = mapped.options + values
        val nextAscii = values["ascii_mode"] ?: mapped.asciiMode
        _snapshot.value = mapped.copy(
            asciiMode = nextAscii,
            options = mergedOptions,
        )
    }

    override suspend fun t9Compiled(): Boolean = rime.runOnReady {
        val schema = currentSchema().schemaId.ifEmpty { "suzu" }
        RimeConfig.openSchema(schema).use { it.getList("suzu_t9/compiled", RimeConfig::getString) }.contains("t9")
    }

    override suspend fun refresh() {
        val status = rime.runOnReady { statusCached }
        val prev = _snapshot.value
        val (nextSnapshot, _) = RimeOutput.map(
            previous = prev,
            handled = true,
            messages = listOf(RimeMessage.StatusMessage(status)),
            rawInput = prev.rawInput,
        )
        _snapshot.value = nextSnapshot
    }

    private suspend fun runCaptured(action: suspend RimeApi.() -> Boolean): EngineResult {
        val (outcome, messages) = rime.runOnReady {
            withMessageCapture {
                val handled = action()
                val raw = getRawInput()
                handled to raw
            }
        }
        val (handled, rawInput) = outcome
        val (nextSnapshot, result) = RimeOutput.map(
            previous = _snapshot.value,
            handled = handled,
            messages = messages,
            rawInput = rawInput,
        )
        _snapshot.value = nextSnapshot
        return result
    }
}
