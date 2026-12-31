/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import com.osfans.trime.suzu.ai.PleromaCore
import com.osfans.trime.util.appContext
import com.osfans.trime.R
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.view.Gravity
import android.view.HapticFeedbackConstants
import android.widget.TextView
import android.widget.Toast
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.AppAiConnection
import org.json.JSONObject

object AiStatusButtonAction {
    const val TOGGLE = "ai_toggle"
}

internal fun loadedModelName(
    name: String,
    hash: String,
    unknown: () -> String = { appContext.getString(R.string.suzu_unknown_model) },
): String =
    when {
        hash.isEmpty() -> name.ifBlank(unknown)
        else -> SuzuModels.titleForHash(hash) ?: "${name.ifBlank(unknown)}·$hash"
    }

/**
 * 组合推理时长按显示的名称。fusion 是推理服务状态里的 fusion 字段（核心的 fusion_status_json），
 * 只在两个模型都已加载（loaded.mode 为 fused）时返回 label，否则返回 null，按单模型显示
 */
internal fun fusedModelName(
    fusion: org.json.JSONObject?,
    label: () -> String,
): String? {
    val loaded = fusion?.optJSONObject("loaded") ?: return null
    return if (loaded.optString("mode") == "fused") label() else null
}

/**
 * AI 推理服务的状态指示和手动启停。读用户目录里的 ai_status.json。
 * 颜色表示开关与健康，实心/空心表示模型在不在内存里：
 *   绿● 在线（点 = 关闭）；绿○ 开着但模型已卸载（点 = 立即加载）；黄◐ 加载中/启动中/重启中；
 *   灰○ 已关闭（点 = 开启）；红● 推理服务不在或已停止（点 = 重新启动）。
 * 点一下立刻有触感和动画；长按：看详情。设置里关闭 AI 重排时不显示。
 * [onSetEnabled] 将徽标确认的目标值同步到当前输入方案。
 */
