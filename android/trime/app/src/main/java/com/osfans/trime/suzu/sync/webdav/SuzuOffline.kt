/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.Context
import android.os.Build
import com.osfans.trime.TrimeApplication
import com.osfans.trime.suzu.sync.SuzuSync
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/** WebDAV 同步给界面的状态与操作。实际的动作在 [OfflineActions]，都在后台线程上做 */
internal object SuzuOffline {
    /** 有内容还没合并，等用户决定要不要继续 */
    data class Blocked(
        val task: OfflineTask,
        val devices: List<OfflineState.Device>,
    )

    /** 给界面的一次性提示 */
    data class Notice(
        val seq: Long,
        val text: String,
    )

    data class View(
        /** 为 null 时还没读到 */
        val state: OfflineState? = null,
        val service: RemoteService? = null,
        val auto: OfflineAuto = OfflineAuto(),
        val hasPassword: Boolean = false,
        val working: OfflineTask? = null,
        val blocked: Blocked? = null,
        val notice: Notice? = null,
        /** 另一台设备经蓝牙发来的设置，等用户确认 */
        val offer: OfflineOffer? = null,
    ) {
        /** 可以把设置发给别的设备 */
        val canOffer: Boolean get() = state?.joined == true && state.phase != OfflineState.Phase.MOVED && !incomplete

        /** 本机没有存服务设置或密码 */
        val incomplete: Boolean get() = state?.phase != OfflineState.Phase.MOVED && (service == null || !hasPassword)
    }

    /** 密码要用系统 Keystore 加密，Android 6 才有 */
    val supported: Boolean get() = Build.VERSION.SDK_INT >= Build.VERSION_CODES.M

    private val _view = MutableStateFlow(View())
    val view: StateFlow<View> = _view.asStateFlow()

    @Volatile private var made: OfflineActions? = null

    @Volatile private var runner: OfflineRunner? = null
    private var seq = 0L

    /** 同步服务没能启动时返回 null */
    @Synchronized
    fun actions(ctx: Context): OfflineActions? {
        if (!supported) return null
        made?.let { return it }
        val app = ctx.applicationContext
        val files = OfflineFiles(app)
        val core = SuzuSync.offline(app, files.core.absolutePath) ?: return null
        return OfflineActions(app, core, files).also { made = it }
    }

    /** 会读文件和 Keystore，在后台线程调用 */
    fun refresh(ctx: Context) {
        val a = actions(ctx) ?: return
        val state = a.core.state() ?: return
        val service = RemoteService.load(a.files)
        val hasPassword = service != null && a.hasPassword(service)
        val auto = OfflineAuto.load(a.files)
        _view.update { it.copy(state = state, service = service, hasPassword = hasPassword, auto = auto) }
    }

    fun appear(ctx: Context) = launch { refresh(ctx) }

    fun run(
        ctx: Context,
        task: OfflineTask,
        force: Boolean = false,
    ) {
        if (_view.value.working != null) return
        _view.update { it.copy(working = task) }
        launch {
            var blocked: Blocked? = null
            var note: String? = null
            try {
                val a = actions(ctx) ?: return@launch
                val text = OfflineText(ctx)
                val r = a.perform(task, force) { runner = it }
                val devices = a.core.state()?.devices.orEmpty()
                note =
                    when {
                        r == null -> null // 界面会显示“需要重新填写设置”
                        r.blocked.isNotEmpty() -> {
                            blocked = Blocked(task, r.blocked.map { slot -> devices.firstOrNull { it.slot == slot } ?: unknown(slot) })
                            null
                        }
                        r.busy -> text.core(OfflineCore.Status.BUSY)
                        r.failure == "cancelled" || r.moved -> null
                        r.failure.isNotEmpty() -> text.reason(r.failure)
                        r.error.isNotEmpty() -> text.reason(r.error)
                        else -> done(ctx, task)
                    }
            } finally {
                runner = null
                refresh(ctx)
                _view.update { it.copy(working = null, blocked = blocked, notice = note?.let { n -> Notice(++seq, n) } ?: it.notice) }
            }
        }
    }

    private fun unknown(slot: String) =
        OfflineState.Device(slot, false, "", "", 0, "damaged", emptyList(), false)

    private fun done(
        ctx: Context,
        task: OfflineTask,
    ) = ctx.getString(
        when (task) {
            OfflineTask.Sync -> com.osfans.trime.R.string.suzu_sync_done
            OfflineTask.Rotate -> com.osfans.trime.R.string.suzu_webdav_rotated
            else -> com.osfans.trime.R.string.suzu_webdav_cleaned
        },
    )

    /** 界面已经在问了 */
    fun takeBlocked(): Blocked? = _view.value.blocked?.also { _view.update { it.copy(blocked = null) } }

    // ---- 经蓝牙传设置

    fun sendOffer(
        ctx: Context,
        peer: String,
    ) = launch {
        val (offer, why) = actions(ctx)?.offer() ?: return@launch
        if (offer == null) return@launch say(ctx.getString(why))
        if (!SuzuSync.sendOffer(peer, offer)) say(ctx.getString(com.osfans.trime.R.string.suzu_sync_not_nearby))
    }

    fun receive(
        ctx: Context,
        text: String,
        from: String,
    ) = launch {
        val offer = OfflineOffer.parse(text, from)
        when {
            offer == null -> say(ctx.getString(com.osfans.trime.R.string.suzu_webdav_offer_bad, from))
            actions(ctx)?.conflicts(offer) != false -> say(ctx.getString(com.osfans.trime.R.string.suzu_webdav_offer_conflict, from))
            else -> _view.update { it.copy(offer = offer) }
        }
    }

    /** 界面已经在问了，或者离开了页面 */
    fun takeOffer(): OfflineOffer? = _view.value.offer?.also { _view.update { it.copy(offer = null) } }

    private fun say(text: String) = _view.update { it.copy(notice = Notice(++seq, text)) }

    fun cancel() {
        runner?.cancel()
    }

    fun setAuto(
        ctx: Context,
        on: Boolean,
    ) = launch {
        actions(ctx)?.change { it.copy(on = on) }
        if (!on) OfflineAutoSync.cancel(ctx)
        refresh(ctx)
    }

    fun set(
        ctx: Context,
        part: OfflinePart,
        on: Boolean,
    ) = change(ctx) { a -> a.exclusively { a.core.set(part, on) } }

    fun leave(ctx: Context) =
        change(ctx) { a -> a.leave().also { if (it == OfflineCore.Status.OK) OfflineAutoSync.cancel(ctx) } }

    private fun change(
        ctx: Context,
        body: (OfflineActions) -> OfflineCore.Status,
    ) = launch {
        val a = actions(ctx) ?: return@launch
        val status = body(a)
        refresh(ctx)
        if (status != OfflineCore.Status.OK) _view.update { it.copy(notice = Notice(++seq, OfflineText(ctx).core(status))) }
    }

    /** 同步码或加入信息，只在用户主动查看或复制时取 */
    suspend fun secret(
        ctx: Context,
        body: (OfflineActions) -> String,
    ): String? = withContext(Dispatchers.IO) { actions(ctx)?.let(body)?.takeIf { it.isNotEmpty() } }

    private fun launch(body: suspend () -> Unit) {
        TrimeApplication.getInstance().coroutineScope.launch(Dispatchers.IO) { body() }
    }
}
