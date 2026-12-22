// SPDX-FileCopyrightText: 2015 - 2026 Rime community
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.daemon

import android.app.PendingIntent
import android.content.Intent
import androidx.core.app.NotificationCompat
import com.osfans.trime.R
import com.osfans.trime.TrimeApplication
import com.osfans.trime.core.Rime
import com.osfans.trime.core.RimeApi
import com.osfans.trime.core.RimeLifecycle
import com.osfans.trime.core.RimeMessage
import com.osfans.trime.core.lifecycleScope
import com.osfans.trime.core.whenReady
import com.osfans.trime.ui.main.LogActivity
import com.osfans.trime.util.DeployNotification
import com.osfans.trime.util.appContext
import com.osfans.trime.util.readText
import com.osfans.trime.util.subprocess
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import splitties.systemservices.notificationManager
import timber.log.Timber
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

/**
 * Manage the singleton instance of [Rime]
 *
 * To use rime, client should call [createSession] to obtain a [RimeSession],
 * and call [destroySession] on client destroyed. Client should not leak the instance of [RimeApi],
 * and must use [RimeSession] to access rime functionalities.
 *
 * The instance of [Rime] always exists,but whether the dispatcher runs and callback works depend on clients, i.e.
 * if no clients are connected for [IDLE_STOP_MS], [Rime.finalize] will be called.
 *
 * Functions are thread-safe in this class.
 *
 * Adapted from [fcitx5-android/FcitxDaemon.kt](https://github.com/fcitx5-android/fcitx5-android/blob/364afb44dcf0d9e3db3d43a21a32601b2190cbdf/app/src/main/java/org/fcitx/fcitx5/android/daemon/FcitxDaemon.kt)
 */
object RimeDaemon {

    private val realRime by lazy { Rime() }

    // 避免增量构建时匿名委托类遗漏 RimeApi 的新增方法。
    private val rimeImpl: RimeApi get() = realRime

    private val sessions = mutableMapOf<String, RimeSession>()

    private val lock = ReentrantLock()

    // 最后一个会话断开后，等这么久没人再连上才关掉 Rime。切到私密空间、工作资料等其他用户的应用时，
    // 系统会解绑输入法服务，回来时再重建；立刻关掉的话，每次重建都要重新启动 Rime，弹一次部署通知。
    private const val IDLE_STOP_MS = 30 * 60 * 1000L

    private var pendingStop: Job? = null

    private fun establish(name: String) = object : RimeSession {
        private inline fun <T> ensureEstablished(block: () -> T) = if (name in sessions) {
            block()
        } else {
            throw IllegalStateException("Session $name is not established")
        }

        override fun <T> run(block: suspend RimeApi.() -> T): T = ensureEstablished {
            runBlocking { block(rimeImpl) }
        }

        override suspend fun <T> runOnReady(block: suspend RimeApi.() -> T): T = ensureEstablished {
            realRime.lifecycle.whenReady { block(rimeImpl) }
        }

        override fun runIfReady(block: suspend RimeApi.() -> Unit) {
            ensureEstablished {
                if (realRime.isReady) {
                    realRime.lifecycleScope.launch {
                        block(rimeImpl)
                    }
                }
            }
        }

        override val lifecycleScope: CoroutineScope
            get() = realRime.lifecycle.lifecycleScope
    }

    fun createSession(name: String): RimeSession = lock.withLock {
        if (name in sessions) {
            return@withLock sessions.getValue(name)
        }
        pendingStop?.cancel()
        pendingStop = null
        if (realRime.lifecycle.currentState == RimeLifecycle.State.STOPPED) {
            Timber.d("RimeDaemon start rime")
            realRime.startup()
        }
        val session = establish(name)
        sessions[name] = session
        return@withLock session
    }

    fun destroySession(name: String): Unit = lock.withLock {
        if (name !in sessions) {
            return
        }
        sessions -= name
        if (sessions.isEmpty()) {
            pendingStop?.cancel()
            // 关引擎要阻塞等 Rime 线程把手头的任务做完，放到后台线程，免得卡住主线程
            pendingStop = TrimeApplication.getInstance().coroutineScope.launch(Dispatchers.IO) {
                delay(IDLE_STOP_MS)
                lock.withLock {
                    if (sessions.isEmpty()) {
                        Timber.d("RimeDaemon stop rime")
                        realRime.finalize()
                    }
                }
            }
        }
    }

