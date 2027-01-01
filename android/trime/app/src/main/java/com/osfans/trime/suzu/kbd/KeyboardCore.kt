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
        controller.onStartInput(editor, restarting)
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

    override fun showPanel(panel: Panel) = controller.showPanel(panel)

    override fun closePanel() = controller.closePanel()

    override fun cycleColorMode() = controller.cycleColorMode()

    override suspend fun loadCandidates(start: Int, limit: Int) = session.loadCandidates(start, limit)

    override fun loadSwitches(onLoaded: (List<SchemaSwitch>, Map<String, Boolean>) -> Unit) =
        session.loadSwitches(onLoaded)

    override fun applySwitch(changes: Map<String, Boolean>) = session.applySwitch(changes)

    override fun previewComposing(text: String) = session.previewComposing(text)

    override fun commitPreview(text: String) = session.commitPreview(text)

    override fun endPreview() = session.endPreview()

    override fun selectCandidate(index: Int) = session.selectCandidate(index)

    override fun deleteCandidate(index: Int) = session.deleteCandidate(index)

    override fun candidateAction(index: Int, action: String) = session.candidateAction(index, action)

    override fun commitText(text: String) = session.commitText(text)

    override fun replaceBeforeCursor(n: Int, text: String) = session.replaceBeforeCursor(n, text)

    override fun replaceAroundCursor(before: Int, after: Int, text: String) = session.replaceAroundCursor(before, after, text)

    override fun moveCompositionCursor(position: Int) = session.moveCompositionCursor(position)

    override fun setAiRerankEnabled(enabled: Boolean) = session.setAiRerankEnabled(enabled)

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
            hostColorCache: HostColorCache = HostColorCache.InMemory(),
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
                hostColorCache = hostColorCache,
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
                onRawInput = { ctrl.onRawInput(it) },
                observer = object : SessionObserver by observer {
                    override fun onCandidates(available: Boolean) {
                        ctrl.onCandidates(available)
                        observer.onCandidates(available)
                    }
                },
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
