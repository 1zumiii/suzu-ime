// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import com.osfans.trime.ime.keyboard.KeyCommand
import kotlinx.coroutines.CoroutineScope

/** 生产环境的组合根，也是测试框架驱动的对象 */
class KeyboardCore(
    val session: InputSession,
    val controller: KeyboardController,
) : SessionUnderTest, KeyboardActions {
    override fun startInput(editor: EditorSpec, restarting: Boolean) {
        session.startInput(editor, restarting)
        controller.onStartInput(editor)
    }

    override fun startInputView(editor: EditorSpec, restarting: Boolean) =
        session.startInputView(editor, restarting)

    override fun updateSelection(
        oldStart: Int,
        oldEnd: Int,
        newStart: Int,
        newEnd: Int,
        composingStart: Int,
        composingEnd: Int,
    ) = session.updateSelection(oldStart, oldEnd, newStart, newEnd, composingStart, composingEnd)

    override fun onKey(command: KeyCommand) = controller.onKey(command)

    override fun selectCandidate(index: Int) = session.selectCandidate(index)

    override fun deleteCandidate(index: Int) = session.deleteCandidate(index)

    override fun commitText(text: String) = session.commitText(text)

    override fun replaceBeforeCursor(n: Int, text: String) = session.replaceBeforeCursor(n, text)

    override fun replaceRange(start: Int, end: Int, text: String) = session.replaceRange(start, end, text)

    override fun moveCompositionCursor(position: Int) = session.moveCompositionCursor(position)

    override fun toggleAiRerank(): Boolean = session.toggleAiRerank()

    override fun loadAi() = session.loadAi()

    fun readOptions(names: Set<String>) = session.readOptions(names)

    fun clearComposition() = session.clearComposition()

    override fun onNightModeChanged(night: Boolean) = session.onNightModeChanged(night)

    override fun onPreferenceChanged(key: String) {
        session.onPreferenceChanged(key)
        controller.onPreferenceChanged(key)
    }

    override fun finishInputView() = session.finishInputView()

    override fun finishInput() = session.finishInput()

    companion object {
        fun create(
            editor: EditorPort,
            engine: EngineGateway,
            hostColors: HostColorSource,
            renderer: KeyboardRenderer,
            prefs: KeyboardPrefsPort,
            effects: EffectLog,
            clock: Clock,
            scope: CoroutineScope,
            config: SessionConfig,
            host: HostActions = HostActions.NoOp,
            onPanel: (KeyCommand) -> Unit = {},
            onUnhandled: (KeyCommand) -> Unit = {},
            onCommitted: (String) -> Unit = {},
            observer: SessionObserver = SessionObserver.NoOp,
        ): KeyboardCore {
            lateinit var ctrl: KeyboardController
            val sess = InputSession(
                editor = editor,
                engine = engine,
                hostColors = hostColors,
                renderer = renderer,
                effects = effects,
                clock = clock,
                scope = scope,
                config = config,
                host = host,
                onUnhandled = onUnhandled,
                onEngineState = { ascii, composing -> ctrl.onEngineState(ascii, composing) },
                onCommitted = onCommitted,
                onSchemaChanged = { ctrl.onSchemaChanged() },
                observer = observer,
            )
            ctrl = KeyboardController(
                session = sess,
                renderer = renderer,
                prefs = prefs,
                effects = effects,
                forward = sess::onKey,
                onPanel = onPanel,
            )
            return KeyboardCore(sess, ctrl)
        }
    }
}
