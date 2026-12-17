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
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.WindowManager
import android.view.inputmethod.CursorAnchorInfo
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InlineSuggestionsRequest
import android.view.inputmethod.InlineSuggestionsResponse
import android.view.inputmethod.InputConnection
import android.widget.FrameLayout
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
import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.data.theme.ThemeManager
import com.osfans.trime.ime.keyboard.InputFeedbackManager
import com.osfans.trime.receiver.RimeIntentReceiver
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.HostAppearance
import com.osfans.trime.suzu.SuzuAppContext
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.suzu.SuzuFix
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.kbd.Clock
import com.osfans.trime.suzu.kbd.BuiltinThemes
import com.osfans.trime.suzu.kbd.ThemeSelector
import com.osfans.trime.suzu.kbd.EditorSpec
import com.osfans.trime.suzu.kbd.EffectLog
import com.osfans.trime.suzu.kbd.KeyboardCore
import com.osfans.trime.suzu.kbd.android.PrefsHostColorCache
import com.osfans.trime.suzu.SuzuPredict
import com.osfans.trime.suzu.kbd.android.SuzuFixBridge
import com.osfans.trime.suzu.kbd.SessionConfig
import com.osfans.trime.suzu.kbd.android.AndroidHostActions
import com.osfans.trime.suzu.kbd.android.AppPrefsKeyboardPort
import com.osfans.trime.suzu.kbd.android.ConnectionEditorPort
import com.osfans.trime.suzu.kbd.android.PreferenceRelay
import com.osfans.trime.suzu.kbd.android.AppColorRules
import com.osfans.trime.suzu.kbd.android.RimeEngineGateway
import com.osfans.trime.suzu.kbd.android.ServiceHostColorSource
import com.osfans.trime.suzu.kbd.android.followHostColors
import com.osfans.trime.suzu.kbd.android.from
import com.osfans.trime.suzu.kbd.android.view.AndroidKeyboardRenderer
import com.osfans.trime.suzu.kbd.android.view.panel.PanelHost
import com.osfans.trime.util.isNightMode
import com.osfans.trime.util.styledFloat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.channels.consumeEach
import kotlinx.coroutines.launch
import com.osfans.trime.core.RimeMessage
import kotlinx.coroutines.withTimeoutOrNull
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.async
import timber.log.Timber

/** [輸入法][InputMethodService]主程序  */

open class TrimeInputMethodService : LifecycleInputMethodService(), PanelHost {
    override val scope: CoroutineScope get() = lifecycleScope
    private lateinit var rime: RimeSession
    private val runtimeOptionJobs = Channel<Job>(capacity = Channel.UNLIMITED)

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
    private val appColors by lazy { AppColorRules(this) }
    private var colorRelay: PreferenceRelay? = null

    private fun startPrefRelay() {
        if (prefRelay != null) return
        val sharedPrefs = PreferenceManager.getDefaultSharedPreferences(this)
        colorRelay = PreferenceRelay(appColors.prefs) { pkg ->
            if (pkg == currentInputEditorInfo?.packageName) {
                keyboardCore.onPreferenceChanged(AppPrefs.Keyboard.COLOR_MODE)
            }
        }
        prefRelay = PreferenceRelay(sharedPrefs) { key ->
            keyboardCore.onPreferenceChanged(key)
            keyboardRenderer.onLayoutPreferenceChanged(key)
        }
    }

    private fun stopPrefRelay() {
        prefRelay?.close()
        prefRelay = null
        colorRelay?.close()
        colorRelay = null
    }

    // 屏幕广播和输入生命周期回调须按到达顺序更新 Rime 选项。
    private fun enqueueRuntimeOptions(block: suspend RimeApi.() -> Unit) {
        val job = rime.lifecycleScope.launch(start = CoroutineStart.LAZY) { rime.runOnReady(block) }
        runtimeOptionJobs.trySend(job)
    }

