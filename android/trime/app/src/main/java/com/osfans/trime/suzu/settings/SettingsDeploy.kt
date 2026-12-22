/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.TrimeApplication
import com.osfans.trime.daemon.RimeDaemon
import com.osfans.trime.daemon.RimeSession
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/**
 * 设置页里改完要重新部署的开关（语法模型、诊断记录等）共用的部署入口。
 *
 * 发起后 [running] 立即为 true，部署完成、失败或超时后恢复为 false。界面在 [running] 期间把这类开关置为不可用，
 * 免得连续拨动时一次部署还没结束又排上下一次。部署在应用级协程里执行，离开页面不会中断，回到页面时状态仍然正确。
 */
object SettingsDeploy {
    // Rime 自己的部署时限是 5 分钟；界面最多等 2 分钟，之后恢复开关，部署本身继续在后台完成
    private const val TIMEOUT_MS = 120_000L

    private val _running = MutableStateFlow(false)
    val running: StateFlow<Boolean> = _running.asStateFlow()

    // 设置页退出后 MainViewModel 的会话可能已释放，延迟部署单独持有会话。
    internal val fuzzy by lazy {
        FuzzyDeployQueue(TrimeApplication.getInstance().coroutineScope, running) {
            val name = "SuzuFuzzyDeploy"
            val session = RimeDaemon.createSession(name)
            try {
                deploy(session)
            } finally {
                RimeDaemon.destroySession(name)
            }
        }
    }

    private suspend fun deploy(rime: RimeSession, rebuildIndex: Boolean = false): Boolean = try {
        _running.value = true
        withTimeoutOrNull(TIMEOUT_MS) {
            runCatching { rime.runOnReady { deploy(rebuildIndex) } }.isSuccess
        } ?: false
    } finally {
        _running.value = false
    }

    /** 在主线程调用。已有部署在进行时不再发起，返回 false。[onFinished] 在主线程回调是否成功 */
    fun start(rime: RimeSession, rebuildIndex: Boolean = false, onFinished: (Boolean) -> Unit = {}): Boolean {
        if (_running.value) return false
        _running.value = true
        TrimeApplication.getInstance().coroutineScope.launch {
            onFinished(deploy(rime, rebuildIndex))
        }
        return true
    }
}

/** 主线程合并连续点选。只取消未开始的请求，部署中的改动留到本轮结束后一起应用。 */
internal class FuzzyDeployQueue(
    private val scope: CoroutineScope,
    private val running: StateFlow<Boolean>,
    private val deploy: suspend () -> Boolean,
) {
    enum class State { Idle, Pending, Deploying, Failed }

    private val status = MutableStateFlow(State.Idle)
    val state = status.asStateFlow()
    private var pending: Job? = null

    fun request() {
        pending?.cancel()
        status.value = State.Pending
        pending = scope.launch {
            delay(600)
            running.first { !it }
            pending = null
            status.value = State.Deploying
            val ok = runCatching { deploy() }.getOrDefault(false)
            if (pending == null) status.value = if (ok) State.Idle else State.Failed
        }
    }
}
