/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.core

import android.annotation.SuppressLint
import android.app.Dialog
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.ActivityInfo
import android.content.res.Configuration
import android.inputmethodservice.InputMethodService
import android.os.Build
import android.os.Bundle
import android.os.SystemClock
import android.text.InputType
import android.view.InputDevice
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.WindowManager
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InlineSuggestionsRequest
import android.view.inputmethod.InlineSuggestionsResponse
import android.view.inputmethod.InputConnection
import android.widget.FrameLayout
import android.widget.Toast
import androidx.annotation.RequiresApi
import androidx.core.content.ContextCompat
import androidx.core.view.updateLayoutParams
import androidx.lifecycle.lifecycleScope
import androidx.preference.PreferenceManager
import com.osfans.trime.R
import com.osfans.trime.core.KeyModifiers
import com.osfans.trime.core.RimeApi
import com.osfans.trime.core.asciiTipsText
import com.osfans.trime.daemon.RimeDaemon
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.daemon.launchOnReady
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.ThemeManager
import com.osfans.trime.ime.keyboard.InputFeedbackManager
import com.osfans.trime.receiver.RimeIntentReceiver
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.HostAppearance
import com.osfans.trime.suzu.SuzuAppContext
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.suzu.SuzuFix
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.AppAiConnection
import com.osfans.trime.suzu.kbd.Clock
import com.osfans.trime.suzu.kbd.EditorSpec
import com.osfans.trime.suzu.kbd.EffectLog
import com.osfans.trime.suzu.kbd.KeyboardCore
import com.osfans.trime.suzu.kbd.android.SuzuFixBridge
import com.osfans.trime.suzu.kbd.SessionConfig
import com.osfans.trime.suzu.kbd.android.AndroidHostActions
import com.osfans.trime.suzu.kbd.android.AppPrefsKeyboardPort
import com.osfans.trime.suzu.kbd.android.ConnectionEditorPort
import com.osfans.trime.suzu.kbd.android.PreferenceRelay
import com.osfans.trime.suzu.kbd.android.RimeEngineGateway
import com.osfans.trime.suzu.kbd.android.ServiceHostColorSource
import com.osfans.trime.suzu.kbd.android.followHostColors
import com.osfans.trime.suzu.kbd.android.from
import com.osfans.trime.suzu.kbd.android.view.AndroidKeyboardRenderer
import com.osfans.trime.suzu.kbd.android.view.panel.PanelHost
import com.osfans.trime.util.findSectionFrom
import com.osfans.trime.util.isNightMode
import com.osfans.trime.util.styledFloat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.channels.consumeEach
import kotlinx.coroutines.launch
import splitties.systemservices.clipboardManager
import splitties.systemservices.inputMethodManager
import timber.log.Timber

/** [輸入法][InputMethodService]主程序  */

open class TrimeInputMethodService : LifecycleInputMethodService(), PanelHost {
    override val scope: CoroutineScope get() = lifecycleScope
    private lateinit var rime: RimeSession
    private val jobs = Channel<Job>(capacity = Channel.UNLIMITED)

    private val prefs = AppPrefs.defaultInstance()
    private lateinit var decorView: View
    private lateinit var contentView: FrameLayout
    private lateinit var lastKnownConfig: Configuration
    private val navBarManager = NavigationBarManager()
    private val rimeIntentReceiver = RimeIntentReceiver()

    private lateinit var engineGateway: RimeEngineGateway
    private lateinit var hostColorSource: ServiceHostColorSource
    internal lateinit var keyboardRenderer: AndroidKeyboardRenderer
    internal lateinit var keyboardCore: KeyboardCore
    private var prefRelay: PreferenceRelay? = null

    private var lastCommittedText: String = ""
    private var composingText: String = ""
    private var lastOwnEditAt = 0L