    /**
     * Reuse a session for remote service
     */
    fun getFirstSessionOrNull() = sessions.firstNotNullOfOrNull { it.value }

    private var restartId = 0

    init {
        DeployNotification.ensureChannel()
        TrimeApplication.getInstance().coroutineScope.launch {
            realRime.messageFlow.collect {
                handleRimeMessage(it)
            }
        }
    }

    private inline fun sendNotification(
        id: Int,
        buildAction: NotificationCompat.Builder.() -> Unit,
    ) {
        val builder =
            NotificationCompat
                .Builder(appContext, DeployNotification.CHANNEL_ID)
                .setContentTitle(appContext.getString(R.string.rime_daemon))
        builder.buildAction()
        builder.build().let { notificationManager.notify(id, it) }
    }

    /**
     * Restart Rime instance to deploy while keep the session
     */
    fun restartRime(fullCheck: Boolean = false) = lock.withLock {
        val id = restartId++
        if (!fullCheck) {
            sendNotification(id) {
                setSmallIcon(R.drawable.ic_baseline_sync_24)
                setContentTitle(appContext.getString(R.string.rime_daemon))
                setContentText(appContext.getString(R.string.restarting_rime))
                setOngoing(true)
                setProgress(100, 0, true)
                setPriority(NotificationCompat.PRIORITY_HIGH)
            }
        }
        realRime.finalize()
        realRime.startup()
        TrimeApplication.getInstance().coroutineScope.launch {
            realRime.lifecycle.whenReady {
                notificationManager.cancel(id)
            }
        }
    }

    fun stopRime() {
        realRime.finalize()
    }

    /**
     * 关掉 Rime 再执行 [block]，结束后重新启动。用于覆盖用户词等引擎打开着的文件。
     * Rime 正在启动或部署时无法安全关闭，直接报错，由调用方提示失败，不在引擎运行中改文件。
     */
    fun <T> withRimeStopped(block: () -> T): T = lock.withLock {
        val wasRunning = realRime.lifecycle.currentState != RimeLifecycle.State.STOPPED
        if (wasRunning) {
            realRime.finalize()
            check(realRime.lifecycle.currentState == RimeLifecycle.State.STOPPED) { "Rime is busy" }
        }
        try {
            block()
        } finally {
            if (wasRunning) realRime.startup()
        }
    }

    /** 提示过“正在部署”，还没有结果。只在收消息的协程里用 */
    private var deployShown = false

    private suspend fun handleRimeMessage(it: RimeMessage<*>) {
        if (it is RimeMessage.DeployMessage) {
            when (it.data) {
                RimeMessage.DeployMessage.State.Start -> {
                    deployShown = true
                    DeployNotification.showProgress()
                    withContext(Dispatchers.IO) { subprocess("logcat", "--clear") }
                }

                RimeMessage.DeployMessage.State.Success -> {
                    // 启动时很快就好的那种没提示过“正在部署”，结果也不提示
                    if (deployShown) DeployNotification.showSuccess()
                    deployShown = false
                }

                RimeMessage.DeployMessage.State.Failure -> {
                    // 读日志要等子进程结束，不在主线程上做
                    val log = withContext(Dispatchers.IO) {
                        runCatching {
                            subprocess("logcat", "-v", "brief", "-s", "rime.trime:W", "-d").readText()
                        }.getOrDefault("")
                    }
                    val intent =
                        Intent(appContext, LogActivity::class.java).apply {
                            flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK
                            putExtra(LogActivity.FROM_DEPLOY, true)
                            putExtra(LogActivity.DEPLOY_FAILURE_TRACE, log)
                        }
                    val pendingIntent =
                        PendingIntent.getActivity(
                            appContext,
                            0,
                            intent,
                            PendingIntent.FLAG_ONE_SHOT or PendingIntent.FLAG_IMMUTABLE,
                        )
                    DeployNotification.showFailure(pendingIntent)
                }
            }
        }
    }
}
