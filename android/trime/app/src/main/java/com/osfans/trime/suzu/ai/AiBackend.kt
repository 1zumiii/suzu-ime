/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import androidx.annotation.StringRes
import com.osfans.trime.util.appContext
import com.osfans.trime.R
import android.app.ActivityManager
import android.content.Context
import com.osfans.trime.TrimeApplication
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.SuzuAsset
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.suzu.SuzuFeatures
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

/**
 * AI 重排的推理由谁来跑。两种方案说同一套线路协议（127.0.0.1:17920、用户目录里的 llm_token 与 ai_status.json），
 * 客户端（并在 librime_jni.so 里）与流水线不区分，所以切换不用重装，也不用重新部署。同一时间只让一种方案在跑：
 * 端口只有一个，切换时先停旧的再起新的。
 *
 */
enum class AiBackend(
    val id: String,
    @StringRes private val titleRes: Int,
    @StringRes private val summaryRes: Int,
    /** 选择列表里标题旁的小标签 */
    @StringRes private val badgeRes: Int = 0,
) {
    // 列表按这个顺序显示，默认的放第一个

    /** 默认：应用自己的推理服务，独立进程 :suzu_ai 里的绑定服务，进程的重启交给 Android */
    APP_SERVICE("app", R.string.suzu_backend_app, R.string.suzu_backend_app_summary),

    /** 同上，加 BIND_IMPORTANT，推理线程优先级提到 THREAD_PRIORITY_DISPLAY。实测与默认差别在 1～2 ms 内 */
    APP_SERVICE_BOOSTED("app_boosted", R.string.suzu_backend_boosted, R.string.suzu_backend_boosted_summary, R.string.suzu_badge_experimental),

    /** 0.6.1 及以前的方式：Shizuku 以 shell 身份拉起 rimellmd（监督进程 + 工作进程），重启设备后要重新经 Shizuku 启动 */
    SHIZUKU("shizuku", R.string.suzu_backend_shizuku, R.string.suzu_backend_shizuku_summary),
    ;

    val isAppService get() = this != SHIZUKU

    val title: String get() = appContext.getString(titleRes)
    val summary: String get() = appContext.getString(summaryRes)
    val badge: String? get() = if (badgeRes != 0) appContext.getString(badgeRes) else null

    companion object {
        val DEFAULT = APP_SERVICE

        fun fromId(id: String?) = entries.firstOrNull { it.id == id } ?: DEFAULT
    }
}

object AiBackends {
    private const val PREFS = "suzu_ai_backend"
    private const val KEY = "backend"
    private val scope = MainScope()
    private var transition: Job? = null
    private var imeActive = false
    val switching get() = transition?.isActive == true

    /**
     * 选了应用内推理，但端口仍被旧版 Shizuku 守护进程占着、又没法经 Shizuku 停掉它（多见于从 0.6.1 升级）。
     * 这时不启动应用内服务（免得两份模型同时占内存），AI 先由旧守护进程提供，协议相同照常可用。
     * 旧守护进程随手机重启消失，之后打开键盘时自动接上应用内推理。
     */
    var legacyShell = false
        private set
    val locked get() = TrimeApplication.getInstance().isDirectBootMode

