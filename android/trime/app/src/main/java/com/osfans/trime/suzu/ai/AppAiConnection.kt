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
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** 绑定和生命周期回调均在主线程处理。每次 Binder 连接独占一次探测任务。 */
object AppAiConnection {
    private const val BEAT_MS = 3000L
    private const val GRACE_MS = 10_000L
    private const val STALL_MS = 15_000L
    private val scope = MainScope()
    private val clientLoaded by lazy { runCatching { System.loadLibrary("rime_llm") }.isSuccess }
    private var binding: Binding? = null
    var readyPid = 0
        private set
    var problem: String? = null
        private set

    /** 键盘是否弹出（输入法服务在 onStartInputView / onFinishInputView 里设置） */
    @Volatile
    var inputVisible = false

    private var boundAt = 0L
    private var lastReadyAt = 0L
    private var lastKickAt = 0L

    /**
     * 键盘弹出时发现绑定着却一直离线（进程死后系统按退避间隔慢慢重启，最长可达十几分钟）：
     * 解绑再绑定，跳过系统的重启退避，立即重建推理进程。离线不足 [STALL_MS] 或刚重绑过的不处理
     */
    fun kickIfStalled(context: Context, backend: AiBackend) {
        if (binding == null || readyPid > 0 || problem != null) return
        val now = SystemClock.uptimeMillis()
        val offlineSince = maxOf(boundAt, lastReadyAt)
        if (now - offlineSince < STALL_MS || now - lastKickAt < STALL_MS) return
        lastKickAt = now
        val app = context.applicationContext
        AiEvents.append(app, "kick: offline ${(now - offlineSince) / 1000}s, rebind")
        unbind()
        bind(app, backend)
    }

    @JvmStatic
    private external fun nativeTimeoutStreak(token: String): Int

    fun isBound() = binding != null

    fun bind(context: Context, backend: AiBackend): Boolean {
        if (binding != null) return true
        val app = context.applicationContext
        val next = Binding(app, backend)
        val intent = Intent(app, AppAiService::class.java)
            .putExtra(AppAiService.EXTRA_RIME_DIR, DataManager.userDataDir.absolutePath)
            .putExtra(AppAiService.EXTRA_BOOSTED, backend == AiBackend.APP_SERVICE_BOOSTED)
        val flags = Context.BIND_AUTO_CREATE or
            (if (backend == AiBackend.APP_SERVICE_BOOSTED) Context.BIND_IMPORTANT else 0)
        problem = null
        binding = next
        boundAt = SystemClock.uptimeMillis()
        val ok = runCatching { app.bindService(intent, next, flags) }.getOrDefault(false)
        if (!ok) {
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

    private class Binding(val app: Context, val backend: AiBackend) : ServiceConnection {
        private var binder: IBinder? = null
        private var watch: Job? = null

        fun disconnect() {
            watch?.cancel()
            watch = null
            binder = null
            readyPid = 0
            problem = null
        }

        override fun onServiceConnected(name: ComponentName, service: IBinder) {
            if (binding !== this) return
            disconnect()
            binder = service
            AiEvents.append(app, "connected")
            val replies = Messenger(Handler(Looper.getMainLooper()) { msg ->
                if (binding === this && binder === service) {
                    if ((msg.arg2 == 1) != (backend == AiBackend.APP_SERVICE_BOOSTED)) {
                        problem = appContext.getString(R.string.suzu_ai_priority_stale)
                        return@Handler true
                    }
                    when (msg.what) {
                        AppAiService.SERVING -> if (watch == null) monitor(service, msg.arg1)
                        AppAiService.FAILED -> {
                            watch?.cancel()
                            readyPid = 0
                            problem = msg.data.getString("error")
                        }
                    }
                }
                true
            })
            val subscribe = Message.obtain(null, AppAiService.SUBSCRIBE).apply { replyTo = replies }
            runCatching { Messenger(service).send(subscribe) }
                .onFailure { problem = appContext.getString(R.string.suzu_ai_connect_retry) }
        }

        override fun onServiceDisconnected(name: ComponentName) {
            if (binding !== this) return
            disconnect()
            AiEvents.append(app, "disconnected (process died)")
        }

        override fun onBindingDied(name: ComponentName) {
            if (binding !== this) return
            unbind()
            bind(app, backend)
        }

        override fun onNullBinding(name: ComponentName) {
            if (binding !== this) return
            unbind()
            problem = appContext.getString(R.string.suzu_ai_bind_refused)
        }

        private fun monitor(service: IBinder, pid: Int) {
            var graceUntil = SystemClock.uptimeMillis() + GRACE_MS
            val power = app.getSystemService(Context.POWER_SERVICE) as PowerManager
            watch = scope.launch {
                var failures = 0
                var paused = false
                while (binding === this@Binding && binder === service) {
                    // 息屏或键盘收起时不探测：这时系统可能冻结推理进程，探测不到不代表卡死。
                    // 以前照常计数，息屏一会儿就被当成卡死杀掉，系统又按退避间隔越拖越久才重启
                    if (!inputVisible || !power.isInteractive) {
                        paused = true
                        failures = 0
                        delay(BEAT_MS)
                        continue
                    }
                    if (paused) {
                        // 刚亮屏或弹出键盘，进程可能还在解冻，重新给一段宽限
                        paused = false
                        graceUntil = maxOf(graceUntil, SystemClock.uptimeMillis() + GRACE_MS)
                    }
                    val (owner, timeouts) = withContext(Dispatchers.IO) {
                        val peer = PortProbe.owner(DataManager.userDataDir)
                        val streak = if (peer?.host == "app" && peer.pid == pid && clientLoaded)
                            nativeTimeoutStreak(peer.token) else 0
                        peer to streak
                    }
                    if (binding !== this@Binding || binder !== service || !service.isBinderAlive) return@launch
                    val ours = owner?.host == "app" && owner.pid == pid
                    readyPid = if (ours) pid else 0
                    if (ours) lastReadyAt = SystemClock.uptimeMillis()
                    problem = if (owner != null && !ours) appContext.getString(R.string.suzu_ai_port_other) else null
                    if (SystemClock.uptimeMillis() >= graceUntil) {
                        failures = if (owner == null) failures + 1 else 0
                        if (failures >= 3 || timeouts >= 3) {
                            AiEvents.append(app, "watchdog kill pid=$pid probes=$failures timeouts=$timeouts")
                            Process.killProcess(pid)
                            return@launch
                        }
                    }
                    delay(BEAT_MS)
                }
            }
        }
    }
}