    private suspend fun updateRimeOption(api: RimeApi) {
        try {
            api.setRuntimeOption("soft_cursor", prefs.keyboard.useSoftCursor.getValue()) // 軟光標
        } catch (e: Exception) {
            Timber.e(e)
        }
    }

    // 亮屏/熄屏通知 AI 重排：经 Rime 选项 screen_off 传给原生管线，再转给常驻推理进程（熄屏后更快卸载模型）
    private val screenStateReceiver =
        object : BroadcastReceiver() {
            override fun onReceive(context: Context?, intent: Intent?) {
                when (intent?.action) {
                    Intent.ACTION_SCREEN_OFF -> {
                        AiBackends.onScreenStateChanged(this@TrimeInputMethodService, screenOn = false)
                        enqueueRuntimeOptions { setRuntimeOption("screen_off", true) }
                    }
                    Intent.ACTION_SCREEN_ON -> {
                        AiBackends.onScreenStateChanged(this@TrimeInputMethodService, screenOn = true)
                        enqueueRuntimeOptions { setRuntimeOption("screen_off", false) }
                    }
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
        // 已配对过设备时启动同步服务，电脑随时可以发起同步（ime-201）
        lifecycleScope.launch(Dispatchers.IO) { com.osfans.trime.suzu.sync.SuzuSync.startIfPaired(this@TrimeInputMethodService) }
        lifecycleScope.launch {
            runtimeOptionJobs.consumeEach { it.join() }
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
            shizukuDark = HostAppearance::query,
            sdkInt = Build.VERSION.SDK_INT,
            shizukuAvailable = { AiDaemonLauncher.readyWithin(500) },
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
            rawInputProvider = { engineGateway.snapshot.value.rawInput },
            onReadOptions = { names -> keyboardCore.readOptions(names) },
            onAttachPrefs = { startPrefRelay() },
            onDetachPrefs = { stopPrefRelay() },
            scope = coreScope,
        )

        keyboardCore = KeyboardCore.create(
            editor = editorPort,
            engine = engineGateway,
            hostColors = hostColorSource,
            hostColorCache = hostColorCache,
            renderer = keyboardRenderer,
            prefs = prefsPort,
            effects = effects,
            clock = Clock { SystemClock.uptimeMillis() },
            scope = coreScope,
            config = SessionConfig(
                followHostColors = { followHostColors(prefs) },
                initialNight = resources.configuration.isNightMode(),
                fixedAppDark = { pkg -> appColors.effective(pkg, prefs.keyboard.colorMode.getValue()) },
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
        SuzuPredict.inputConnection = { currentInputConnection }
        SuzuFix.requestLookup = { keyboardCore.session.requestOption("suzu_fix_lookup", true) }

        // ensure theme and color managers are initialized after rime is ready (for panels/inline suggestions until stage 6)
        lifecycleScope.launch {
            rime.runOnReady {
                ThemeManager.init(resources.configuration)
            }
        }
        InputFeedbackManager.init(this)
        // 本机字体画不出的字：只在 App 版本或系统指纹变了时重扫（后台线程），供原生管线隐藏会显示成方框的候选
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
        if (diff and keyboardUiModeMask != diff) {
            super.onConfigurationChanged(newConfig)
        }
        if (diff and ActivityInfo.CONFIG_ORIENTATION != 0) {
            keyboardRenderer.inputView?.updateKeyboardSize()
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
        // 首次由 AndroidKeyboardRenderer.create() 设置；屏幕旋转等配置变更重建窗口时，把已有视图重新挂回
        val view = if (::keyboardRenderer.isInitialized) keyboardRenderer.inputView else null
        (view?.parent as? ViewGroup)?.removeView(view)
        return view
    }

    override fun setInputView(view: View) {
        (view.parent as? ViewGroup)?.removeView(view)
        super.setInputView(view)
        if (deploying) keyboardRenderer.inputView?.setDeploying(true)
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

    private var lastEditorPackage: String? = null

    override fun onStartInput(
        attribute: EditorInfo,
        restarting: Boolean,
    ) {
        Timber.d("onStartInput: restarting=$restarting")
        val spec = EditorSpec.from(attribute)
        if (lastEditorPackage != spec.packageName) {
            keyboardRenderer.inputView?.clearInlineSuggestions()
            lastEditorPackage = spec.packageName
        }
        keyboardCore.startInput(spec, restarting)
        val isNullType = attribute.inputType and InputType.TYPE_MASK_CLASS == InputType.TYPE_NULL
        enqueueRuntimeOptions {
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
    private val hostColorCache by lazy { PrefsHostColorCache(this) }

    @RequiresApi(Build.VERSION_CODES.R)
    override fun onCreateInlineSuggestionsRequest(uiExtras: Bundle): InlineSuggestionsRequest? {
        if (!inlineSuggestions) return null
        val pkg = currentInputEditorInfo?.packageName.orEmpty()
        val mode = prefs.keyboard.colorMode.getValue()
        val fixed = appColors.effective(pkg, mode)
        val adaptive = fixed == null && pkg.isNotBlank() && followHostColors(prefs)
        val night = resources.configuration.isNightMode()
        val host = if (adaptive) hostColorCache.get(pkg, night) else null
        val dark = fixed ?: ThemeSelector.isDark(mode, night, host)
        val scheme = BuiltinThemes.scheme(dark, prefs.keyboard.keyBackground.getValue())
        val colors = ThemeScope(BuiltinTheme.theme).apply { updateScheme(scheme) }.colors
        return InlineSuggestions.createRequest(this, colors, adaptive || fixed != null)
    }

    @RequiresApi(Build.VERSION_CODES.R)
    override fun onInlineSuggestionsResponse(response: InlineSuggestionsResponse): Boolean =
        keyboardRenderer.inputView?.handleInlineSuggestions(response) ?: false

    override fun onStartInputView(
        attribute: EditorInfo,
        restarting: Boolean,
    ) {
        AiBackends.onInputVisibilityChanged(this, visible = true)
        Timber.d("onStartInputView: restarting=$restarting")
        InputFeedbackManager.startInput()
        enqueueRuntimeOptions {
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
        AiBackends.onInputVisibilityChanged(this, visible = false)
        Timber.d("onFinishInputView: finishingInput=$finishingInput")
        keyboardCore.finishInputView()
        SuzuAppContext.clear()
        InputFeedbackManager.finishInput()
    }

    override fun onEvaluateFullscreenMode(): Boolean = false

    private var showingDialog: Dialog? = null

    /** 重新部署进行中：键盘盖上遮罩，重复点击忽略 */
    private var deploying = false

    private fun setDeploying(value: Boolean) {
        deploying = value
        if (::keyboardRenderer.isInitialized) keyboardRenderer.inputView?.setDeploying(value)
    }

    override fun updateConfig() {
        if (deploying) return
        setDeploying(true)
        rime.launchOnReady { api ->
            // 维护在后台线程进行，先订阅部署结果，再触发重新部署
            val finished = lifecycleScope.async(start = CoroutineStart.UNDISPATCHED) {
                withTimeoutOrNull(DEPLOY_TIMEOUT_MS) {
                    api.messageFlow.first {
                        it is RimeMessage.DeployMessage && it.data != RimeMessage.DeployMessage.State.Start
                    }
                }
            }
            try {
                api.updateConfig()
                finished.await()
            } finally {
                finished.cancel()
                // 部署结果由通知显示（成功、失败和失败日志入口），这里不再弹 Toast
                lifecycleScope.launch { setDeploying(false) }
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
            if (showingDialog === dialog) showingDialog = null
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

/** 重新部署最多等这么久，超时也撤掉遮罩，避免键盘一直不能用 */
private const val DEPLOY_TIMEOUT_MS = 60_000L
