// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.ime.keyboard.AsciiPolicy
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.ime.keyboard.ShiftState
import com.osfans.trime.ime.keyboard.targetAsciiMode

interface KeyboardPrefsPort {
    val hideHint: Boolean
    val hideSymbol: Boolean

    /** 同时切换两项，对应 AppPrefs.toggleKeyHints */
    fun toggleKeyHints()
}

class KeyboardController(
    private val session: SessionControl,
    private val renderer: KeyboardRenderer,
    private val prefs: KeyboardPrefsPort,
    private val effects: EffectLog,
    private val forward: (KeyCommand) -> Unit,
    private val onPanel: (KeyCommand) -> Unit,
) {
    var state: KeyboardState = KeyboardState(
        enterLabel = BuiltinTheme.theme.style.enterLabels.default,
        showHints = !prefs.hideHint,
        showSymbols = !prefs.hideSymbol,
    )
        private set

    private var savedAsciiMode: Boolean? = null

    fun onStartInput(editor: EditorSpec) {
        val wantsNumbers = editor.isNumeric
        val forcedAscii = editor.isForcedAscii
        val targetPage = when {
            !forcedAscii -> if (wantsNumbers) Pages.NUMBER else Pages.DEFAULT
            state.pageId == Pages.NUMBER -> Pages.DEFAULT
            else -> state.pageId
        }
        if (targetPage != state.pageId) {
            applyPageSwitchSideEffects(targetPage)
        }
        if (wantsNumbers || forcedAscii) {
            if (savedAsciiMode == null) {
                savedAsciiMode = state.asciiMode
            }
            if (!state.asciiMode) {
                session.setAsciiMode(true)
            }
        } else {
            val saved = savedAsciiMode
            if (saved != null) {
                if (state.asciiMode != saved) {
                    session.setAsciiMode(saved)
                }
                savedAsciiMode = null
            }
        }
        val newEnterLabel = editor.resolveEnterLabel(BuiltinTheme.theme.style.enterLabels)
        update(state.copy(pageId = targetPage, enterLabel = newEnterLabel))
    }

    fun onKey(command: KeyCommand) {
        when (command) {
            KeyCommand.Shift -> {
                update(state.copy(shift = state.shift.tapped()))
                return
            }
            KeyCommand.ShiftLock -> {
                update(state.copy(shift = state.shift.lockToggled()))
                return
            }
            is KeyCommand.ShowPage -> switchPage(command.id)
            is KeyCommand.ShowKeyboard -> {
                onPanel(command)
                switchPage(command.page)
            }
            KeyCommand.ToggleAscii -> session.toggleAscii()
            KeyCommand.ToggleKeyHints -> prefs.toggleKeyHints()
            is KeyCommand.OpenSymbols,
            KeyCommand.OpenEditor,
            KeyCommand.OpenMenu,
            KeyCommand.OpenClipboard,
            -> onPanel(command)
            is KeyCommand.Char -> {
                val c = command.char
                val outgoing = if (state.shift.isActive && c in 'a'..'z') {
                    KeyCommand.Char(c.uppercaseChar())
                } else {
                    command
                }
                forward(outgoing)
            }
            is KeyCommand.Special,
            is KeyCommand.Insert,
            is KeyCommand.Commit,
            is KeyCommand.Chord,
            is KeyCommand.Editor,
            KeyCommand.PasteClipboard,
            KeyCommand.OpenSettings,
            KeyCommand.Hide,
            KeyCommand.InsertDateTime,
            -> forward(command)
        }
        if (!keepsShift(command)) {
            val nextShift = state.shift.afterKey()
            if (nextShift != state.shift) {
                update(state.copy(shift = nextShift))
            }
        }
    }

    fun onEngineState(asciiMode: Boolean, composing: Boolean) {
        val nextShift = if (state.asciiMode && !asciiMode) ShiftState.Off else state.shift
        update(
            state.copy(
                asciiMode = asciiMode,
                composing = composing,
                shift = nextShift,
            ),
        )
    }

    fun onSchemaChanged() {
        if (state.pageId != Pages.DEFAULT) {
            update(state.copy(pageId = Pages.DEFAULT))
        }
    }

    fun onPreferenceChanged(key: String) {
        if (key == PREF_HIDE_KEY_HINT || key == PREF_HIDE_KEY_SYMBOL) {
            update(
                state.copy(
                    showHints = !prefs.hideHint,
                    showSymbols = !prefs.hideSymbol,
                ),
            )
        }
    }

    private fun switchPage(targetId: String) {
        if (targetId == state.pageId) return
        applyPageSwitchSideEffects(targetId)
        update(state.copy(pageId = targetId))
    }

    private fun applyPageSwitchSideEffects(targetId: String) {
        val targetPage = Pages.get(targetId)
        val currentPage = Pages.get(state.pageId)
        if (targetPage.ascii == AsciiPolicy.Follow && !state.asciiMode) {
            session.commitComposition()
        }
        val mode = targetAsciiMode(
            target = targetPage.ascii,
            leavingFollowPage = currentPage.ascii == AsciiPolicy.Follow,
            current = state.asciiMode,
        )
        if (mode != state.asciiMode) {
            session.commitComposition()
            session.setAsciiMode(mode)
        }
    }

    private fun keepsShift(command: KeyCommand): Boolean =
        command is KeyCommand.ShowPage ||
            (command is KeyCommand.Chord && command.repeats) ||
            (command is KeyCommand.Special && command.nav.movesCursor)

    private fun update(new: KeyboardState) {
        val old = state
        if (new == old) return
        val pageChanged = new.pageId != old.pageId
        val keysChanged = new.shift != old.shift ||
            new.asciiMode != old.asciiMode ||
            new.composing != old.composing ||
            new.enterLabel != old.enterLabel
        val visualChanged = new.showHints != old.showHints ||
            new.showSymbols != old.showSymbols
        state = new
        if (pageChanged) {
            renderer.apply(RenderUpdate.Page(new.pageId))
        } else if (keysChanged) {
            renderer.apply(RenderUpdate.Keys(new.keyState()))
        }
        if (visualChanged) {
            renderer.apply(RenderUpdate.Visual(new.showHints, new.showSymbols))
        }
    }

    companion object {
        const val PREF_HIDE_KEY_HINT = "hide_key_hint"
        const val PREF_HIDE_KEY_SYMBOL = "hide_key_symbol"
    }
}