    private fun startPrefRelay() {
        if (prefRelay != null) return
        val sharedPrefs = PreferenceManager.getDefaultSharedPreferences(this)
        prefRelay = PreferenceRelay(sharedPrefs) { key ->
            keyboardCore.onPreferenceChanged(key)
            keyboardRenderer.onLayoutPreferenceChanged(key)
        }
    }

    private fun stopPrefRelay() {
        prefRelay?.close()
        prefRelay = null
    }

    private fun postJob(
        scope: CoroutineScope,
        block: suspend () -> Unit,
    ): Job {
        val job = scope.launch(start = CoroutineStart.LAZY) { block() }
        jobs.trySend(job)
        return job
    }

    /**
     * Post a rime operation to [jobs] to be executed
     *
     * Unlike `rime.runOnReady` or `rime.launchOnReady` where
     * subsequent operations can start if the prior operation is not finished (suspended),
     * [postRimeJob] ensures that operations are executed sequentially.
     */
    fun postRimeJob(block: suspend RimeApi.() -> Unit) = postJob(rime.lifecycleScope) { rime.runOnReady(block) }

    private suspend fun updateRimeOption(api: RimeApi) {
        try {
            api.setRuntimeOption("soft_cursor", prefs.keyboard.useSoftCursor.getValue()) // 軟光標
        } catch (e: Exception) {
            Timber.e(e)
        }
    }

    // 亮屏/熄屏通知 AI 重排：经 Rime 选项 screen_off 传给 Lua，Lua 再转给常驻推理进程（熄屏后更快卸载模型）
    private val screenStateReceiver =
        object : BroadcastReceiver() {
            override fun onReceive(context: Context?, intent: Intent?) {
                when (intent?.action) {
                    Intent.ACTION_SCREEN_OFF -> postRimeJob { setRuntimeOption("screen_off", true) }
                    Intent.ACTION_SCREEN_ON -> postRimeJob { setRuntimeOption("screen_off", false) }
                }
            }
        }

    private fun registerReceiver() {
        ContextCompat.registerReceiver(
            this,
            screenStateReceiver,
            IntentFilter().apply {
                addAction(Intent.ACTION_SCREEN_OFF)
                addAction(Intent.ACTION_SCREEN_ON)
            },
            ContextCompat.RECEIVER_NOT_EXPORTED,
        )
        val intentFilter =
            IntentFilter().apply {
                addAction(RimeIntentReceiver.ACTION_DEPLOY)
                addAction(RimeIntentReceiver.ACTION_SYNC_USER_DATA)
            }
        ContextCompat.registerReceiver(
            this,
            rimeIntentReceiver,
            intentFilter,
            ContextCompat.RECEIVER_NOT_EXPORTED,
        )
    }

    override fun onCreate() {
        rime = RimeDaemon.createSession(javaClass.name)
        AiBackends.onImeCreate(this)   // 选了应用内推理服务时绑定它；默认的 Shizuku 方案不受影响
        lifecycleScope.launch {
            jobs.consumeEach { it.join() }
        }

        val effects = EffectLog.NoOp
        engineGateway = RimeEngineGateway(rime)
        val editorPort = ConnectionEditorPort({ currentInputConnection }, effects)
        hostColorSource = ServiceHostColorSource(
            requestTextAppearance = {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                    currentInputConnection?.requestCursorUpdates(
                        InputConnection.CURSOR_UPDATE_IMMEDIATE,
                        InputConnection.CURSOR_UPDATE_FILTER_TEXT_APPEARANCE,
                    ) == true
                } else {
                    false
                }
            },
            shizukuDark = { pkg, cb -> HostAppearance.query(pkg, cb) },
            sdkInt = Build.VERSION.SDK_INT,
            shizukuAvailable = { AiDaemonLauncher.availability() == AiDaemonLauncher.Availability.READY },
        )
        val hostActions = AndroidHostActions(this, prefs)
        val prefsPort = AppPrefsKeyboardPort(prefs)
        val coreScope = CoroutineScope(lifecycleScope.coroutineContext + Dispatchers.Main.immediate)

