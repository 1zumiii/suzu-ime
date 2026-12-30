/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import androidx.annotation.RequiresApi
import androidx.core.content.ContextCompat
import com.osfans.trime.R
import com.osfans.trime.daemon.RimeDaemon
import com.osfans.trime.suzu.sync.SyncNative
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject
import java.util.UUID
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit
import kotlin.time.Duration.Companion.minutes

/** 核心一侧的离线同步（ime-303）。合并在原生层的工作线程上做，结果经事件送回 */
internal class OfflineCore(
    private val native: SyncNative,
) {
    /** 顺序与 FolderSync::Status 一致 */
    enum class Status { OK, BUSY, INVALID, NOT_JOINED, ALREADY, MOVED, FAILED }

    private val lock = Object()
    private var run = 0L
    private var step: String? = null

    fun state(): OfflineState? = OfflineState.parse(native.offlineStatus())

    fun create() = status(native.offlineCreate())

    fun join(code: String) = status(native.offlineJoin(code))

    fun leave() = status(native.offlineLeave())

    fun code(): String = native.offlineCode()

    fun set(
        part: OfflinePart,
        on: Boolean,
    ) = status(native.offlineSet(JSONObject().put(part.key, on).toString()))

    fun invite(v: RemoteService): String = native.offlineInvite(v.service, v.address, v.account)

    fun parseInvite(text: String): OfflineInvite? = OfflineInvite.parse(native.offlineParseInvite(text))

    private fun status(v: Int) = Status.entries.getOrElse(v) { Status.FAILED }

    /** 原生层的事件，在工作线程上 */
    fun onEvent(
        event: String,
        detail: String,
    ) {
        if (event != "offline_step") return
        synchronized(lock) {
            if (runCatching { JSONObject(detail).getLong("run") }.getOrNull() != run) return // 旧任务的结果
            step = detail
            lock.notifyAll()
        }
    }

    fun begin(task: String): String? {
        val plan = native.offlineBegin(task)
        val id = runCatching { JSONObject(plan).getLong("run") }.getOrNull() ?: return null
        synchronized(lock) {
            run = id
            step = null
        }
        return plan
    }

    /** 发起一步并等它做完 */
    fun advance(
        id: Long,
        report: String,
    ): String {
        // 先清掉上一步的结果再发起：很快做完时，事件可能在调用返回前就到了
        synchronized(lock) { step = null }
        when (status(native.offlineAdvance(id, report))) {
            Status.OK -> Unit
            Status.BUSY -> return "{\"busy\":true}"
            else -> return LOST
        }
        val deadline = System.nanoTime() + LONGEST_STEP.inWholeNanoseconds
        synchronized(lock) {
            while (id == run) {
                step?.let {
                    step = null
                    return it
                }
                val rest = TimeUnit.NANOSECONDS.toMillis(deadline - System.nanoTime())
                if (rest <= 0) return LOST
                lock.wait(rest)
            }
        }
        return LOST
    }

    fun end(
        id: Long,
        error: String,
    ) = native.offlineEnd(id, error)

    private companion object {
        const val LOST = "{\"error\":\"interrupted\"}"
        val LONGEST_STEP = 10.minutes
    }
}

