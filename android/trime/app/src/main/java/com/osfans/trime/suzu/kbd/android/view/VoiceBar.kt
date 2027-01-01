/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import android.content.Intent
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.TextView
import com.osfans.trime.R
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.bar.ui.ToolButton
import com.osfans.trime.ime.keyboard.KeyCommand
import com.osfans.trime.ime.keyboard.Nav
import com.osfans.trime.suzu.kbd.EditorSpec
import com.osfans.trime.suzu.kbd.KeyboardActions
import com.osfans.trime.suzu.kbd.android.from
import com.osfans.trime.suzu.kbd.android.view.panel.PanelHost
import com.osfans.trime.suzu.voice.VoiceInput
import com.osfans.trime.suzu.voice.VoiceModels
import com.osfans.trime.suzu.voice.VoicePermissionActivity
import com.osfans.trime.util.toast
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.launch
import splitties.dimensions.dp

/**
 * 听写（千言万语）时占用工具栏的一条：名字、声波和结束键，键盘留在原处。
 * 文字边说边写进输入框，一句说完换成纠错后的。下载模型也在这一条里完成。
 */
class VoiceBar(
    private val context: Context,
    private val scope: ThemeScope,
    private val host: PanelHost,
    private val actions: () -> KeyboardActions,
    private val onChange: () -> Unit,
) {
    var isOpen = false
        private set

    private var job: Job? = null
    private var started = false
    private var openedByHold = false

    private val label = TextView(context).apply {
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f)
        letterSpacing = 0.04f
        isSingleLine = true
        ellipsize = TextUtils.TruncateAt.END
        gravity = Gravity.CENTER_VERTICAL
    }
    private val wave = VoiceWave(context)
    private val end = ToolButton(context, R.drawable.ic_outline_cancel_24, scope).apply {
        setOnClickListener { if (VoiceInput.state.value == VoiceInput.State.Listening) VoiceInput.stop() else close() }
    }

    val root = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        setPadding(dp(14), 0, 0, 0)
        addView(label, LinearLayout.LayoutParams(WRAP_CONTENT, MATCH_PARENT))
        addView(wave, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f).apply { setMargins(dp(14), 0, dp(6), 0) })
        addView(end, LinearLayout.LayoutParams(dp(44), MATCH_PARENT))
        setOnClickListener { onTap() }
    }

    private val sink = object : VoiceInput.Sink {
        override fun partial(text: String) = actions().previewComposing(text)

        override fun sentence(text: String) = actions().commitPreview(text)

        override fun end() = actions().endPreview()
    }

    fun run(command: KeyCommand.Voice) {
        when (command) {
            KeyCommand.OpenVoice -> if (isOpen) onTap() else open()
            KeyCommand.HoldVoice -> {
                // 上一段还在识别时不算，免得误触把它的文字也丢掉
                openedByHold = !isOpen && VoiceInput.state.value != VoiceInput.State.Finishing
                VoiceModels.refresh()
                val ready = VoiceModels.state.value == VoiceModels.State.Ready
                when {
                    // 权限等松手时再问，误触不弹窗
                    ready && !VoiceInput.hasPermission -> Unit
                    !isOpen -> open()
                    ready -> listen()
                }
            }
            is KeyCommand.ReleaseVoice -> when {
                // 误触：录到的丢掉，当作普通的空格
                command.brief && openedByHold -> {
                    VoiceInput.cancel()
                    close()
                    actions().onKey(KeyCommand.Special(Nav.Space))
                }
                VoiceInput.state.value == VoiceInput.State.Listening -> VoiceInput.stop()
                !isOpen && !VoiceInput.hasPermission -> open()
            }
        }
    }

    private fun open() {
        VoiceModels.refresh()
        val ready = VoiceModels.state.value == VoiceModels.State.Ready
        when {
            host.getCurrentInputEditorInfo()?.let { EditorSpec.from(it).isPassword } == true -> {
                context.toast("密码框里不能用语音输入")
                return
            }
            ready && !VoiceInput.hasPermission -> {
                askPermission()
                return
            }
        }
        isOpen = true
        started = false
        refreshColors()
        if (ready) listen()
        job = host.scope.launch {
            launch { VoiceInput.levels.collect(wave::push) }
            combine(VoiceInput.state, VoiceModels.state) { voice, models -> voice to models }
                .collect { (voice, models) -> render(voice, models) }
        }
        onChange()
    }

    /** 收起这一条。还在听时先当作说完了 */
    fun close() {
        if (!isOpen) return
        isOpen = false
        job?.cancel()
        job = null
        root.removeCallbacks(closeLater)
        wave.mode = VoiceWave.Mode.Still
        VoiceInput.stop()
        onChange()
    }

    /** 有候选要显示，让出位置。听写时不让；下载在后台继续，再点话筒键能看到进度 */
    fun giveWay() {
        val state = VoiceInput.state.value
        if (state != VoiceInput.State.Listening && state != VoiceInput.State.Finishing) close()
    }

    private val closeLater = Runnable { close() }

    private fun listen() {
        started = true
        root.removeCallbacks(closeLater)
        VoiceInput.start(sink)
    }

    private fun askPermission() = host.startActivity(
        Intent(context, VoicePermissionActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
    )

    private fun onTap() {
        val models = VoiceModels.state.value
        when {
            models is VoiceModels.State.Downloading -> Unit
            models != VoiceModels.State.Ready -> VoiceModels.download()
            VoiceInput.state.value == VoiceInput.State.Listening -> VoiceInput.stop()
            VoiceInput.state.value == VoiceInput.State.Finishing -> Unit
            !VoiceInput.hasPermission -> askPermission()
            else -> listen()
        }
    }

    private fun render(voice: VoiceInput.State, models: VoiceModels.State) {
        val listening = voice == VoiceInput.State.Listening
        end.setIcon(if (listening) R.drawable.ic_baseline_check_circle_24 else R.drawable.ic_outline_cancel_24)
        end.contentDescription = if (listening) "说完了" else "关闭"
        label.text = when {
            models is VoiceModels.State.Downloading -> "正在准备语音模型 ${models.percent}%"
            models is VoiceModels.State.Failed -> "没下载成，点一下重试"
            models != VoiceModels.State.Ready ->
                "点一下下载语音模型，约 ${VoiceModels.downloadMb()} MB"
            !started -> "准备好了，点一下开始说"
            voice is VoiceInput.State.Failed -> voice.message
            else -> NAME
        }
        wave.mode = when {
            models is VoiceModels.State.Downloading -> VoiceWave.Mode.Progress(models.percent / 100f)
            models != VoiceModels.State.Ready || !started || voice is VoiceInput.State.Failed -> VoiceWave.Mode.Still
            listening -> VoiceWave.Mode.Live
            else -> VoiceWave.Mode.Settling
        }
        if (!started || models != VoiceModels.State.Ready) return
        if (voice == VoiceInput.State.Idle) root.post(closeLater)
        if (voice is VoiceInput.State.Failed) root.postDelayed(closeLater, FAILED_MS)
    }

    fun refreshColors() {
        label.setTextColor(scope.colors.candidateTextColor)
        wave.color = scope.colors.candidateTextColor
        end.refreshColors()
    }

    private companion object {
        const val NAME = "千言万语"
        const val FAILED_MS = 4_000L
    }
}