        keyboardRenderer = AndroidKeyboardRenderer(
            service = this,
            panelHost = this,
            actions = { keyboardCore },
            prefs = prefs,
            effects = effects,
            onPalette = { scope ->
                window?.window?.let {
                    navBarManager.evaluate(it, true, scope.colors)
                }
            },
            keyStateProvider = { keyboardCore.controller.state.keyState() },
            preeditProvider = {
                engineGateway.snapshot.value.preedit.ifEmpty {
                    engineGateway.snapshot.value.composition.text
                }
            },
            onReadOptions = { names -> keyboardCore.readOptions(names) },
            onAttachPrefs = { startPrefRelay() },
            onDetachPrefs = { stopPrefRelay() },
            scope = coreScope,
        )

        keyboardCore = KeyboardCore.create(
            editor = editorPort,
            engine = engineGateway,
            hostColors = hostColorSource,
            renderer = keyboardRenderer,
            prefs = prefsPort,
            effects = effects,
            clock = Clock { SystemClock.uptimeMillis() },
            scope = coreScope,
            config = SessionConfig(
                followHostColors = { followHostColors(prefs) },
                initialNight = resources.configuration.isNightMode(),
                asciiSwitchTips = { prefs.general.asciiSwitchTips.getValue() },
                asciiTipsText = { ascii ->
                    val schemaName = runCatching { rime.run { statusCached }.schemaName }.getOrDefault("")
                    asciiTipsText(ascii, schemaName)
                },
            ),
            host = hostActions,
            onCommitted = { text -> InputFeedbackManager.textCommitSpeak(text) },
            observer = SuzuFixBridge,
        )
        SuzuFix.inputConnection = { currentInputConnection }
        SuzuFix.requestLookup = { keyboardCore.session.requestOption("suzu_fix_lookup", true) }

