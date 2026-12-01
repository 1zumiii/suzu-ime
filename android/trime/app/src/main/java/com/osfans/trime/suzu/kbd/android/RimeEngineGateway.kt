// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android

import com.osfans.trime.core.RimeApi
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.suzu.SuzuAppContext
import com.osfans.trime.suzu.kbd.EngineGateway
import com.osfans.trime.suzu.kbd.EngineResult
import com.osfans.trime.suzu.kbd.EngineSnapshot
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

class RimeEngineGateway(
    private val rime: RimeSession,
) : EngineGateway {
    private val _snapshot = MutableStateFlow(EngineSnapshot())
    override val snapshot: StateFlow<EngineSnapshot> = _snapshot.asStateFlow()

    override suspend fun processKey(keyval: Int, modifiers: Int): EngineResult =
        runCaptured { processKey(keyval, modifiers.toUInt()) }

    override suspend fun simulateSequence(sequence: String): EngineResult =
        runCaptured { simulateKeySequence(sequence) }

    override suspend fun selectCandidate(index: Int): EngineResult =
        runCaptured { selectCandidate(index, global = true) }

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
            setRuntimeOption(name, value)
            true
        }
    }

    override suspend fun setContext(textBeforeCursor: String) {
        SuzuAppContext.set(textBeforeCursor)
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
