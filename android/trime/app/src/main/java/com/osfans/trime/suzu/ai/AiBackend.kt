/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import android.app.ActivityManager
import android.content.Context
import com.osfans.trime.TrimeApplication
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.AiDaemonLauncher
import com.osfans.trime.suzu.SuzuAsset
import com.osfans.trime.suzu.SuzuAssets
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
 * 客户端库 librime_llm.so 与 Lua 不区分，所以切换不用重装，也不用重新部署。同一时间只让一种方案在跑：
 * 端口只有一个，切换时先停旧的再起新的。
 *
 */
enum class AiBackend(
    val id: String,
    val title: String,
    val summary: String,
    /** 选择列表里标题旁的小标签 */
    val badge: String? = null,
) {
    // 列表按这个顺序显示，默认的放第一个

    /** 默认：应用自己的推理服务，独立进程 :suzu_ai 里的绑定服务，进程的重启交给 Android */
    APP_SERVICE("app", "应用内推理", "默认方式，无需 Shizuku，由系统管理推理进程"),

    /** 同上，加 BIND_IMPORTANT，推理线程优先级提到 THREAD_PRIORITY_DISPLAY。实测与默认差别在 1～2 ms 内 */
    APP_SERVICE_BOOSTED("app_boosted", "高优先级推理", "无需 Shizuku，提高进程及线程优先级", badge = "实验性"),

    /** 0.6.1 及以前的方式：Shizuku 以 shell 身份拉起 rimellmd（监督进程 + 工作进程），重启设备后要重新经 Shizuku 启动 */
    SHIZUKU("shizuku", "Shizuku 守护进程", "需要 Shizuku，重启设备后需重新启动 Shizuku"),
    ;

    val isAppService get() = this != SHIZUKU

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
        AppAiConnection.unbind()
    }

    /** 所有入口在主线程调用。新选择取消旧切换，已经发出的 shell 命令按提交顺序执行。 */
    fun switchTo(context: Context, target: AiBackend, onDone: (String) -> Unit) {
        if (locked) {
            onDone("请先解锁设备")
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
                "切换失败（${e.javaClass.simpleName}）"
            }
            AiEvents.append(app, message)
            transition = null
            onDone(message)
        }
        transition = job
        job.start()
    }

    private suspend fun change(app: Context, target: AiBackend): String {
        if (target.isAppService && !SuzuAssets.isInstalled(SuzuAsset.Model)) return "请先在模型页下载 Suzu 模型"
        val old = current(app)
        AiEvents.append(app, "switch ${old.id} -> ${target.id}")
        AppAiConnection.unbind()
        val exited = withTimeoutOrNull(10_000) {
            val am = app.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val name = app.packageName + AppAiService.PROCESS_SUFFIX
            while (withContext(Dispatchers.IO) { am.runningAppProcesses?.any { it.processName == name } == true }) delay(150)
            true
        }
        if (exited == null) return "应用内推理进程尚未退出，请稍后重试"

        val shellReady = AiDaemonLauncher.availability() == AiDaemonLauncher.Availability.READY
        if (shellReady && (target.isAppService || old == AiBackend.SHIZUKU)) {
            val stop = AiDaemonLauncher.stop()
            if (stop is AiDaemonLauncher.Result.Failed) return stop.reason
        }
        if (target.isAppService && withContext(Dispatchers.IO) { PortProbe.occupied() }) {
            return "推理端口仍被占用，请确认 Shizuku 已授权并停止旧服务后重试"
        }
        prefs(app).edit().putString(KEY, target.id).apply()
        legacyShell = false
        if (target.isAppService) {
            if (!imeActive) return "已保存${target.title}，启用输入法后启动"
            if (!AppAiConnection.bind(app, target)) return AppAiConnection.problem ?: "绑定推理服务失败"
        } else {
            if (!shellReady) return "已保存 Shizuku 方案，Shizuku 就绪后点按 AI 徽标启动"
            val start = AiDaemonLauncher.startShell(app)
            if (start is AiDaemonLauncher.Result.Failed) return start.reason
        }

        return withTimeoutOrNull(15_000) {
            while (true) {
                if (target.isAppService) {
                    if (!imeActive) return@withTimeoutOrNull "已保存${target.title}，启用输入法后启动"
                    // 等待期间输入法可能已销毁又重新创建。
                    if (!AppAiConnection.isBound() && AppAiConnection.problem == null) AppAiConnection.bind(app, target)
                    AppAiConnection.problem?.let { return@withTimeoutOrNull it }
                    if (AppAiConnection.readyPid > 0) break
                } else if (withContext(Dispatchers.IO) { PortProbe.owner(DataManager.userDataDir)?.host == "shell" }) break
                delay(200)
            }
            if (old == target) "已重新启动 AI 服务" else "已切换到${target.title}"
        } ?: "已保存${target.title}，尚未确认服务就绪，请查看 AI 徽标"
    }
}
