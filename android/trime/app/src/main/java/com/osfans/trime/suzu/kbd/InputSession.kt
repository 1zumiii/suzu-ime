// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd

import android.text.InputType
import android.view.KeyEvent
import android.view.inputmethod.EditorInfo
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.ime.composition.PreeditCaret
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.KeyRoots
import com.osfans.trime.ime.keyboard.Nav
import com.osfans.trime.ime.keyboard.Pages
import com.osfans.trime.ime.keyboard.T9
import com.osfans.trime.suzu.CtxResetDiag
import com.osfans.trime.suzu.HostDeleteTracker
import com.osfans.trime.suzu.SuzuAppContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

interface SessionControl {
    /** 入队 commitComposition()，并按阶段 3 的规则处理上屏 */
    fun commitComposition()

    /** 入队 setOption("ascii_mode", on)，记录 ENGINE_OPTION */
    fun setAsciiMode(on: Boolean)

    /** 切换中英文，照搬 SuzuKeyboard.toggleAscii（:310） */
    fun toggleAscii()

    /** 九键拼音栏选了音节 [option]：按引擎里最新的输入码改写 */
    fun pickT9(option: String)
}

data class SessionConfig(
    /** 跟随应用配色，对应旧代码的 followsEditorColors() */
    val followHostColors: () -> Boolean,
    /** 进入时的系统深浅色 */
    val initialNight: Boolean,
    val fixedAppDark: (String) -> Boolean? = { null },
    /** 切换中英文时在预编辑栏显示提示 */
    val asciiSwitchTips: () -> Boolean = { false },
    /** 根据目标中英文状态生成提示文字，生产环境复用 Rime.asciiTipsText */
    val asciiTipsText: (asciiMode: Boolean) -> String = { if (it) "En" else "拼音" },
)