/** 把共享的搬运代码、网络和核心接到一起。都会阻塞，在后台线程调用 */
internal class OfflineRunner(
    private val service: RemoteService,
    private val http: RemoteHttp,
    private val core: OfflineCore,
) : RemoteNative.Port {
    fun cancel() = http.cancel()

    val isCancelled: Boolean get() = http.isCancelled

    fun probe(): OfflineProbe {
        val o = RemoteNative.probe(service.service, "suzu-check-${UUID.randomUUID()}.tmp", this)
        return OfflineProbe(if (isCancelled) "cancelled" else o.optString("error"), o.optString("step", "list"), o.optBoolean("left_over"), o.optInt("spaces"))
    }

    fun run(
        task: OfflineTask,
        force: Boolean = false,
    ) = OfflineOutcome.parse(RemoteNative.run(service.service, task.json(force), service.identity, this))

    override fun http(
        method: ByteArray,
        path: Array<ByteArray>,
        directory: Boolean,
        headers: Array<ByteArray>,
        body: ByteArray,
    ): Array<ByteArray> {
        val fields = headers.map { it.decodeToString() }
        val r =
            http.send(
                RemoteHttp.Request(
                    method.decodeToString(),
                    path.map { it.decodeToString() },
                    directory,
                    fields.chunked(2).filter { it.size == 2 }.map { it[0] to it[1] },
                    body,
                ),
            )
        val out = mutableListOf(r.status.toString().encodeToByteArray(), r.error.encodeToByteArray(), r.body)
        for ((k, v) in r.headers) {
            out += k.encodeToByteArray()
            out += v.encodeToByteArray()
        }
        return out.toTypedArray()
    }

    override fun cancelled(): Boolean = http.isCancelled

    override fun begin(task: ByteArray): ByteArray? = core.begin(task.decodeToString())?.encodeToByteArray()

    override fun advance(
        run: Long,
        report: ByteArray,
    ): ByteArray = core.advance(run, report.decodeToString()).encodeToByteArray()

    override fun end(
        run: Long,
        error: ByteArray,
    ) = core.end(run, error.decodeToString())
}

/** 同一时间只有一个搬运任务：后开始的会让核心作废前一个。用户的操作优先，后台任务让路 */
internal object OfflineLock {
    private val gate = Semaphore(1)

    @Volatile private var asked = false

    @Volatile private var background: OfflineRunner? = null

    /** 等了 [patienceMs] 仍拿不到时返回 null */
    fun <T : Any> forUser(
        patienceMs: Long = 5_000,
        body: () -> T,
    ): T? {
        if (!gate.tryAcquire()) {
            asked = true
            background?.cancel()
            val got = gate.tryAcquire(patienceMs, TimeUnit.MILLISECONDS)
            asked = false
            if (!got) return null
        }
        try {
            return body()
        } finally {
            gate.release()
        }
    }

    /** 已有任务时返回 null */
    fun <T : Any> forBackground(body: () -> T): T? {
        if (!gate.tryAcquire()) return null
        try {
            return body()
        } finally {
            background = null
            gate.release()
        }
    }

    /** 后台任务开始联网前登记，好让用户的操作取消它 */
    fun started(runner: OfflineRunner) {
        background = runner
        if (asked) runner.cancel()
    }

    val isAsked: Boolean get() = asked
}

