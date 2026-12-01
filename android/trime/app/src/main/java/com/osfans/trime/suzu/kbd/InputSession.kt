// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import android.text.InputType
import android.view.KeyEvent
import android.view.inputmethod.EditorInfo
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.Nav
import com.osfans.trime.suzu.SuzuAppContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineExceptionHandler
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch
import timber.log.Timber

interface SessionControl {
    /** 入队 commitComposition()，并按阶段 3 的规则处理上屏 */
    fun commitComposition()

    /** 入队 setOption("ascii_mode", on)，记录 ENGINE_OPTION */
    fun setAsciiMode(on: Boolean)

    /** 切换中英文，照搬 SuzuKeyboard.toggleAscii（:310） */
    fun toggleAscii()
}

data class SessionConfig(
    /** 跟随应用配色，对应旧代码的 followsEditorColors() */
    val followHostColors: () -> Boolean,
    /** 进入时的系统深浅色 */
    val initialNight: Boolean,
)

class InputSession(
    private val editor: EditorPort,
    private val engine: EngineGateway,
    private val hostColors: HostColorSource,
    private val renderer: KeyboardRenderer,
    private val effects: EffectLog,
    private val clock: Clock,
    private val scope: CoroutineScope,
    private val config: SessionConfig,
    private val host: HostActions = HostActions.NoOp,
    private val onUnhandled: (KeyCommand) -> Unit = {},
    private val onEngineState: (asciiMode: Boolean, composing: Boolean) -> Unit = { _, _ -> },
) : SessionUnderTest, SessionControl {
    private data class EngineJob(
        val generation: Int,
        val sessionScoped: Boolean,
        val block: suspend () -> Unit,
    )

    private var generation: Int = 0
    private var current: EditorSpec? = null
    private var viewCreated: Boolean = false
    private var viewAttached: Boolean = false
    private var night: Boolean = config.initialNight
    private val hostColorCache = mutableMapOf<String, HostColors>()
    private var composing: String = ""
    private var selectionIndex: Int = 0
    private var lastOwnEditAt: Long = 0L
    private var contextText: String = ""
    private var lastNotifiedAscii: Boolean = false
    private var lastNotifiedComposing: Boolean = false
    private val preferenceHistory = mutableListOf<String>()

    private val engineQueue = Channel<EngineJob>(Channel.UNLIMITED)

    init {
        scope.launch {
            for (job in engineQueue) {
                if (job.sessionScoped && job.generation != generation) continue
                try {
                    job.block()
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Throwable) {
                    val handler = scope.coroutineContext[CoroutineExceptionHandler]
                    if (handler != null) {
                        handler.handleException(scope.coroutineContext, e)
                    } else {
                        Timber.w(e, "InputSession: engine queue job failed")
                    }
                }
            }
        }
    }

    override fun startInput(editor: EditorSpec, restarting: Boolean) {
        generation += 1
        current = editor
        enqueueOption("ai_no_log", editor.isRestricted)
        enqueueOption("ai_ctx_reset", true)
        if (restarting) {
            composing = ""
            enqueueClearComposition(sessionScoped = true, detail = "restarting")
        }
        refreshContext(editor)
        if (config.followHostColors()) {
            requestHostColors(editor)
        }
    }

    override fun startInputView(editor: EditorSpec, restarting: Boolean) {
        if (!viewCreated) {
            viewCreated = true
            renderer.create()
        }
        if (!viewAttached) {
            viewAttached = true
            renderer.attach()
        }
        renderer.apply(RenderUpdate.Palette(colors = hostColorCache[editor.packageName], night = night))
    }

    override fun updateSelection(
        oldStart: Int,
        oldEnd: Int,
        newStart: Int,
        newEnd: Int,
        composingStart: Int,
        composingEnd: Int,
    ) {
        selectionIndex += 1
        val jumped = SuzuAppContext.cursorJumped(oldStart, newStart, clock.uptimeMillis() - lastOwnEditAt)
        if (jumped) {
            enqueueOption("ai_ctx_reset", true)
        }
        if (composingStart == composingEnd) {
            current?.let(::refreshContext)
            return
        }
        if (newStart != newEnd) return
        if (newStart in composingStart..composingEnd) {
            val position = newStart - composingStart
            if (position != composing.length) {
                val expectedSelectionIndex = selectionIndex
                enqueue(sessionScoped = true) {
                    if (expectedSelectionIndex != selectionIndex) return@enqueue
                    engine.moveCursor(position)
                    applyEngineOutput()
                }
            }
        } else {
            enqueueClearComposition(sessionScoped = false, detail = "cursorOutsideComposing")
        }
    }

    override fun onKey(command: KeyCommand) {
        when (command) {
            is KeyCommand.Char -> {
                val c = command.char
                enqueue {
                    val result = if (c in 'A'..'Z') {
                        if (engine.snapshot.value.asciiMode) {
                            engine.processKey(c.code, Keysyms.SHIFT_MASK)
                        } else {
                            engine.simulateSequence(c.toString())
                        }
                    } else {
                        engine.processKey(c.code)
                    }
                    applyEngineOutput(result.commits)
                }
            }
            is KeyCommand.Special -> {
                enqueue {
                    val result = engine.processKey(Keysyms.of(command.nav))
                    applyEngineOutput(result.commits)
                    if (!result.handled) {
                        handleUnhandledNav(command.nav)
                    }
                }
            }
            is KeyCommand.Commit -> {
                enqueue {
                    val committed = engine.commitComposition()
                    applyEngineOutput(committed.commits)
                    if (current != null) {
                        commitTextToHost(command.text)
                    }
                    processAfterNavs(command.after)
                }
            }
            is KeyCommand.Insert -> {
                enqueue {
                    if (command.text.isNotEmpty()) {
                        val asciiPrintable = command.text[0].code in 0x20..0x7E
                        if (!asciiPrintable && (engine.snapshot.value.preedit.isNotEmpty() || composing.isNotEmpty())) {
                            val committed = engine.commitComposition()
                            applyEngineOutput(committed.commits)
                        }
                        if (asciiPrintable) {
                            val escaped = buildString(command.text.length) {
                                for (ch in command.text) {
                                    when (ch) {
                                        '{' -> append("{braceleft}")
                                        '}' -> append("{braceright}")
                                        else -> append(ch)
                                    }
                                }
                            }
                            val result = engine.simulateSequence(escaped)
                            applyEngineOutput(result.commits)
                        } else if (current != null) {
                            commitTextToHost(command.text)
                        }
                    }
                    processAfterNavs(command.after)
                }
            }
            is KeyCommand.Chord -> {
                enqueue {
                    val mods = (if (command.ctrl) Keysyms.CONTROL_MASK else 0) or
                        (if (command.shift) Keysyms.SHIFT_MASK else 0)
                    val result = engine.processKey(Keysyms.ofName(command.key), mods)
                    applyEngineOutput(result.commits)
                    if (!result.handled) {
                        val keyCode = Keysyms.androidKeyCode(command.key)
                        if (keyCode != KeyEvent.KEYCODE_UNKNOWN) {
                            val metaState = (if (command.ctrl) KeyEvent.META_CTRL_ON else 0) or
                                (if (command.shift) KeyEvent.META_SHIFT_ON else 0)
                            editor.sendKey(keyCode, metaState)
                        }
                    }
                }
            }
            is KeyCommand.Editor -> {
                enqueue {
                    if (!host.editorShortcut(command.op)) {
                        val result = engine.processKey(command.op.letter.code, Keysyms.CONTROL_MASK)
                        applyEngineOutput(result.commits)
                    }
                }
            }
            KeyCommand.PasteClipboard -> {
                enqueue {
                    val text = host.clipboardText()
                    if (!text.isNullOrEmpty() && current != null) {
                        commitTextToHost(text)
                    }
                }
            }
            KeyCommand.InsertDateTime -> {
                enqueue {
                    val text = host.formattedNow()
                    if (text.isNotEmpty() && current != null) {
                        commitTextToHost(text)
                    }
                }
            }
            KeyCommand.OpenSettings -> host.openSettings()
            KeyCommand.Hide -> host.hideKeyboard()
            else -> onUnhandled(command)
        }
    }

    private suspend fun processAfterNavs(after: List<Nav>) {
        for (nav in after) {
            val result = engine.processKey(Keysyms.of(nav))
            applyEngineOutput(result.commits)
            if (!result.handled) {
                handleUnhandledNav(nav)
            }
        }
    }

    override fun onNightModeChanged(night: Boolean) {
        this.night = night
        hostColorCache.clear()
        if (viewAttached) {
            renderer.apply(RenderUpdate.Palette(colors = null, night = night))
            if (config.followHostColors()) {
                current?.let(::requestHostColors)
            }
        }
    }

    override fun onPreferenceChanged(key: String) {
        preferenceHistory += key
    }

    override fun finishInputView() {
        if (composing.isNotEmpty()) {
            editor.finishComposing()
            composing = ""
        }
        enqueueClearComposition(sessionScoped = false, detail = "finishInputView")
        if (viewAttached) {
            viewAttached = false
            renderer.detach()
        }
    }

    override fun finishInput() {
        generation += 1
        current = null
    }

    override fun commitComposition() {
        enqueue {
            val result = engine.commitComposition()
            applyEngineOutput(result.commits)
        }
    }

    override fun setAsciiMode(on: Boolean) {
        enqueueOption("ascii_mode", on)
    }

    override fun toggleAscii() {
        enqueue {
            val before = engine.snapshot.value
            val nextAscii = !before.asciiMode
            effects.record(Effect.ENGINE_OPTION, "ascii_mode=$nextAscii")
            engine.setOption("ascii_mode", nextAscii)
            val pending = before.rawInput.ifEmpty { before.preedit }
            if (pending.isNotEmpty()) {
                if (current != null) {
                    commitTextToHost(pending)
                }
                effects.record(Effect.ENGINE_CLEAR, "toggleAscii")
                engine.clearComposition()
                applyEngineOutput()
            } else {
                notifyEngineState(engine.snapshot.value)
            }
        }
    }

    private fun enqueue(
        sessionScoped: Boolean = false,
        block: suspend () -> Unit,
    ) {
        engineQueue.trySend(
            EngineJob(
                generation = generation,
                sessionScoped = sessionScoped,
                block = block,
            ),
        )
    }

    private fun enqueueOption(name: String, value: Boolean) {
        enqueue {
            effects.record(Effect.ENGINE_OPTION, "$name=$value")
            engine.setOption(name, value)
            notifyEngineState(engine.snapshot.value)
        }
    }

    private fun enqueueClearComposition(sessionScoped: Boolean, detail: String) {
        enqueue(sessionScoped = sessionScoped) {
            effects.record(Effect.ENGINE_CLEAR, detail)
            engine.clearComposition()
            applyEngineOutput()
        }
    }

    private fun applyEngineOutput(commits: List<String> = emptyList()) {
        if (current == null) return
        for (text in commits) {
            commitTextToHost(text)
        }
        applySnapshot(engine.snapshot.value)
    }

    private fun applySnapshot(snap: EngineSnapshot) {
        if (snap.preedit != composing) {
            editor.setComposingText(snap.preedit)
            if (snap.preedit.isEmpty()) {
                editor.finishComposing()
            }
            composing = snap.preedit
            lastOwnEditAt = clock.uptimeMillis()
        }
        renderer.apply(RenderUpdate.Preedit(snap.preedit, snap.cursor))
        renderer.apply(RenderUpdate.Candidates(snap.candidates, snap.pageIndex, snap.isLastPage))
        notifyEngineState(snap)
    }

    private fun notifyEngineState(snap: EngineSnapshot) {
        val isComposing = snap.preedit.isNotEmpty()
        if (snap.asciiMode != lastNotifiedAscii || isComposing != lastNotifiedComposing) {
            lastNotifiedAscii = snap.asciiMode
            lastNotifiedComposing = isComposing
            onEngineState(snap.asciiMode, isComposing)
        }
    }

    private fun commitTextToHost(text: String) {
        if (composing.isNotEmpty() && composing == text) {
            editor.finishComposing()
        } else {
            editor.commitText(text)
        }
        composing = ""
        lastOwnEditAt = clock.uptimeMillis()
        val active = current ?: return
        if (!active.isRestricted) {
            contextText = (contextText + text).takeLast(MAX_CONTEXT_CHARS)
            val updatedContext = contextText
            enqueue {
                engine.setContext(updatedContext)
            }
        }
    }

    private fun refreshContext(spec: EditorSpec) {
        if (spec.isRestricted) {
            contextText = ""
            enqueue {
                engine.setContext("")
            }
            return
        }
        val before = (editor.textBeforeCursor(MAX_CONTEXT_CHARS) ?: "").takeLast(MAX_CONTEXT_CHARS)
        contextText = before
        enqueue {
            engine.setContext(before)
        }
    }

    private fun requestHostColors(spec: EditorSpec) {
        val reqGen = generation
        val reqPkg = spec.packageName
        val reqFieldId = spec.fieldId
        scope.launch {
            val colors = try {
                hostColors.query(spec)
            } catch (e: CancellationException) {
                throw e
            } catch (_: Throwable) {
                null
            } ?: return@launch
            val active = current ?: return@launch
            if (generation != reqGen || active.packageName != reqPkg || active.fieldId != reqFieldId) {
                return@launch
            }
            hostColorCache[reqPkg] = colors
            renderer.apply(RenderUpdate.Palette(colors = colors, night = night))
        }
    }

    private fun handleUnhandledNav(nav: Nav) {
        when (nav) {
            Nav.Return -> handleReturnKey()
            Nav.Backspace -> editor.sendKey(KeyEvent.KEYCODE_DEL)
            Nav.Left -> editor.sendKey(KeyEvent.KEYCODE_DPAD_LEFT)
            Nav.Right -> editor.sendKey(KeyEvent.KEYCODE_DPAD_RIGHT)
            Nav.Up -> editor.sendKey(KeyEvent.KEYCODE_DPAD_UP)
            Nav.Down -> editor.sendKey(KeyEvent.KEYCODE_DPAD_DOWN)
            Nav.Home -> editor.sendKey(KeyEvent.KEYCODE_MOVE_HOME)
            Nav.End -> editor.sendKey(KeyEvent.KEYCODE_MOVE_END)
            Nav.Tab -> editor.sendKey(KeyEvent.KEYCODE_TAB)
            Nav.Escape -> editor.sendKey(KeyEvent.KEYCODE_ESCAPE)
            Nav.PageUp -> editor.sendKey(KeyEvent.KEYCODE_PAGE_UP)
            Nav.PageDown -> editor.sendKey(KeyEvent.KEYCODE_PAGE_DOWN)
            Nav.Space -> if (current != null) commitTextToHost(" ")
        }
    }

    private fun handleReturnKey() {
        val spec = current ?: return
        if (spec.inputType and InputType.TYPE_MASK_CLASS == InputType.TYPE_NULL ||
            spec.imeOptions and EditorInfo.IME_FLAG_NO_ENTER_ACTION != 0
        ) {
            editor.sendKey(KeyEvent.KEYCODE_ENTER)
            return
        }
        if (spec.hasActionLabel && spec.actionId != EditorInfo.IME_ACTION_UNSPECIFIED) {
            editor.performEditorAction(spec.actionId)
            return
        }
        when (val action = spec.imeOptions and EditorInfo.IME_MASK_ACTION) {
            EditorInfo.IME_ACTION_UNSPECIFIED,
            EditorInfo.IME_ACTION_NONE,
            -> editor.sendKey(KeyEvent.KEYCODE_ENTER)
            else -> editor.performEditorAction(action)
        }
    }

    companion object {
        private const val MAX_CONTEXT_CHARS = 60
    }
}
