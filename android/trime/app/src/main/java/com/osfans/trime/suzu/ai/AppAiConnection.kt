/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import com.osfans.trime.util.appContext
import com.osfans.trime.R
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.PowerManager
import android.os.Process
import android.os.SystemClock
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.SuzuFeatures
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

internal object AppAiConnection : AppAiConnectionManager() {
    private val clientLoaded by lazy { runCatching { System.loadLibrary("rime_jni") }.isSuccess }

    override suspend fun probe(pid: Int): ProbeResult = withContext(Dispatchers.IO) {
        val owner = PortProbe.owner(DataManager.userDataDir)
        val timeouts = if (owner?.host == "app" && owner.pid == pid && clientLoaded) nativeTimeoutStreak(owner.token) else 0
        ProbeResult(owner, timeouts)
    }

    override fun killProcess(pid: Int) = Process.killProcess(pid)

    @JvmStatic
    private external fun nativeTimeoutStreak(token: String): Int
}

/** 绑定、生命周期回调和恢复决策均在主线程处理。 */
internal abstract class AppAiConnectionManager {
    protected data class ProbeResult(val owner: PortProbe.Owner?, val timeouts: Int = 0)

    protected abstract suspend fun probe(pid: Int): ProbeResult

    protected abstract fun killProcess(pid: Int)

    private val scope = MainScope()
    private var binding: Binding? = null
    var readyPid = 0
        private set
    var problem: String? = null
        private set

    var inputVisible = false
        set(visible) {
            if (field == visible) return
            field = visible
            updateMonitoring()
        }

    var switchingProbe = false
        set(active) {
            if (field == active) return
            field = active
            updateMonitoring()
        }

    val isPreparing: Boolean
        get() = binding?.isPreparing == true

    fun updateMonitoring() {
        binding?.updateMonitoring()
    }

    fun isBound() = binding != null

    fun bind(context: Context, backend: AiBackend) = bind(context, backend, STALL_MS)

    private fun bind(context: Context, backend: AiBackend, retryDelayMs: Long): Boolean {
        if (binding != null) return true
        val app = context.applicationContext
        val next = Binding(app, backend, retryDelayMs)
        val intent = Intent(app, AppAiService::class.java)
            .putExtra(AppAiService.EXTRA_RIME_DIR, DataManager.userDataDir.absolutePath)
            .putExtra(AppAiService.EXTRA_BOOSTED, backend == AiBackend.APP_SERVICE_BOOSTED)
            .putExtra(AppAiService.EXTRA_PLEROMA, PleromaCore.loadJson())
        val flags = Context.BIND_AUTO_CREATE or
            (if (backend == AiBackend.APP_SERVICE_BOOSTED) Context.BIND_IMPORTANT else 0)
        problem = null
        binding = next
        val ok = runCatching { app.bindService(intent, next, flags) }.getOrDefault(false)
        if (ok) {
            next.updateMonitoring()
        } else {
            unbind()
            problem = appContext.getString(R.string.suzu_ai_bind_retry)
        }
        AiEvents.append(app, "bind backend=${backend.id} ok=$ok")
        return ok
    }

    fun unbind() {
        val old = binding ?: return
        binding = null
        old.disconnect()
        runCatching { old.app.unbindService(old) }
        AiEvents.append(old.app, "unbind")
    }