/** 离线同步的动作：把核心、网络、密码和本机设置合在一起。都会阻塞，在后台线程调用 */
@RequiresApi(Build.VERSION_CODES.M)
internal class OfflineActions(
    private val ctx: Context,
    val core: OfflineCore,
    val files: OfflineFiles = OfflineFiles(ctx),
    private val secrets: SecretStore = KeystoreSecrets(files),
) {
    private val text = OfflineText(ctx)

    sealed interface Setup {
        /** 第一台设备。目录里已有别的同步时先问 */
        data class Create(
            val evenIfFound: Boolean,
        ) : Setup

        data class Join(
            val code: String,
        ) : Setup

        /** 只改服务设置 */
        data object Edit : Setup
    }

    sealed interface Result {
        data class Done(
            val note: String?,
        ) : Result

        /** 目录里已经有 Suzu 同步 */
        data object Found : Result

        data class Failed(
            val why: String,
        ) : Result
    }

    fun hasPassword(
        draft: OfflineDraft,
        saved: RemoteService?,
    ): Boolean = saved?.secretKey == draft.remote.secretKey && secrets.read(draft.remote.secretKey) != null

    fun hasPassword(service: RemoteService): Boolean = secrets.read(service.secretKey) != null

    private fun problem(draft: OfflineDraft): String? {
        draft.problem(hasPassword(draft, RemoteService.load(files)))?.let { return ctx.getString(it.second) }
        return if (lacksPermission(ctx, draft.remote)) text.reason(OfflineAuto.LOCAL_NETWORK) else null
    }

    private fun runner(
        service: RemoteService,
        password: String,
    ): OfflineRunner? =
        service.root?.let { OfflineRunner(service, RemoteHttp(it, service.account, password, service.allowsHttp), core) }

    /** 本机正在用的设置，发给另一台设备。第二项是不能发的原因 */
    fun offer(): Pair<OfflineOffer?, Int> {
        val s = RemoteService.load(files)
        val password = s?.let { secrets.read(it.secretKey) }
        val host = s?.base?.host
        if (s == null || password == null || host == null) return null to R.string.suzu_webdav_incomplete_detail
        if (RemoteAddress.isLoopback(host)) return null to R.string.suzu_webdav_offer_loopback
        val code = core.code()
        return if (code.isEmpty()) null to R_NOT_DONE else OfflineOffer(s, password, code) to 0
    }

    /** 本机已经在用另一个同步时，先不加入，免得两边的内容混在一起 */
    fun conflicts(offer: OfflineOffer): Boolean {
        val s = core.state() ?: return false
        return s.joined && s.phase != OfflineState.Phase.MOVED && core.code() != offer.code
    }

    /** 没有服务设置或密码时返回 null */
    private fun runner(): OfflineRunner? {
        val s = RemoteService.load(files) ?: return null
        return runner(s, secrets.read(s.secretKey) ?: return null)
    }

    /** 登录并试一遍读写，什么也不保存。返回问题，没有问题时为 null */
    fun test(
        draft: OfflineDraft,
        started: (OfflineRunner) -> Unit = {},
    ): String? {
        problem(draft)?.let { return it }
        val r = prepare(draft) ?: return ctx.getString(R_NOT_DONE)
        started(r)
        val p = r.probe()
        return if (p.error.isEmpty()) null else text.probe(p)
    }

    private fun prepare(draft: OfflineDraft): OfflineRunner? {
        val s = draft.remote
        return runner(s, draft.password.ifEmpty { secrets.read(s.secretKey) ?: return null })
    }

    /** 检查通过后才保存 */
    fun setUp(
        draft: OfflineDraft,
        kind: Setup,
        started: (OfflineRunner) -> Unit = {},
    ): Result {
        problem(draft)?.let { return Result.Failed(it) }
        return OfflineLock.forUser { setUpLocked(draft, kind, started) } ?: Result.Failed(text.core(OfflineCore.Status.BUSY))
    }

    private fun setUpLocked(
        draft: OfflineDraft,
        kind: Setup,
        started: (OfflineRunner) -> Unit,
    ): Result {
        val saved = RemoteService.load(files)
        val next = draft.remote
        val known = hasPassword(draft, saved)
        val r = prepare(draft) ?: return Result.Failed(ctx.getString(R_NOT_DONE))
        started(r)
        val p = r.probe()
        if (p.error.isNotEmpty()) return Result.Failed(text.probe(p))
        if (kind is Setup.Create && !kind.evenIfFound && p.spaces > 0) return Result.Found

        if (draft.password.isNotEmpty() && !secrets.write(next.secretKey, draft.password)) {
            return Result.Failed(ctx.getString(R.string.suzu_webdav_password_not_stored))
        }
        val status =
            when (kind) {
                is Setup.Create -> core.create()
                is Setup.Join -> core.join(kind.code)
                Setup.Edit -> OfflineCore.Status.OK
            }
        // 已经在同步了，只更新服务设置
        if (status != OfflineCore.Status.OK && status != OfflineCore.Status.ALREADY) {
            if (!known) secrets.remove(next.secretKey)
            return Result.Failed(text.core(status))
        }
        if (!next.save(files)) return Result.Failed(ctx.getString(R.string.suzu_webdav_not_saved))
        if (saved != null && saved.secretKey != next.secretKey) secrets.remove(saved.secretKey)
        change { it.copy(failure = "", failures = 0, notBefore = 0, needsUser = false) }
        return Result.Done(if (p.leftOver) ctx.getString(R.string.suzu_webdav_left_over) else null)
    }

    /** 改核心里的记录时，后台任务要先停下 */
    fun exclusively(body: () -> OfflineCore.Status): OfflineCore.Status = OfflineLock.forUser(body = body) ?: OfflineCore.Status.BUSY

    fun leave(): OfflineCore.Status =
        exclusively {
            core.leave().also {
                if (it == OfflineCore.Status.OK || it == OfflineCore.Status.NOT_JOINED) {
                    RemoteService.load(files)?.let { s -> secrets.remove(s.secretKey) }
                    RemoteService.remove(files)
                }
            }
        }

    /** 用户发起的任务。没有服务设置或密码时返回 null */
    fun perform(
        task: OfflineTask,
        force: Boolean = false,
        started: (OfflineRunner) -> Unit = {},
    ): OfflineOutcome? {
        val r = runner() ?: return null
        started(r)
        val auto = OfflineAuto.load(files)
        val rest = auto.notBefore - System.currentTimeMillis()
        if (auto.failure == "busy" && rest > 0) return OfflineOutcome(failure = "busy", retryAfter = ((rest + 999) / 1000).toInt())
        return OfflineLock.forUser { execute(r, task, force).also { record(it) } } ?: OfflineOutcome(busy = true)
    }

    enum class Background { DONE, FAILED, SKIPPED, NEEDS_USER }

    /** 后台做一次普通同步，见 [OfflineAutoSync]。started 交出正在做的任务，系统要停时取消 */
    fun background(started: (OfflineRunner) -> Unit): Background =
        OfflineLock.forBackground {
            val before = OfflineAuto.load(files)
            if (!before.on || before.needsUser || RemoteService.load(files) == null) return@forBackground Background.SKIPPED
            val r = runner()
            if (r == null) {
                change { it.copy(notBefore = System.currentTimeMillis() + OfflineAuto.HOUR) } // 密码暂时读不了
                return@forBackground Background.FAILED
            }
            OfflineLock.started(r)
            started(r)
            val uploaded = uploadedMs()
            val out = execute(r, OfflineTask.Sync, false)
            if (out.busy || out.failure == "cancelled") return@forBackground Background.SKIPPED
            record(out, uploadedMs() != uploaded)
            val after = OfflineAuto.load(files)
            when {
                after.needsUser -> Background.NEEDS_USER
                after.failure.isEmpty() && out.error.isEmpty() -> Background.DONE
                else -> Background.FAILED
            }
        } ?: Background.SKIPPED

    /** 合并词频要经过正在运行的输入引擎，先等它准备好 */
    private fun execute(
        r: OfflineRunner,
        task: OfflineTask,
        force: Boolean,
    ): OfflineOutcome {
        if (RemoteService.load(files)?.let { lacksPermission(ctx, it) } == true) return OfflineOutcome(failure = OfflineAuto.LOCAL_NETWORK)
        val session = RimeDaemon.createSession(SESSION)
        try {
            runBlocking { withTimeoutOrNull(1.minutes) { session.runOnReady { } } } ?: return OfflineOutcome(error = ctx.getString(R_NOT_READY))
            return r.run(task, force)
        } finally {
            RimeDaemon.destroySession(SESSION)
        }
    }

    private fun uploadedMs(): Long = core.state()?.current?.firstOrNull { it.isSelf }?.uploadedMs ?: 0

    fun change(body: (OfflineAuto) -> OfflineAuto) {
        body(OfflineAuto.load(files)).save(files)
    }

    private fun record(
        r: OfflineOutcome,
        uploaded: Boolean = false,
    ) = change { it.after(r, uploaded, System.currentTimeMillis(), RemoteNative::retry) }

    companion object {
        private const val SESSION = "SuzuOffline"
        private val R_NOT_DONE = R.string.suzu_webdav_not_done
        private val R_NOT_READY = R.string.suzu_webdav_engine_not_ready

        /** Android 17 起，直连局域网要用户授权 */
        const val LOCAL_NETWORK_PERMISSION = "android.permission.ACCESS_LOCAL_NETWORK"

        fun lacksPermission(
            ctx: Context,
            service: RemoteService,
        ): Boolean =
            Build.VERSION.SDK_INT >= 37 &&
                service.base?.let { RemoteAddress.isLan(it.host) } == true &&
                ContextCompat.checkSelfPermission(ctx, LOCAL_NETWORK_PERMISSION) != PackageManager.PERMISSION_GRANTED
    }
}