class AiStatusButton(
    context: Context,
    private val onSetEnabled: (Boolean) -> Unit,
) : TextView(context) {
    private val handler = Handler(Looper.getMainLooper())
    private var detail = ""

    // 点击后等待守护进程真正切换完成：目标状态 + 截止时间
    private var pendingTarget: Boolean? = null
    private var pendingUntil = 0L
    private var animationStartedAt: Long? = null

    // 推理服务离线时，点一下 = 重新启动它；启动期间显示"启动中"
    private var offlineNow = false
    private var startingUntil = 0L
    private var appWaitingSince: Long? = null

    private var enableOnClick = true

    private val tick = Runnable {
        refresh()
        scheduleTick()
    }

    private fun scheduleTick() {
        handler.removeCallbacks(tick)
        handler.postDelayed(tick, if (pendingTarget != null || animationStartedAt != null) FAST_MS else POLL_MS)
    }

    init {
        text = "● AI"
        textSize = 14f
        typeface = Typeface.DEFAULT_BOLD
        gravity = Gravity.CENTER
        setPadding(dpToPx(6), 0, dpToPx(6), 0)
        visibility = GONE
        setOnClickListener {
            if (!isClickable) return@setOnClickListener
            performHapticFeedback(HapticFeedbackConstants.CONTEXT_CLICK)
            if (offlineNow) {
                info("点按徽标：offline=true")
                startService()
                return@setOnClickListener
            }
            val target = pendingTarget?.not() ?: enableOnClick
            info("点按徽标：target=$target pending=$pendingTarget")
            onSetEnabled(target)
            pendingTarget = target
            pendingUntil = SystemClock.uptimeMillis() + PENDING_MS
            pop()
            if (target) show(YELLOW, context.getString(R.string.suzu_ai_loading)) else show(GRAY, context.getString(R.string.suzu_ai_closing), "○ AI")
            scheduleTick()
        }
        setOnLongClickListener {
            refresh()
            scheduleTick()
            Toast.makeText(context, detail, Toast.LENGTH_LONG).show()
            true
        }
    }

    private fun dpToPx(dp: Int) = (dp * resources.displayMetrics.density).toInt()

    /** 弹一下：放大再回落，作为切换完成/开始的视觉反馈 */
    private fun pop() {
        animate().cancel()
        animate().scaleX(1.35f).scaleY(1.35f).setDuration(110).withEndAction {
            animate().scaleX(1f).scaleY(1f).setDuration(140).start()
        }.start()
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        info("徽标挂载")
        handler.post(tick)
    }

    override fun onDetachedFromWindow() {
        info("徽标卸载")
        handler.removeCallbacks(tick)
        animate().cancel()
        animationStartedAt = null
        super.onDetachedFromWindow()
    }

    private fun show(color: Int, detailText: String, glyph: String = "● AI") {
        if (color == YELLOW) {
            val now = SystemClock.uptimeMillis()
            val startedAt = animationStartedAt ?: now.also { animationStartedAt = it }
            val frame = (now - startedAt) / FAST_MS
            text = TRANSITION_FRAMES[(frame % TRANSITION_FRAMES.size).toInt()]
        } else {
            animationStartedAt = null
            text = glyph
        }
        setTextColor(color)
        detail = detailText
        isClickable = color != YELLOW
        visibility = VISIBLE
    }

    /** 用户点按离线的徽标：重新启动推理服务 */
    private fun startService() {
        if (AiBackends.locked || AiBackends.switching) return
        appWaitingSince = null
        startingUntil = SystemClock.uptimeMillis() + START_MS
        show(YELLOW, context.getString(R.string.suzu_ai_starting))
        pop()
        scheduleTick()
        info("点按启动推理服务")
        if (AiBackends.legacyShell) {
            AiBackends.attach(context)
            return
        }
        // 成功时徽标变绿即可，只在失败时提示原因
        AiBackends.switchTo(context, AiBackends.current(context)) { msg ->
            if (AppAiConnection.readyPid <= 0) Toast.makeText(context, msg, Toast.LENGTH_LONG).show()
        }
    }

    // 完成：弹一下并轻震一下确认；不弹提示（徽标颜色已经说明了状态）。超时放弃等待时安静收尾
    private fun finishPending(quiet: Boolean = false) {
        pendingTarget = null
        if (!quiet) {
            pop()
            performHapticFeedback(HapticFeedbackConstants.CONFIRM)
        }
    }

    private fun refresh() {
        // 设置页关闭了 AI 重排：不显示徽标，也不自动启动 AI 服务
        if (!SuzuFeatures.aiMaster) {
            animationStartedAt = null
            visibility = GONE
            return
        }
        if (AiBackends.locked) {
            animationStartedAt = null
            visibility = GONE
            return
        }
        if (AiBackends.switching) {
            offlineNow = true
            show(YELLOW, context.getString(R.string.suzu_ai_switching))
            return
        }
        val f = DataManager.userDataDir.resolve("ai_status.json")
        val appService = !AiBackends.legacyShell
        val j =
            try {
                JSONObject(f.readText())
            } catch (e: Exception) {
                null
            }
        val age = if (j != null) System.currentTimeMillis() / 1000 - j.optLong("ts", 0) else Long.MAX_VALUE
        // 守护进程退出时最后写一份 state=stopped：时间戳虽新，进程已经不在，按离线处理
        val stopped = j?.optString("state") == "stopped"
        // 应用内推理暂由旧版守护进程代管（[AiBackends.legacyShell]）时，按旧守护进程的状态显示
        val sameHost = if (appService) {
            AppAiConnection.readyPid > 0 && j?.optString("host") == "app" && j.optInt("pid") == AppAiConnection.readyPid
        } else j?.optString("host") != "app"
        val fresh = j != null && age <= STALE_S && !stopped && sameHost
        if (fresh || !appService) appWaitingSince = null
        if (fresh) startingUntil = 0L
        val enabled = j?.optBoolean("enabled", true) ?: true
        val loaded = j?.optBoolean("model_loaded") ?: false
        val loading = j?.optJSONObject("engine")?.optString("state") == "loading"
        if (fresh) {
            val standby = enabled && !loaded && !loading && j.optString("role") != "supervisor"
            enableOnClick = !enabled || standby
        }

        offlineNow = !fresh
        // 点击之后：状态文件还没追上之前，显示"进行中"，追上了就收尾；超时或掉线则放弃等待，按真实状态显示
        pendingTarget?.let { target ->
            val done = fresh && enabled == target && (!target || loaded)
            when {
                !fresh -> finishPending(quiet = true)
                done -> finishPending()
                SystemClock.uptimeMillis() > pendingUntil -> finishPending(quiet = true)
                else -> {
                    if (target) {
                        show(YELLOW, context.getString(R.string.suzu_ai_loading))
                    } else {
                        show(GRAY, context.getString(R.string.suzu_ai_closing), "○ AI")
                    }
                    return
                }
            }
        }

        if (!fresh) {
            val now = SystemClock.uptimeMillis()
            // 恢复由连接管理器负责，这里只显示原因
            AppAiConnection.problem?.let {
                appWaitingSince = null
                show(RED, it)
                return
            }
            if (appService && AppAiConnection.isBound()) {
                if (AppAiConnection.isPreparing) {
                    appWaitingSince = null
                    show(YELLOW, context.getString(R.string.suzu_ai_starting))
                    return
                }
                // Android 会在保留绑定的情况下重建服务，等新进程写出状态文件。
                val since = appWaitingSince ?: now.also { appWaitingSince = it }
                if (now - since < START_MS) {
                    val status = if (j?.optString("host") == "app") R.string.suzu_ai_restarting else R.string.suzu_ai_starting
                    show(YELLOW, context.getString(status))
                    return
                }
            } else if (now < startingUntil) {
                show(YELLOW, context.getString(R.string.suzu_ai_starting))
                return
            }
        }

        // 长按详情用 Toast 显示：第一行是状态，第二行只在需要用户操作时写怎么做。
        // 内存、耗时、重启次数等诊断数字不放这里，见“功能状态”页
        val model = j?.optJSONObject("model")
        val modelName = j?.optJSONObject("fusion")?.let { f ->
            fusedModelName(f) {
                val preset = PleromaCore.selection()?.preset.orEmpty()
                context.getString(R.string.suzu_ai_fused_name, preset.ifBlank { context.getString(R.string.suzu_pleroma_custom) })
            }
        } ?: loadedModelName(model?.optString("name").orEmpty(), model?.optString("sha256_prefix").orEmpty())
        when {
            fresh && !enabled ->
                show(GRAY, context.getString(R.string.suzu_ai_off), "○ AI")
            !fresh ->
                show(
                    RED,
                    context.getString(if (stopped) R.string.suzu_ai_stopped else R.string.suzu_ai_offline) + "\n" +
                        context.getString(R.string.suzu_ai_tap_restart_app),
                )
            j.optString("role") == "supervisor" ->
                show(YELLOW, context.getString(R.string.suzu_ai_restarting))
            loaded ->
                show(GREEN, context.getString(R.string.suzu_ai_online, modelName))
            loading ->
                show(YELLOW, context.getString(R.string.suzu_ai_loading))
            else ->
                show(GREEN, context.getString(R.string.suzu_ai_standby), "○ AI")
        }
    }

    private fun info(msg: String) = Log.i("SuzuAi", msg)

    companion object {
        private const val POLL_MS = 5000L
        private const val FAST_MS = 400L
        private const val PENDING_MS = 15000L
        private const val START_MS = 20000L
        private const val STALE_S = 15
        private val TRANSITION_FRAMES = arrayOf("○ AI", "◐ AI", "◑ AI")
        private val GREEN = Color.rgb(0x2E, 0xA0, 0x43)
        private val GRAY = Color.rgb(0x8A, 0x8A, 0x8A)
        private val YELLOW = Color.rgb(0xD9, 0xA4, 0x06)
        private val RED = Color.rgb(0xD1, 0x24, 0x2F)
    }
}