    private inner class Binding(
        val app: Context,
        val backend: AiBackend,
        private var retryDelayMs: Long,
    ) : ServiceConnection {
        private val power = app.getSystemService(Context.POWER_SERVICE) as PowerManager
        private var binder: IBinder? = null
        private var servingPid = 0
        private var failed = false
        private var invalidated = false
        private var watch: Job? = null
        private var unreadyForegroundMs = 0L
        private var unreadySince: Long? = null

        private fun stopMonitoring() {
            unreadySince?.let { unreadyForegroundMs += SystemClock.uptimeMillis() - it }
            unreadySince = null
            watch?.cancel()
            watch = null
        }

        private fun resetRecoveryWindow() {
            unreadyForegroundMs = 0L
            unreadySince = null
        }

        val isPreparing: Boolean
            get() = binding === this && !failed && binder?.isBinderAlive == true && servingPid == 0

        private fun canMonitor(): Boolean {
            if (binding !== this || failed) return false
            if (switchingProbe) return true
            return inputVisible && power.isInteractive && SuzuFeatures.aiMaster
        }

        fun updateMonitoring() {
            if (!canMonitor()) {
                stopMonitoring()
            } else if (watch?.isActive != true) {
                watch = scope.launch { monitor() }
            }
        }

        fun disconnect() {
            stopMonitoring()
            resetRecoveryWindow()
            binder = null
            servingPid = 0
            failed = false
            invalidated = false
            readyPid = 0
            problem = null
        }

        private fun fail(message: String) {
            failed = true
            stopMonitoring()
            readyPid = 0
            problem = message
        }

        override fun onServiceConnected(name: ComponentName, service: IBinder) {
            if (binding !== this) return
            disconnect()
            binder = service
            updateMonitoring()
            AiEvents.append(app, "connected")
            val replies = Messenger(Handler(Looper.getMainLooper()) { msg ->
                if (binding === this && binder === service && !failed) {
                    if ((msg.arg2 == 1) != (backend == AiBackend.APP_SERVICE_BOOSTED)) {
                        fail(appContext.getString(R.string.suzu_ai_priority_stale))
                        return@Handler true
                    }
                    when (msg.what) {
                        AppAiService.SERVING -> if (servingPid != msg.arg1) {
                            servingPid = msg.arg1
                            stopMonitoring()
                            resetRecoveryWindow()
                            updateMonitoring()
                        }
                        AppAiService.FAILED -> {
                            fail(msg.data.getString("error") ?: appContext.getString(R.string.suzu_ai_connect_retry))
                        }
                    }
                }
                true
            })
            val subscribe = Message.obtain(null, AppAiService.SUBSCRIBE).apply { replyTo = replies }
            runCatching { Messenger(service).send(subscribe) }
                .onFailure { fail(appContext.getString(R.string.suzu_ai_connect_retry)) }
        }

        override fun onServiceDisconnected(name: ComponentName) {
            if (binding !== this) return
            disconnect()
            AiEvents.append(app, "disconnected (process died)")
            updateMonitoring()
        }

        override fun onBindingDied(name: ComponentName) {
            if (binding !== this) return
            disconnect()
            invalidated = true
            updateMonitoring()
        }

        override fun onNullBinding(name: ComponentName) {
            if (binding !== this) return
            unbind()
            problem = appContext.getString(R.string.suzu_ai_bind_refused)
        }

        private suspend fun monitor() {
            val service = binder
            val pid = servingPid
            while (canMonitor()) {
                val result = if (pid > 0 && service?.isBinderAlive == true) probe(pid) else null
                currentCoroutineContext().ensureActive()
                if (binding !== this || binder !== service || servingPid != pid) return
                if (!canMonitor()) break
                val liveBinder = service?.isBinderAlive == true
                if (observe(pid, result?.takeIf { liveBinder }, preparing = liveBinder && pid == 0)) return
                delay(if (switchingProbe) SWITCH_BEAT_MS else BEAT_MS)
            }
            stopMonitoring()
        }

        /** 返回 true 表示已触发恢复，当前探测任务可以退出。 */
        private fun observe(pid: Int, result: ProbeResult?, preparing: Boolean): Boolean {
            val owner = result?.owner
            val ours = owner?.host == "app" && owner.pid == pid
            val timeouts = result?.timeouts ?: 0
            readyPid = if (ours) pid else 0
            problem = if (owner != null && !ours) appContext.getString(R.string.suzu_ai_port_other) else null

            if (problem != null || (ours && timeouts < 3)) {
                resetRecoveryWindow()
                if (ours) retryDelayMs = STALL_MS
                return false
            }

            if (!SuzuFeatures.aiMaster || AiBackends.switching || switchingProbe) {
                resetRecoveryWindow()
                return false
            }

            val now = SystemClock.uptimeMillis()
            val since = unreadySince ?: now.also { unreadySince = it }
            val unreadyMs = unreadyForegroundMs + now - since
            val waitMs = when {
                preparing -> PREPARATION_MS
                ours && retryDelayMs == STALL_MS -> GRACE_MS
                else -> retryDelayMs
            }
            val canReplaceInvalidBinding = invalidated && retryDelayMs == STALL_MS
            if (!canReplaceInvalidBinding && unreadyMs < waitMs) return false

            val nextDelayMs = (retryDelayMs * 2).coerceAtMost(MAX_RETRY_MS)
            if (ours) {
                retryDelayMs = nextDelayMs
                resetRecoveryWindow()
                AiEvents.append(app, "watchdog kill pid=$pid timeouts=$timeouts")
                killProcess(pid)
            } else {
                AiEvents.append(app, "rebind: unready in foreground ${unreadyMs / 1000}s invalidated=$invalidated")
                unbind()
                bind(app, backend, nextDelayMs)
            }
            return true
        }
    }

    private companion object {
        const val BEAT_MS = 3000L
        const val SWITCH_BEAT_MS = 300L
        const val GRACE_MS = 10_000L
        const val STALL_MS = 15_000L
        const val MAX_RETRY_MS = 60_000L
        // Binder 连接后，推理进程要先复制模型与词表，再通知 SERVING。
        const val PREPARATION_MS = 120_000L
    }
}