        // ensure theme and color managers are initialized after rime is ready (for panels/inline suggestions until stage 6)
        lifecycleScope.launch {
            rime.runOnReady {
                ThemeManager.init(resources.configuration)
            }
        }
        InputFeedbackManager.init(this)
        // 本机字体画不出的字：只在 App 版本或系统指纹变了时重扫（后台线程），供 Lua 隐藏会显示成方框的候选
        lifecycleScope.launch { com.osfans.trime.suzu.GlyphScan.ensure() }
        registerReceiver()
        super.onCreate()
        Timber.d("onCreate")
        decorView = window.window!!.decorView
        contentView = decorView.findViewById(android.R.id.content)
        lastKnownConfig = Configuration(resources.configuration)
    }

    override fun onDestroy() {
        stopPrefRelay()
        InputFeedbackManager.destroy()
        super.onDestroy()
        unregisterReceiver(rimeIntentReceiver)
        unregisterReceiver(screenStateReceiver)
        RimeDaemon.destroySession(javaClass.name)
        AiBackends.onImeDestroy()
    }

    /**
     * https://github.com/fcitx5-android/fcitx5-android/blob/fe3a618c8fd18842305d2f8ec2880fcc67ec1679/app/src/main/java/org/fcitx/fcitx5/android/input/FcitxInputMethodService.kt#L523-#L547
     */
    override fun onConfigurationChanged(newConfig: Configuration) {
        val keyboardUiModeMask = ActivityInfo.CONFIG_KEYBOARD or
            ActivityInfo.CONFIG_KEYBOARD_HIDDEN or
            ActivityInfo.CONFIG_UI_MODE
        val diff = lastKnownConfig.diff(newConfig)
        Timber.d("onConfigurationChanged diff=$diff")
        if (diff and ActivityInfo.CONFIG_UI_MODE.inv() != 0) {
            keyboardCore.clearComposition()
        }
        if (diff and ActivityInfo.CONFIG_UI_MODE != 0) {
            keyboardCore.onNightModeChanged(newConfig.isNightMode())
        }
        if (diff and ActivityInfo.CONFIG_ORIENTATION != 0) {
            keyboardRenderer.inputView?.updateKeyboardSize()
        }
        if (diff and keyboardUiModeMask != diff) {
            super.onConfigurationChanged(newConfig)
        }
        lastKnownConfig.setTo(newConfig)
    }

    override fun onUpdateSelection(
        oldSelStart: Int,
        oldSelEnd: Int,
        newSelStart: Int,
        newSelEnd: Int,
        candidatesStart: Int,
        candidatesEnd: Int,
    ) {
        super.onUpdateSelection(
            oldSelStart,
            oldSelEnd,
            newSelStart,
            newSelEnd,
            candidatesStart,
            candidatesEnd,
        )
        keyboardCore.updateSelection(
            oldStart = oldSelStart,
            oldEnd = oldSelEnd,
            newStart = newSelStart,
            newEnd = newSelEnd,
            composingStart = candidatesStart,
            composingEnd = candidatesEnd,
        )
    }

    private val inputViewLocation = intArrayOf(0, 0)

    override fun onComputeInsets(outInsets: Insets) {
        keyboardRenderer.inputView?.keyboardView?.getLocationInWindow(inputViewLocation)
        outInsets.apply {
            contentTopInsets = inputViewLocation[1]
            visibleTopInsets = inputViewLocation[1]
            touchableInsets = Insets.TOUCHABLE_INSETS_VISIBLE
        }
    }

    // 只有屏幕键盘，接了外接键盘也照常显示
    @SuppressLint("MissingSuperCall")
    override fun onEvaluateInputViewShown() = true

    override fun onCreateInputView(): View? {
        Timber.d("onCreateInputView")
        // 视图由 AndroidKeyboardRenderer.create() 设置
        return null
    }

    override fun setInputView(view: View) {
        super.setInputView(view)
        val inputArea = contentView.findViewById<FrameLayout>(android.R.id.inputArea)
        inputArea.updateLayoutParams<ViewGroup.LayoutParams> {
            height = ViewGroup.LayoutParams.MATCH_PARENT
        }
        view.updateLayoutParams<ViewGroup.LayoutParams> {
            height = ViewGroup.LayoutParams.MATCH_PARENT
        }
    }

    override fun onConfigureWindow(
        win: Window,
        isFullscreen: Boolean,
        isCandidatesOnly: Boolean,
    ) {
        win.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
    }

    override fun onStartInput(
        attribute: EditorInfo,
        restarting: Boolean,
    ) {
        Timber.d("onStartInput: restarting=$restarting")
        val spec = EditorSpec.from(attribute)
        keyboardCore.startInput(spec, restarting)
        val isNullType = attribute.inputType and InputType.TYPE_MASK_CLASS == InputType.TYPE_NULL
        postRimeJob {
            SuzuFeatures.applyRuntimeOptions(this)
            if (!SuzuFeatures.aiMaster) {
                if (getRuntimeOption("ai_rerank")) setRuntimeOption("ai_rerank", false)
            } else {
                SuzuFeatures.aiState().takeIf { it.block == null }?.let {
                    if (getRuntimeOption("ai_rerank") != it.enabled) setRuntimeOption("ai_rerank", it.enabled)
                }
            }
            setNullInputType(isNullType)
        }
    }

    private val inlineSuggestions by prefs.general.inlineSuggestions

    @RequiresApi(Build.VERSION_CODES.R)
    override fun onCreateInlineSuggestionsRequest(uiExtras: Bundle): InlineSuggestionsRequest? {
        if (!inlineSuggestions) return null
        val colors = keyboardRenderer.inputView?.themeScope?.colors ?: return null
        return InlineSuggestions.createRequest(this, colors)
    }

    @RequiresApi(Build.VERSION_CODES.R)
    override fun onInlineSuggestionsResponse(response: InlineSuggestionsResponse): Boolean =
        keyboardRenderer.inputView?.handleInlineSuggestions(response) ?: false

    override fun onStartInputView(
        attribute: EditorInfo,
        restarting: Boolean,
    ) {
        AppAiConnection.inputVisible = true
        Timber.d("onStartInputView: restarting=$restarting")
        InputFeedbackManager.startInput()
        postRimeJob {
            updateRimeOption(this)
        }
        keyboardCore.startInputView(EditorSpec.from(attribute), restarting)
    }

    override fun onUpdateCursorAnchorInfo(info: CursorAnchorInfo) {
        super.onUpdateCursorAnchorInfo(info)
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE) return
        val color = info.textAppearanceInfo?.textColor ?: return
        val pkg = currentInputEditorInfo?.packageName ?: return
        hostColorSource.onTextColor(pkg, color)
    }

    override fun onFinishInput() {
        keyboardCore.finishInput()
        super.onFinishInput()
    }

    override fun onFinishInputView(finishingInput: Boolean) {
        AppAiConnection.inputVisible = false
        Timber.d("onFinishInputView: finishingInput=$finishingInput")
        keyboardCore.finishInputView()
        SuzuAppContext.clear()
        InputFeedbackManager.finishInput()
    }

    // 选错修正建议被采纳：删掉光标前 n 个字符，换成新文字（算作输入法自己的编辑，不触发清空上文）
    fun replaceBeforeCursor(n: Int, text: String): Boolean {
        val ic = currentInputConnection ?: return false
        lastOwnEditAt = SystemClock.uptimeMillis()
        ic.beginBatchEdit()
        val ok = ic.deleteSurroundingText(n, 0) && ic.commitText(text, 1)
        ic.endBatchEdit()
        return ok
    }

    // 光标换词：把 [start, end) 整段换成 text，光标停在新词之后
    fun replaceRange(start: Int, end: Int, text: String): Boolean {
        val ic = currentInputConnection ?: return false
        lastOwnEditAt = SystemClock.uptimeMillis()
        ic.beginBatchEdit()
        val ok = ic.setComposingRegion(start, end) && ic.commitText(text, 1)
        ic.endBatchEdit()
        return ok
    }

    fun commitText(text: String) {
        val ic = currentInputConnection ?: return
        lastOwnEditAt = SystemClock.uptimeMillis()

        // when composing text equals commit content, finish composing text as-is
        if (composingText.isNotEmpty() && composingText == text) {
            ic.finishComposingText()
        } else {
            ic.commitText(text, 1)
        }
        lastCommittedText = text
        SuzuAppContext.append(text)
        composingText = ""
        InputFeedbackManager.textCommitSpeak(text)
    }

    /**
     * Constructs a meta state integer flag which can be used for setting the `metaState` field when sending a KeyEvent
     * to the input connection. If this method is called without a meta modifier set to true, the default value `0` is
     * returned.
     *
     * @param ctrl Set to true to enable the CTRL meta modifier. Defaults to false.
     * @param alt Set to true to enable the ALT meta modifier. Defaults to false.
     * @param shift Set to true to enable the SHIFT meta modifier. Defaults to false.
     *
     * @return An integer containing all meta flags passed and formatted for use in a [KeyEvent].
     */
    fun meta(
        alt: Boolean = false,
        ctrl: Boolean = false,
        shift: Boolean = false,
        meta: Boolean = false,
        sym: Boolean = false,
    ): Int {
        var metaState = 0
        if (alt) metaState = KeyEvent.META_ALT_ON or KeyEvent.META_ALT_LEFT_ON
        if (ctrl) metaState = metaState or KeyEvent.META_CTRL_ON or KeyEvent.META_CTRL_LEFT_ON
        if (shift) metaState = metaState or KeyEvent.META_SHIFT_ON or KeyEvent.META_SHIFT_LEFT_ON
        if (meta) metaState = metaState or KeyEvent.META_META_ON or KeyEvent.META_META_LEFT_ON
        if (sym) metaState = metaState or KeyEvent.META_SYM_ON
        return metaState
    }

    private fun sendDownKeyEvent(
        eventTime: Long,
        keyEventCode: Int,
        metaState: Int = 0,
    ): Boolean {
        val ic = currentInputConnection ?: return false
        lastOwnEditAt = SystemClock.uptimeMillis()
        return ic.sendKeyEvent(
            KeyEvent(
                eventTime,
                eventTime,
                KeyEvent.ACTION_DOWN,
                keyEventCode,
                0,
                metaState,
                KeyCharacterMap.VIRTUAL_KEYBOARD,
                0,
                KeyEvent.FLAG_SOFT_KEYBOARD or KeyEvent.FLAG_KEEP_TOUCH_MODE,
                InputDevice.SOURCE_KEYBOARD,
            ),
        )
    }

    private fun sendUpKeyEvent(
        eventTime: Long,
        keyEventCode: Int,
        metaState: Int = 0,
    ): Boolean {
        val ic = currentInputConnection ?: return false
        lastOwnEditAt = SystemClock.uptimeMillis()
        return ic.sendKeyEvent(
            KeyEvent(
                eventTime,
                SystemClock.uptimeMillis(),
                KeyEvent.ACTION_UP,
                keyEventCode,
                0,
                metaState,
                KeyCharacterMap.VIRTUAL_KEYBOARD,
                0,
                KeyEvent.FLAG_SOFT_KEYBOARD or KeyEvent.FLAG_KEEP_TOUCH_MODE,
                InputDevice.SOURCE_KEYBOARD,
            ),
        )
    }

    /**
     * Same as [InputMethodService.sendDownUpKeyEvents] but also allows to set meta state.
     *
     * @param keyEventCode The key code to send, use a key code defined in Android's [KeyEvent].
     * @param metaState Flags indicating which meta keys are currently pressed.
     *
     * @return True on success, false if an error occurred or the input connection is invalid.
     */
    fun sendDownUpKeyEvent(
        keyEventCode: Int,
        metaState: Int = meta(),
    ): Boolean {
        val eventTime = SystemClock.uptimeMillis()
        if (metaState and KeyEvent.META_ALT_ON != 0) {
            sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_ALT_LEFT)
        }
        if (metaState and KeyEvent.META_CTRL_ON != 0) {
            sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_CTRL_LEFT)
        }
        if (metaState and KeyEvent.META_SHIFT_ON != 0) {
            sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_SHIFT_LEFT)
        }
        if (metaState and KeyEvent.META_META_ON != 0) {
            sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_META_LEFT)
        }
        if (metaState and KeyEvent.META_SYM_ON != 0) {
            sendDownKeyEvent(eventTime, KeyEvent.KEYCODE_SYM)
        }
        sendDownKeyEvent(eventTime, keyEventCode, metaState)
        sendUpKeyEvent(eventTime, keyEventCode, metaState)
        if (metaState and KeyEvent.META_SYM_ON != 0) {
            sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_SYM)
        }
        if (metaState and KeyEvent.META_META_ON != 0) {
            sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_META_LEFT)
        }
        if (metaState and KeyEvent.META_SHIFT_ON != 0) {
            sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_SHIFT_LEFT)
        }
        if (metaState and KeyEvent.META_CTRL_ON != 0) {
            sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_CTRL_LEFT)
        }
        if (metaState and KeyEvent.META_ALT_ON != 0) {
            sendUpKeyEvent(eventTime, KeyEvent.KEYCODE_ALT_LEFT)
        }
        return true
    }

    fun switchToPrevIme() {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                switchToPreviousInputMethod()
            } else {
                @Suppress("DEPRECATION")
                inputMethodManager.switchToLastInputMethod(window.window!!.attributes.token)
            }
        } catch (e: Exception) {
            Timber.e(e, "Unable to switch to the previous IME.")
            inputMethodManager.showInputMethodPicker()
        }
    }

    fun switchToNextIme() {
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                switchToNextInputMethod(false)
            } else {
                @Suppress("DEPRECATION")
                inputMethodManager.switchToNextInputMethod(window.window!!.attributes.token, false)
            }
        } catch (e: Exception) {
            Timber.e(e, "Unable to switch to the next IME.")
            inputMethodManager.showInputMethodPicker()
        }
    }

    fun shareText(): Boolean {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            val ic = currentInputConnection ?: return false
            val cs = ic.getSelectedText(0)
            if (cs == null) ic.performContextMenuAction(android.R.id.selectAll)
            return ic.performContextMenuAction(android.R.id.shareText)
        }
        return false
    }

    /** 編輯操作 */
    fun hookKeyboard(
        code: Int,
        mask: Int,
    ): Boolean {
        val ic = currentInputConnection ?: return false
        // 没按下 Ctrl 键
        if (mask != KeyEvent.META_CTRL_ON) {
            return false
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
            if (prefs.keyboard.hookCtrlZY.getValue()) {
                when (code) {
                    KeyEvent.KEYCODE_Y -> return ic.performContextMenuAction(android.R.id.redo)
                    KeyEvent.KEYCODE_Z -> return ic.performContextMenuAction(android.R.id.undo)
                }
            }
        }

        when (code) {
            KeyEvent.KEYCODE_A -> {
                // 全选
                return if (prefs.keyboard.hookCtrlA.getValue()) {
                    ic.performContextMenuAction(android.R.id.selectAll)
                } else {
                    false
                }
            }

            KeyEvent.KEYCODE_X -> {
                // 剪切
                if (prefs.keyboard.hookCtrlCV.getValue()) {
                    val etr = ExtractedTextRequest()
                    etr.token = 0
                    val et = ic.getExtractedText(etr, 0)
                    if (et != null) {
                        if (et.selectionStart != et.selectionEnd) return ic.performContextMenuAction(android.R.id.cut)
                    }
                }
                Timber.w("hookKeyboard cut fail")
                return false
            }

            KeyEvent.KEYCODE_C -> {
                // 复制
                if (prefs.keyboard.hookCtrlCV.getValue()) {
                    val etr = ExtractedTextRequest()
                    etr.token = 0
                    val et = ic.getExtractedText(etr, 0)
                    if (et != null) {
                        if (et.selectionStart != et.selectionEnd) {
                            ic.performContextMenuAction(android.R.id.copy).also { result ->
                                if (result) {
                                    clearTextSelection()
                                }
                                return result
                            }
                        }
                    }
                }
                Timber.w("hookKeyboard copy fail")
                return false
            }

            KeyEvent.KEYCODE_V -> {
                // 粘贴
                if (prefs.keyboard.hookCtrlCV.getValue()) {
                    val etr = ExtractedTextRequest()
                    etr.token = 0
                    val et = ic.getExtractedText(etr, 0)
                    if (et == null) {
                        Timber.d("hookKeyboard paste, et == null, try commitText")
                        val clipboardText = clipboardManager.primaryClip?.getItemAt(0)?.coerceToText(this)
                        if (ic.commitText(clipboardText, 1)) {
                            return true
                        }
                    } else if (ic.performContextMenuAction(android.R.id.paste)) {
                        return true
                    }
                    Timber.w("hookKeyboard paste fail")
                }
                return false
            }

            KeyEvent.KEYCODE_DPAD_RIGHT -> {
                if (prefs.keyboard.hookCtrlLR.getValue()) {
                    val etr = ExtractedTextRequest()
                    etr.token = 0
                    val et = ic.getExtractedText(etr, 0)
                    if (et != null) {
                        val moveTo = et.text.findSectionFrom(et.startOffset + et.selectionEnd)
                        ic.setSelection(moveTo, moveTo)
                        return true
                    }
                }
            }

            KeyEvent.KEYCODE_DPAD_LEFT ->
                if (prefs.keyboard.hookCtrlLR.getValue()) {
                    val etr = ExtractedTextRequest()
                    etr.token = 0
                    val et = ic.getExtractedText(etr, 0)
                    if (et != null) {
                        val moveTo = et.text.findSectionFrom(et.startOffset + et.selectionStart, true)
                        ic.setSelection(moveTo, moveTo)
                        return true
                    }
                }
        }
        return false
    }

    fun clearTextSelection() {
        val ic = currentInputConnection ?: return
        val etr = ExtractedTextRequest().apply { token = 0 }
        val et = currentInputConnection.getExtractedText(etr, 0)
        et?.let {
            if (it.selectionStart != it.selectionEnd) {
                ic.setSelection(it.selectionEnd, it.selectionEnd)
            }
        }
    }

    internal fun updateComposingText(text: String) {
        val ic = currentInputConnection ?: return
        lastOwnEditAt = SystemClock.uptimeMillis()
        ic.beginBatchEdit()
        if (composingText.isNotEmpty() || text.isNotEmpty()) {
            if (!ic.getSelectedText(0).isNullOrEmpty()) {
                ic.deleteSurroundingText(1, 0)
            }
            ic.setComposingText(text, 1)
            if (text.isEmpty()) {
                ic.finishComposingText()
            }
        }
        composingText = text
        ic.endBatchEdit()
    }

    fun getActiveText(type: Int): String {
        val rimeComposition = rime.run { compositionCached }
        val selected = currentInputConnection?.getSelectedText(0)?.toString()
        val commitPreview = rimeComposition.commitTextPreview
        val preedit = rimeComposition.preedit ?: ""
        val beforeCursor = getTextAroundCursor(1024, before = true) ?: ""
        val afterCursor = getTextAroundCursor(before = false) ?: ""
        val lastCommitted = lastCommittedText

        return sequenceOf(
            when (type) {
                2 -> preedit
                3 -> selected
                4 -> beforeCursor
                1 -> lastCommitted
                else -> null
            },
            commitPreview,
            selected,
            lastCommitted,
            beforeCursor,
            afterCursor,
        )
            .firstOrNull { it?.isNotEmpty() == true } ?: ""
    }

    private fun getTextAroundCursor(
        initialStep: Int = 1024,
        before: Boolean,
    ): String? {
        val ic = currentInputConnection ?: return null
        var step = initialStep
        while (true) {
            val text = (if (before) ic.getTextBeforeCursor(step, 0) else ic.getTextAfterCursor(step, 0)) ?: return ""
            if (text.length < step) return text.toString()
            step *= 2
        }
    }

    override fun onEvaluateFullscreenMode(): Boolean = false

    private var showingDialog: Dialog? = null

    override fun updateConfig() {
        rime.launchOnReady { api ->
            api.updateConfig()
            lifecycleScope.launch {
                Toast.makeText(this@TrimeInputMethodService, R.string.done, Toast.LENGTH_SHORT).show()
            }
        }
    }

    override fun showDialog(dialog: Dialog) {
        showingDialog?.dismiss()
        dialog.window?.also {
            it.attributes.apply {
                token = decorView.windowToken
                type = WindowManager.LayoutParams.TYPE_APPLICATION_ATTACHED_DIALOG
            }
            it.addFlags(
                WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM or WindowManager.LayoutParams.FLAG_DIM_BEHIND,
            )
            it.setDimAmount(styledFloat(android.R.attr.backgroundDimAmount))
        }
        dialog.setOnDismissListener {
            showingDialog = null
        }
        dialog.show()
        showingDialog = dialog
    }
}

/**
 * A virtual Return carrying shift, control, alt, or meta is a key chord and is
 * forwarded with the modifier keys. Caps Lock or Num Lock alone is not.
 */
internal fun KeyModifiers.isReturnChord(): Boolean = shift || ctrl || alt || meta