class InputSession(
    private val editor: EditorPort,
    private val engine: EngineGateway,
    hostColors: HostColorSource,
    hostColorCache: HostColorCache = HostColorCache.InMemory(),
    private val renderer: KeyboardRenderer,
    private val effects: EffectLog,
    private val clock: Clock,
    private val scope: CoroutineScope,
    private val config: SessionConfig,
    private val host: HostActions = HostActions.NoOp,
    private val onUnhandled: (KeyCommand) -> Unit = {},
    private val onEngineState: (asciiMode: Boolean, composing: Boolean) -> Unit = { _, _ -> },
    private val onCommitted: (String) -> Unit = {},
    private val onSchemaChanged: () -> Unit = {},
    private val observer: SessionObserver = SessionObserver.NoOp,
    /** 输入码变了（九键拼音栏用） */
    private val onRawInput: (String) -> Unit = {},
) : SessionUnderTest, SessionControl {
    private var generation: Int = 0
    private var current: EditorSpec? = null
    private var viewCreated: Boolean = false
    private var viewAttached: Boolean = false
    private var night: Boolean = config.initialNight

    private val palette = HostPalette(scope, config.followHostColors, hostColors, hostColorCache, config.fixedAppDark) { colors, dark ->
        renderer.apply(RenderUpdate.Palette(colors, dark))
    }
    private var composing: String = ""
    private var previewText: String = ""
    private var selectionIndex: Int = 0
    private var lastOwnEditAt: Long = 0L
    private var lastKeyAt: Long = 0L

    private fun diagReset(reason: Int, deltaStart: Int = 0, selLen: Int = selEnd - selStart) {
        val now = clock.uptimeMillis()
        CtxResetDiag.record(reason, composing.isNotEmpty(), deltaStart, selLen, now - lastOwnEditAt, now - lastKeyAt, now)
    }

    // 宿主最近一次报告的选区，startInput 时取输入框给的初值（可能为 -1，表示不知道）
    private var selStart: Int = 0
    private var selEnd: Int = 0

    // 已发给宿主、还没等到光标更新核对的退格（按住退格时会连发）
    private val hostDeletes = HostDeleteTracker()
    private var contextText: String = ""
    private var lastNotifiedAscii: Boolean = false
    private var lastNotifiedComposing: Boolean = false
    private var lastAppliedComposition: Composition = Composition()
    private var lastAppliedOptions: Map<String, Boolean> = emptyMap()
    private var lastRawInput: String = ""
    private var asciiTipsJob: Job? = null
    private val preferenceHistory = mutableListOf<String>()

    private val engineQueue = EngineQueue(scope, { generation }, clock::uptimeMillis, engine::awaitReady)

    init {
        enqueue { if (syncT9()) onSchemaChanged() }
        scope.launch {
            engine.outOfBand.collect { event ->
                enqueue {
                    engine.refresh()
                    val t9Changed = syncT9()
                    applySnapshot(engine.snapshot.value)
                    if (event == OutOfBand.SchemaChanged || t9Changed) {
                        onSchemaChanged()
                    }
                    if (event == OutOfBand.Deployed) {
                        refreshHostColors()
                    }
                }
            }
        }
    }

    override fun startInput(editor: EditorSpec, restarting: Boolean) {
        generation += 1
        if (!restarting) previewText = ""
        current = editor
        selStart = editor.selStart
        selEnd = editor.selEnd
        hostDeletes.clear()
        enqueueOption("ai_no_log", editor.isRestricted)
        diagReset(if (restarting) CtxResetDiag.RESTART else CtxResetDiag.START)
        enqueueOption("ai_ctx_reset", true)
        if (restarting) {
            composing = ""
            enqueueClearComposition(sessionScoped = true, detail = "restarting")
        }
        refreshContext(editor)
        palette.request(editor, night)
        observer.onStartInput(editor)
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
        palette.show(editor, night)
    }

    private fun refreshHostColors() {
        palette.cancel()
        val editor = current ?: return
        if (viewAttached) palette.show(editor, night, refresh = true) else palette.request(editor, night)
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
        val now = clock.uptimeMillis()
        val jumped = SuzuAppContext.cursorJumped(oldStart, newStart, now - lastOwnEditAt)
        // 自己发出的退格正好落在预计落点：核心按键时已按会话历史截断，这里不再作废。
        // 有待核对的退格而光标落在别处（含输入法自己编辑的时间窗内），说明截断不对应宿主，立即作废
        val deleteCheck = hostDeletes.onSelection(generation, oldStart, oldEnd, newStart, newEnd, now)
        val contextStale = when (deleteCheck) {
            HostDeleteTracker.Result.LANDED -> false
            HostDeleteTracker.Result.MISMATCH -> true
            HostDeleteTracker.Result.NONE ->
                jumped || SuzuAppContext.selectionOpened(oldStart, oldEnd, newStart, newEnd, now - lastOwnEditAt)
        }
        selStart = newStart
        selEnd = newEnd
        if (contextStale) {
            val reason = when {
                deleteCheck == HostDeleteTracker.Result.MISMATCH -> CtxResetDiag.DELETE_MISMATCH
                jumped && newStart == 0 -> CtxResetDiag.JUMP_TO_ZERO
                jumped -> CtxResetDiag.JUMP
                else -> CtxResetDiag.SELECTION
            }
            diagReset(reason, newStart - oldStart, newEnd - newStart)
            enqueueOption("ai_ctx_reset", true)
        }
        val hasComposition = composingStart != composingEnd
        observer.onSelection(newStart, newEnd, hasComposition, jumped)
        if (previewText.isNotEmpty() && !lastNotifiedComposing) {
            if (!previewLost(newStart, newEnd, composingStart, composingEnd)) return
            endPreview()
            observer.onPreviewLost()
        }
        if (!hasComposition) {
            current?.let(::refreshContext)
            return
        }
        if (newStart != newEnd) return
        if (newStart in composingStart..composingEnd) {
            val text = composing
            val position = newStart - composingStart
            // 长度对不上的是上一键的旧消息；编码栏另外显示时，输入框里的是候选文字，位置和输入码无关
            val isCode = composingEnd - composingStart == text.length && lastAppliedComposition.text.isEmpty()
            if (position != text.length && isCode) {
                val expectedSelectionIndex = selectionIndex
                enqueue(sessionScoped = true) {
                    if (expectedSelectionIndex != selectionIndex) return@enqueue
                    engine.moveCursor(PreeditCaret.raw(text, position, engine.snapshot.value.rawInput.length))
                    applyEngineOutput()
                }
            }
        } else {
            enqueueClearComposition(sessionScoped = false, detail = "cursorOutsideComposing")
        }
    }

    override fun onKey(command: KeyCommand) {
        lastKeyAt = clock.uptimeMillis()
        if (command !is KeyCommand.Voice) {
            endPreview()   // 预览的文字留下，不被接着打的字换掉
            observer.onKey()
        }
        when (command) {
            is KeyCommand.Char -> {
                val c = command.char
                enqueueKey {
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
                    if (!result.handled) {
                        handleUnhandledChar(c)
                    }
                }
            }
            is KeyCommand.Special -> {
                enqueueKey {
                    val result = engine.processKey(Keysyms.of(command.nav))
                    applyEngineOutput(result.commits)
                    if (!result.handled) {
                        handleUnhandledNav(command.nav)
                    }
                }
            }
            is KeyCommand.Commit -> {
                enqueueKey {
                    val committed = engine.commitComposition()
                    applyEngineOutput(committed.commits)
                    if (current != null) {
                        commitTextToHost(command.text)
                    }
                    processAfterNavs(command.after)
                }
            }
            is KeyCommand.Insert -> {
                enqueueKey {
                    if (command.text.isNotEmpty()) {
                        val asciiPrintable = command.text[0].code in 0x20..0x7E
                        if (!asciiPrintable && engine.snapshot.value.isComposing) {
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
                enqueueKey {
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
                enqueueKey {
                    if (!host.editorShortcut(command.op)) {
                        val result = engine.processKey(command.op.letter.code, Keysyms.CONTROL_MASK)
                        applyEngineOutput(result.commits)
                    }
                }
            }
            KeyCommand.PasteClipboard -> {
                enqueueKey {
                    val text = host.clipboardText()
                    if (!text.isNullOrEmpty() && current != null) {
                        commitTextToHost(text)
                    }
                }
            }
            KeyCommand.InsertDateTime -> {
                enqueueKey {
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
        refreshHostColors()
    }

    override fun onPreferenceChanged(key: String) {
        preferenceHistory += key
        when (key) {
            PREF_COLOR_MODE, PREF_FOLLOW_EDITOR_COLORS -> refreshHostColors()
            in KeyboardStyle.PREF_KEYS -> if (viewAttached) current?.let { palette.show(it, night) }
        }
    }

    fun selectCandidate(index: Int) {
        enqueue {
            val result = engine.selectCandidate(index)
            applyEngineOutput(result.commits)
        }
    }

    /** [position] 是编码栏显示的文字里的位置 */
    fun moveCompositionCursor(position: Int) {
        enqueue {
            engine.moveCursor(PreeditCaret.raw(lastAppliedComposition.text, position, engine.snapshot.value.rawInput.length))
            applyEngineOutput()
        }
    }

    fun setAiRerankEnabled(enabled: Boolean) {
        enqueue {
            effects.record(Effect.ENGINE_OPTION, "_ai_manual=true")
            engine.setOption("_ai_manual", true)
            effects.record(Effect.ENGINE_OPTION, "ai_rerank=$enabled")
            engine.setOption("ai_rerank", enabled)
            notifyEngineState(engine.snapshot.value)
        }
    }

    fun readOptions(names: Set<String>) {
        enqueue {
            engine.readOptions(names)
            notifyEngineState(engine.snapshot.value)
        }
    }

    fun replaceBeforeCursor(n: Int, text: String): Boolean =
        replaceHostText { editor.replaceBeforeCursor(n, text) }

    fun replaceAroundCursor(before: Int, after: Int, text: String): Boolean =
        replaceHostText { editor.replaceAroundCursor(before, after, text) }

    private inline fun replaceHostText(replace: () -> Boolean): Boolean {
        val active = current ?: return false
        if (!replace()) return false
        lastOwnEditAt = clock.uptimeMillis()
        refreshContext(active)
        return true
    }

    fun commitText(text: String) {
        enqueue(sessionScoped = true) {
            if (current == null) return@enqueue
            if (engine.snapshot.value.isComposing) {
                val result = engine.commitComposition()
                applyEngineOutput(result.commits)
            }
            if (current != null) commitTextToHost(text)
        }
    }

    fun requestOption(name: String, value: Boolean) = enqueueOption(name, value, sessionScoped = true)

    fun deleteCandidate(index: Int) {
        enqueue(sessionScoped = true) {
            if (current == null) return@enqueue
            val result = engine.deleteCandidate(index)
            applyEngineOutput(result.commits)
        }
    }

    fun candidateAction(index: Int, action: String) {
        enqueue(sessionScoped = true) {
            if (current == null) return@enqueue
            val result = engine.candidateAction(index, action)
            applyEngineOutput(result.commits)
        }
    }

    suspend fun loadCandidates(start: Int, limit: Int): List<Candidate> {
        val requestedGeneration = generation
        val response = CompletableDeferred<List<Candidate>>(currentCoroutineContext()[Job])
        enqueue {
            if (!response.isActive) return@enqueue
            try {
                val candidates = if (generation == requestedGeneration) engine.candidatesRange(start, limit) else emptyList()
                response.complete(if (generation == requestedGeneration) candidates else emptyList())
            } catch (e: CancellationException) {
                response.cancel(e)
                throw e
            } catch (e: Exception) {
                response.completeExceptionally(e)
            }
        }
        return response.await()
    }

    fun loadSwitches(onLoaded: (List<SchemaSwitch>, Map<String, Boolean>) -> Unit) {
        val requestedGeneration = generation
        enqueue(sessionScoped = true) {
            val switches = engine.schemaSwitches()
            val names = switches.flatMap { if (it.name.isNotEmpty()) listOf(it.name) else it.options }.toSet()
            engine.readOptions(names)
            if (generation == requestedGeneration) onLoaded(switches, engine.snapshot.value.options.filterKeys { it in names })
        }
    }

    fun applySwitch(changes: Map<String, Boolean>) {
        enqueue(sessionScoped = true) {
            changes.forEach { (name, value) -> effects.record(Effect.ENGINE_OPTION, "$name=$value") }
            engine.applySwitch(changes)
            notifyEngineState(engine.snapshot.value)
        }
    }

    fun previewComposing(text: String) {
        if (current == null || composing.isNotEmpty() || lastNotifiedComposing || (text.isEmpty() && previewText.isEmpty())) return
        lastOwnEditAt = clock.uptimeMillis()
        previewText = text
        editor.setComposingText(text)
        if (text.isEmpty()) editor.finishComposing()
    }

    private fun previewLost(start: Int, end: Int, composingStart: Int, composingEnd: Int): Boolean {
        if (composingStart != composingEnd) return start == end && start !in composingStart..composingEnd
        if (start == 0 && end == 0) return true
        // 有的应用从不报告组字区，以光标前的文字为准
        return current?.isRestricted == false && editor.textBeforeCursor(previewText.length)?.endsWith(previewText) == false
    }

    /** 预览的文字定下来，换成 [text]；没有预览时直接上屏 */
    fun commitPreview(text: String) {
        if (previewText.isEmpty()) commitText(text) else commitTextToHost(text)
    }

    fun endPreview() {
        if (previewText.isEmpty()) return
        lastOwnEditAt = clock.uptimeMillis()
        previewText = ""
        editor.finishComposing()
    }

    override fun finishInputView() {
        endPreview()
        if (composing.isNotEmpty()) {
            editor.finishComposing()
            composing = ""
        }
        enqueueClearComposition(sessionScoped = false, detail = "finishInputView")
        if (viewAttached) {
            viewAttached = false
            renderer.detach()
        }
        observer.onFinishInputView()
    }

    override fun finishInput() {
        generation += 1
        palette.cancel()
        previewText = ""
        current = null
    }

    override fun commitComposition() {
        enqueue {
            val result = engine.commitComposition()
            applyEngineOutput(result.commits)
        }
    }

    fun clearComposition() {
        enqueueClearComposition(sessionScoped = false, detail = "clearComposition")
    }

    override fun setAsciiMode(on: Boolean) {
        enqueueOption("ascii_mode", on)
    }

    override fun toggleAscii() {
        enqueue {
            val before = engine.snapshot.value
            val nextAscii = !before.asciiMode
            var pending = before.rawInput.ifEmpty { before.preedit }.ifEmpty { before.composition.text }
            // 九键一个键对应几个字母，拼音没法确定：输入码达到 2 个键或已有部分选词时先上屏中文首选再切英文；
            // 只按了 1 个键且未选词时直接清空，避免误上屏单字并记进用户词库。
            if (Pages.t9Enabled && before.rawInput.any(T9::isDigitKey)) {
                if (before.composition.selStart == 0 && before.rawInput.count(T9::isDigitKey) < 2) {
                    engine.clearComposition()
                } else {
                    applyEngineOutput(engine.commitComposition().commits)
                }
                pending = ""
            }
            effects.record(Effect.ENGINE_OPTION, "ascii_mode=$nextAscii")
            engine.setOption("ascii_mode", nextAscii)
            if (before.isComposing || pending.isNotEmpty()) {
                if (pending.isNotEmpty() && current != null) {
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

    private fun enqueue(sessionScoped: Boolean = false, block: suspend () -> Unit) = engineQueue.add(sessionScoped, block = block)

    private fun enqueueKey(block: suspend () -> Unit) = engineQueue.add(key = true, block = block)

    private fun enqueueOption(name: String, value: Boolean, sessionScoped: Boolean = false) {
        enqueue(sessionScoped = sessionScoped) {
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

    /** 从已部署的方案读键帽字根和九键标记；九键变了返回 true（页面布局随之重建） */
    private suspend fun syncT9(): Boolean {
        if (KeyRoots.update(runCatching { engine.keyRoots() }.getOrDefault(KeyRoots.current))) renderer.apply(RenderUpdate.Roots)
        val on = runCatching { engine.t9Compiled() }.getOrDefault(Pages.t9Enabled)
        return Pages.setT9Enabled(on)
    }

    override fun pickT9(option: String) {
        enqueue {
            // 在引擎队列里取输入码：主线程上的状态可能还没跟上刚按的键。部分选词后不改写（会丢掉选好的字，拼音栏此时也是空的）
            val snap = engine.snapshot.value
            if (T9.partial(snap.rawInput, snap.composition.text) != null) return@enqueue
            val input = T9.pick(snap.rawInput, option) ?: return@enqueue
            val result = engine.replaceInput(input)
            applyEngineOutput(result.commits)
        }
    }

    private fun applySnapshot(raw: EngineSnapshot) {
        val snap = if (Pages.t9Enabled) T9Display.apply(raw) else raw
        // 九键部分选词后交给拼音栏的是空串：拼音栏只认整段未确认的输入码
        val pending = if (Pages.t9Enabled && T9.partial(raw.rawInput, raw.composition.text) != null) "" else snap.rawInput
        if (pending != lastRawInput) {
            lastRawInput = pending
            onRawInput(pending)
        }
        if (snap.preedit != composing) {
            previewText = ""
            editor.setComposingText(snap.preedit)
            if (snap.preedit.isEmpty()) {
                editor.finishComposing()
            }
            composing = snap.preedit
            lastOwnEditAt = clock.uptimeMillis()
        }
        renderer.apply(RenderUpdate.Preedit(snap.preedit, snap.cursor))
        renderer.apply(
            RenderUpdate.Candidates(
                items = snap.candidates,
                pageIndex = snap.pageIndex,
                isLastPage = snap.isLastPage,
                highlighted = snap.highlighted,
                total = snap.total,
            ),
        )
        if (snap.composition != lastAppliedComposition) {
            if (snap.isComposing || snap.composition.text.isNotEmpty()) {
                asciiTipsJob?.cancel()
                asciiTipsJob = null
            }
            lastAppliedComposition = snap.composition
            renderer.apply(RenderUpdate.Composition(snap.composition))
        } else if (snap.isComposing && asciiTipsJob?.isActive == true) {
            asciiTipsJob?.cancel()
            asciiTipsJob = null
            lastAppliedComposition = snap.composition
            renderer.apply(RenderUpdate.Composition(snap.composition))
        }
        notifyEngineState(snap)
        observer.onCandidates(snap.candidates.isNotEmpty())
    }

    private fun notifyEngineState(snap: EngineSnapshot) {
        if (snap.options != lastAppliedOptions) {
            lastAppliedOptions = snap.options
            renderer.apply(RenderUpdate.Options(snap.options))
        }
        val isComposing = snap.isComposing
        val asciiChanged = snap.asciiMode != lastNotifiedAscii
        if (asciiChanged || isComposing != lastNotifiedComposing) {
            lastNotifiedAscii = snap.asciiMode
            lastNotifiedComposing = isComposing
            onEngineState(snap.asciiMode, isComposing)
        }
        if (asciiChanged && config.asciiSwitchTips() && !isComposing && snap.composition.text.isEmpty()) {
            val tips = config.asciiTipsText(snap.asciiMode)
            if (tips.isNotEmpty()) {
                asciiTipsJob?.cancel()
                val tipComp = Composition(
                    text = tips,
                    cursor = tips.length,
                    selStart = tips.length,
                    selEnd = tips.length,
                )
                lastAppliedComposition = tipComp
                renderer.apply(RenderUpdate.Composition(tipComp))
                asciiTipsJob = scope.launch {
                    delay(ASCII_TIPS_DURATION_MS)
                    val restored = engine.snapshot.value.composition
                    lastAppliedComposition = restored
                    renderer.apply(RenderUpdate.Composition(restored))
                }
            }
        }
    }

    private fun commitTextToHost(text: String) {
        if (composing.isNotEmpty() && composing == text) {
            editor.finishComposing()
        } else {
            editor.commitText(text)
        }
        composing = ""
        previewText = ""
        lastOwnEditAt = clock.uptimeMillis()
        onCommitted(text)
        observer.onCommitted(text)
        val active = current ?: return
        if (!active.isRestricted) {
            contextText = (contextText + text).takeLast(MAX_CONTEXT_CHARS)
            val updatedContext = contextText
            enqueueContext(updatedContext)
        }
    }

    private fun refreshContext(spec: EditorSpec) {
        contextText = if (spec.isRestricted) {
            ""
        } else {
            (editor.textBeforeCursor(MAX_CONTEXT_CHARS) ?: "").takeLast(MAX_CONTEXT_CHARS)
        }
        enqueueContext(contextText)
    }

    private fun enqueueContext(text: String) {
        enqueue {
            if (engine.setContext(text)) engine.setOption("ai_ctx_prepare", true)
        }
    }

    /** 照搬 0.7.1 服务对未处理按键的处理：有键码时发按键事件，大写字母带 Shift，否则直接上屏 */
    private fun handleUnhandledChar(c: Char) {
        val keyCode = Keysyms.charKeyCode(c)
        if (keyCode != KeyEvent.KEYCODE_UNKNOWN) {
            editor.sendKey(keyCode, if (c in 'A'..'Z') KeyEvent.META_SHIFT_ON else 0)
        } else if (current != null) {
            commitTextToHost(c.toString())
        }
    }

    private fun handleUnhandledNav(nav: Nav) {
        when (nav) {
            Nav.Return -> handleReturnKey()
            Nav.Backspace -> {
                noteHostDelete()
                editor.sendKey(KeyEvent.KEYCODE_DEL)
            }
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

    /**
     * 退格交给宿主之前：已知光标是空选区时，记下预计落点，等光标更新核对它是不是删了光标前一个字；
     * 选区非空或不知道（初值 -1）、光标前文字不知道时，核心按会话历史的推算不成立，直接作废上文。
     */
    private fun noteHostDelete() {
        if (!hostDeletes.noteDelete(generation, selStart, selEnd, contextText, clock.uptimeMillis())) {
            diagReset(CtxResetDiag.DELETE_UNKNOWN)
            enqueueOption("ai_ctx_reset", true)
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
        private const val MAX_CONTEXT_CHARS = 160
        private const val ASCII_TIPS_DURATION_MS = 1000L
        const val PREF_COLOR_MODE = "color_mode"
        const val PREF_FOLLOW_EDITOR_COLORS = "follow_editor_colors"
    }
}