    private fun prefs(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    fun current(context: Context): AiBackend {
        // 解锁前用户目录不可读，应用内推理读不到模型，不绑定（按 Shizuku 方案处理即什么都不做）
        if (locked) return AiBackend.SHIZUKU
        return AiBackend.fromId(prefs(context).getString(KEY, null))
    }

    fun onImeCreate(context: Context) {
        imeActive = true
        if (locked) return
        val app = context.applicationContext
        // 还没选过（新装，或从 0.6.1 及以前升级）：一律用默认的应用内推理
        if (!prefs(app).contains(KEY)) prefs(app).edit().putString(KEY, AiBackend.DEFAULT.id).apply()
        if (current(app).isAppService && !switching) attach(app)
    }

    fun onInputVisibilityChanged(context: Context, visible: Boolean) {
        AppAiConnection.inputVisible = visible
        if (visible) attachIfNeeded(context)
    }

    fun onScreenStateChanged(context: Context, screenOn: Boolean) {
        AppAiConnection.updateMonitoring()
        if (screenOn && AppAiConnection.inputVisible) attachIfNeeded(context)
    }

    private fun attachIfNeeded(context: Context) {
        if (imeActive && SuzuFeatures.aiMaster && current(context).isAppService && AppAiConnection.problem == null) {
            attach(context)
        }
    }

    /**
     * 绑定应用内推理服务。先看端口：旧版 Shizuku 守护进程占着时，Shizuku 可用就先停掉它；
     * 不可用就记为 [legacyShell]，暂不绑定，下次打开键盘或点 AI 徽标时再看。
     */
    fun attach(context: Context) {
        val app = context.applicationContext
        if (locked || switching || AppAiConnection.isBound()) return
        val job = scope.launch(start = CoroutineStart.LAZY) {
            val shell = withContext(Dispatchers.IO) { PortProbe.owner(DataManager.userDataDir)?.host == "shell" }
            if (shell && AiDaemonLauncher.availability() == AiDaemonLauncher.Availability.READY) {
                val stop = AiDaemonLauncher.stop()
                AiEvents.append(app, "attach: stop legacy shell -> $stop")
            }
            val stillShell = shell && withContext(Dispatchers.IO) { PortProbe.owner(DataManager.userDataDir)?.host == "shell" }
            legacyShell = stillShell
            transition = null
            val backend = current(app)
            if (!stillShell && imeActive && backend.isAppService) AppAiConnection.bind(app, backend)
            AiEvents.append(app, "attach shell=$shell legacy=$stillShell")
        }
        // 判断期间按“正在切换”处理，AI 徽标不会抢先绑定
        transition = job
        job.start()
    }

    fun onImeDestroy() {
        imeActive = false
        AppAiConnection.inputVisible = false
        AppAiConnection.unbind()
    }

    /** 所有入口在主线程调用。新选择取消旧切换，已经发出的 shell 命令按提交顺序执行。 */
    fun switchTo(context: Context, target: AiBackend, onDone: (String) -> Unit) {
        if (locked) {
            onDone(context.getString(R.string.suzu_ai_unlock_first))
            return
        }
        val app = context.applicationContext
        transition?.cancel()
        val job = scope.launch(start = CoroutineStart.LAZY) {
            val message = try {
                change(app, target)
            } catch (e: kotlinx.coroutines.CancellationException) {
                throw e
            } catch (e: Exception) {
                app.getString(R.string.suzu_ai_switch_failed, e.javaClass.simpleName)
            }
            AiEvents.append(app, message)
            transition = null
            onDone(message)
        }
        transition = job
        job.start()
    }

    private suspend fun change(app: Context, target: AiBackend): String {
        if (target.isAppService && !SuzuAssets.isInstalled(SuzuAsset.Model)) return app.getString(R.string.suzu_ai_need_model)
        val old = current(app)
        AiEvents.append(app, "switch ${old.id} -> ${target.id}")
        AppAiConnection.unbind()
        val exited = withTimeoutOrNull(10_000) {
            val am = app.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val name = app.packageName + AppAiService.PROCESS_SUFFIX
            while (withContext(Dispatchers.IO) { am.runningAppProcesses?.any { it.processName == name } == true }) delay(150)
            true
        }
        if (exited == null) return app.getString(R.string.suzu_ai_process_busy)

        val shellReady = AiDaemonLauncher.availability() == AiDaemonLauncher.Availability.READY
        if (shellReady && (target.isAppService || old == AiBackend.SHIZUKU)) {
            val stop = AiDaemonLauncher.stop()
            if (stop is AiDaemonLauncher.Result.Failed) return stop.reason
        }
        if (target.isAppService && withContext(Dispatchers.IO) { PortProbe.occupied() }) {
            return app.getString(R.string.suzu_ai_port_busy)
        }
        prefs(app).edit().putString(KEY, target.id).apply()
        legacyShell = false
        if (target.isAppService) {
            if (!imeActive) return app.getString(R.string.suzu_ai_saved_wait_ime, target.title)
            if (!AppAiConnection.bind(app, target)) return AppAiConnection.problem ?: app.getString(R.string.suzu_ai_bind_failed)
        } else {
            if (!shellReady) return app.getString(R.string.suzu_ai_saved_shizuku)
            val start = AiDaemonLauncher.startShell(app)
            if (start is AiDaemonLauncher.Result.Failed) return start.reason
        }

        if (target.isAppService) AppAiConnection.switchingProbe = true
        return try {
            withTimeoutOrNull(15_000) {
                while (true) {
                    if (target.isAppService) {
                        if (!imeActive) return@withTimeoutOrNull app.getString(R.string.suzu_ai_saved_wait_ime, target.title)
                        // 等待期间输入法可能已销毁又重新创建。
                        if (!AppAiConnection.isBound() && AppAiConnection.problem == null) AppAiConnection.bind(app, target)
                        AppAiConnection.problem?.let { return@withTimeoutOrNull it }
                        if (AppAiConnection.readyPid > 0) break
                    } else if (withContext(Dispatchers.IO) { PortProbe.owner(DataManager.userDataDir)?.host == "shell" }) break
                    delay(200)
                }
                if (old == target) app.getString(R.string.suzu_ai_restarted) else app.getString(R.string.suzu_ai_switched, target.title)
            } ?: app.getString(R.string.suzu_ai_saved_unconfirmed, target.title)
        } finally {
            if (target.isAppService) AppAiConnection.switchingProbe = false
        }
    }
}
