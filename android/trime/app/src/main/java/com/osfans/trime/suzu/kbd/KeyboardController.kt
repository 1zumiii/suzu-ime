// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.ime.keyboard.AsciiPolicy
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.ime.keyboard.ShiftState
import com.osfans.trime.ime.keyboard.T9
import com.osfans.trime.ime.keyboard.targetAsciiMode

interface KeyboardPrefsPort {
    val hideHint: Boolean
    val hideSymbol: Boolean

    /** 同时切换两项，对应 AppPrefs.toggleKeyHints */
    fun toggleKeyHints()

    fun cycleColorMode()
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

    fun onStartInput(editor: EditorSpec, restarting: Boolean = false) {
        if (!restarting) closePanel()
        val wantsNumbers = editor.isNumeric
        val forcedAscii = editor.isForcedAscii
        val targetPage = when {
            restarting && state.panel != Panel.None -> state.pageId
            !forcedAscii -> if (wantsNumbers) Pages.NUMBER else Pages.resolve(Pages.HOME)
            else -> Pages.forForcedAscii(state.pageId)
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
                closePanel()
                onPanel(command)
                switchPage(command.page)
            }
            is KeyCommand.T9Pick -> {
                state.t9Options.getOrNull(command.slot)?.let(session::pickT9) ?: return
            }
            KeyCommand.ToggleAscii -> session.toggleAscii()
            KeyCommand.ToggleKeyHints -> prefs.toggleKeyHints()
            is KeyCommand.OpenSymbols -> openPanelFromKey(Panel.Symbols(command.group), command)
            KeyCommand.OpenEditor -> openPanelFromKey(Panel.Editor, command)
            KeyCommand.OpenVoice, KeyCommand.HoldVoice -> {
                session.commitComposition()
                closePanel()
                forward(command)
            }
            is KeyCommand.ReleaseVoice -> forward(command)
            KeyCommand.OpenMenu -> openPanelFromKey(Panel.Switches, command)
            KeyCommand.OpenClipboard -> openPanelFromKey(Panel.Clipboard(), command)
            is KeyCommand.Char -> {
                val c = command.char
                val outgoing = when {
                    state.shift.isActive && c in 'a'..'z' -> KeyCommand.Char(c.uppercaseChar())
                    // 开了九键后 2～9 是方案的拼写键：九键页以外（数字页、26 键页长按）按出的数字直接上屏，不进组字
                    Pages.t9Enabled && T9.isDigitKey(c) && state.pageId != Pages.T9 && !state.asciiMode ->
                        KeyCommand.Commit(c.toString())
                    else -> command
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
            -> forward(applyEditorSelection(command))
        }
        if (!keepsShift(command)) {
            val nextShift = state.shift.afterKey()
            if (nextShift != state.shift) {
                update(state.copy(shift = nextShift))
            }
        }
    }

    fun onEngineState(asciiMode: Boolean, composing: Boolean) {
        val nextShift = if (state.asciiMode && !asciiMode && state.panel == Panel.None) ShiftState.Off else state.shift
        update(
            state.copy(
                asciiMode = asciiMode,
                composing = composing,
                shift = nextShift,
            ),
        )
    }

    /** 九键开关随部署变了：回到主页面。页面没换时也重绘，26 键页的“九键”键和空格宽度跟着开关变 */
    fun onSchemaChanged() {
        val page = Pages.resolve(Pages.HOME)
        val samePage = page == state.pageId
        update(state.copy(pageId = page, panel = Panel.None, t9Options = t9Options(page, state.rawInput)))
        if (samePage) renderer.apply(RenderUpdate.Page(page))
    }

    /** 输入码变了：九键页上重算拼音栏 */
    fun onRawInput(raw: String) {
        update(state.copy(rawInput = raw, t9Options = t9Options(state.pageId, raw)))
    }

    private fun t9Options(page: String, raw: String): List<String> =
        if (Pages.t9Enabled && page == Pages.T9) T9.options(raw).take(T9.SLOTS) else emptyList()

    fun onCandidates(nonEmpty: Boolean) {
        if (!nonEmpty && state.panel == Panel.Candidates) closePanel()
    }

    fun showPanel(panel: Panel) = update(state.copy(panel = panel))

    fun closePanel() = showPanel(Panel.None)

    fun cycleColorMode() = prefs.cycleColorMode()

    private fun openPanelFromKey(panel: Panel, command: KeyCommand) {
        showPanel(panel)
        onPanel(command)
    }

    private fun applyEditorSelection(command: KeyCommand): KeyCommand {
        if (state.panel != Panel.Editor || !state.shift.isActive) return command
        return when (command) {
            is KeyCommand.Special -> if (command.nav.movesCursor) {
                KeyCommand.Chord(command.nav.rimeName, shift = true, repeats = command.nav.repeats)
            } else {
                command
            }
            is KeyCommand.Chord -> if (command.key == "Left" || command.key == "Right") command.copy(shift = true) else command
            else -> command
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

    private fun switchPage(id: String) {
        val targetId = Pages.resolve(id)
        if (targetId == state.pageId) return
        applyPageSwitchSideEffects(targetId)
        // 组字中切到九键页：拼音栏按现有输入码马上算出来，不等下一个键
        update(state.copy(pageId = targetId, t9Options = t9Options(targetId, state.rawInput)))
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
        state.panel != Panel.None ||
            command is KeyCommand.ShowPage ||
            command is KeyCommand.ShowKeyboard ||
            (command is KeyCommand.Chord && command.repeats) ||
            (command is KeyCommand.Special && command.nav.movesCursor)

    private fun update(new: KeyboardState) {
        val old = state
        if (new == old) return
        val pageChanged = new.pageId != old.pageId
        val keysChanged = new.shift != old.shift ||
            new.asciiMode != old.asciiMode ||
            new.composing != old.composing ||
            new.enterLabel != old.enterLabel ||
            new.t9Options != old.t9Options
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
        if (new.panel != old.panel) renderer.apply(RenderUpdate.PanelChanged(new.panel))
    }

    companion object {
        const val PREF_HIDE_KEY_HINT = "hide_key_hint"
        const val PREF_HIDE_KEY_SYMBOL = "hide_key_symbol"
    }
}
