/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import androidx.annotation.Keep
import com.osfans.trime.daemon.RimeDaemon
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import timber.log.Timber
import kotlin.time.Duration.Companion.minutes

/**
 * 共享核心的设备同步服务（input-core/src/sync，JNI 在 suzu_sync_jni.cc）。
 *
 * 配对、握手、加密和协议都在原生层的工作线程上进行；那里需要合并词典时回调 [syncUserData]，事件回调 [onEvent]。
 * 字符串一律按 UTF-8 字节传。
 */
class SyncNative(
    userDir: String,
    deviceName: String,
    private val listener: (event: String, detail: String) -> Unit,
) : AutoCloseable {
    private var handle: Long = 0

    init {
        if (loaded) handle = runCatching { nativeCreate(userDir.utf8(), deviceName.utf8()) }.getOrDefault(0L)
    }

    val ok: Boolean get() = handle != 0L

    fun identity(): String = if (ok) nativeIdentity(handle).str() else "{}"

    fun peers(): String = if (ok) nativePeers(handle).str() else "[]"

    /** 向蓝牙已接上的设备发起配对。asHost：本机做主机（本机的配置同步给对方），否则对方做主机 */
    fun pair(peer: String, asHost: Boolean): Boolean = ok && nativePair(handle, peer.utf8(), asHost)

    fun confirm(peer: String, accept: Boolean): Boolean = ok && nativeConfirm(handle, peer.utf8(), accept)

    fun syncNow(peer: String): Boolean = ok && nativeSyncNow(handle, peer.utf8())

    /** 把 WebDAV 设置发给已配对的设备，结果见事件 offered */
    fun sendOffer(peer: String, text: String): Boolean = ok && nativeSendOffer(handle, peer.utf8(), text.utf8())

    fun setPeer(peer: String, prefsJson: String): Boolean = ok && nativeSetPeer(handle, peer.utf8(), prefsJson.utf8())

    fun forget(peer: String): Boolean = ok && nativeForget(handle, peer.utf8())

    // ---- 离线同步（ime-303），见 input-core/src/sync/folder_sync.h。Int 是它的 Status，0 为成功

    /** privateDir 放同步码和记录，要在 noBackupFilesDir 下 */
    fun offlineOpen(privateDir: String): Boolean = ok && nativeOfflineOpen(handle, privateDir.utf8())

    fun offlineCreate(): Int = if (ok) nativeOfflineCreate(handle) else NOT_OPEN

    fun offlineJoin(code: String): Int = if (ok) nativeOfflineJoin(handle, code.utf8()) else NOT_OPEN

    fun offlineLeave(): Int = if (ok) nativeOfflineLeave(handle) else NOT_OPEN

    /** 只在用户主动查看或复制时调用 */
    fun offlineCode(): String = if (ok) nativeOfflineCode(handle).str() else ""

    fun offlineStatus(): String = if (ok) nativeOfflineStatus(handle).str() else ""

    fun offlineSet(partsJson: String): Int = if (ok) nativeOfflineSet(handle, partsJson.utf8()) else NOT_OPEN

    /** 返回计划的 JSON，没能开始时为空 */
    fun offlineBegin(taskJson: String): String = if (ok) nativeOfflineBegin(handle, taskJson.utf8()).str() else ""

    /** 立即返回，结果见事件 offline_step */
    fun offlineAdvance(run: Long, reportJson: String): Int = if (ok) nativeOfflineAdvance(handle, run, reportJson.utf8()) else NOT_OPEN

    fun offlineEnd(run: Long, error: String) {
        if (ok) nativeOfflineEnd(handle, run, error.utf8())
    }

    fun offlineInvite(service: String, address: String, account: String): String =
        if (ok) nativeOfflineInvite(handle, service.utf8(), address.utf8(), account.utf8()).str() else ""

    fun offlineParseInvite(text: String): String = if (ok) nativeOfflineParseInvite(text.utf8()).str() else ""

    override fun close() {
        if (handle != 0L) nativeDestroy(handle)
        handle = 0
    }

    /** 一条蓝牙连接的收发口。两个方法都在核心的线程上回调 */
    interface LinkPort {
        /** 送出一个包，不能阻塞：1 已交给系统，0 系统队列已满（腾出后调 [Link.ready]），-1 链路断了 */
        @Keep
        fun send(packet: ByteArray): Int

        /** 连接用完了，恰好回调一次，之后要 [Link.free] */
        @Keep
        fun closed(reason: Int)
    }

    /** 核心里的一条 link（suzu_core.h 的 suzu_sync_link_*）。各方法在同一个线程上调用 */
    inner class Link internal constructor(
        private var ref: Long,
    ) {
        fun start() = nativeLinkStart(ref)

        fun packet(data: ByteArray) = nativeLinkPacket(ref, data)

        fun ready() = nativeLinkReady(ref)

        /** down：链路已经断了；否则是本机离开同步页，会先告诉对方 */
        fun close(down: Boolean) = nativeLinkClose(ref, down)

        fun free() {
            nativeLinkFree(ref)
            ref = 0
        }
    }

    fun openLink(
        central: Boolean,
        maxPacket: Int,
        port: LinkPort,
    ): Link? = if (ok) nativeLinkOpen(handle, central, maxPacket, port).takeIf { it != 0L }?.let { Link(it) } else null

    // ---- 原生层回调（在同步服务的工作线程上，不在主线程）

    /** 让 Rime 生成本机快照并合并同步目录里各设备的快照，等合并结束才返回 */
    @Keep
    fun syncUserData(): Boolean {
        val name = "SuzuSync"
        val session = RimeDaemon.createSession(name)
        return try {
            runBlocking {
                withTimeoutOrNull(6.minutes) { session.runOnReady { syncUserData() } } ?: false
            }
        } catch (e: Exception) {
            Timber.w(e, "sync: rime sync failed")
            false
        } finally {
            RimeDaemon.destroySession(name)
        }
    }

    @Keep
    fun onEvent(
        event: ByteArray,
        detail: ByteArray,
    ) {
        runCatching { listener(event.str(), detail.str()) }.onFailure { Timber.w(it, "sync: event listener failed") }
    }

    private external fun nativeCreate(user: ByteArray, name: ByteArray): Long

    private external fun nativeDestroy(handle: Long)

    private external fun nativeIdentity(handle: Long): ByteArray

    private external fun nativePeers(handle: Long): ByteArray

    private external fun nativePair(handle: Long, peer: ByteArray, asHost: Boolean): Boolean

    private external fun nativeConfirm(handle: Long, peer: ByteArray, accept: Boolean): Boolean

    private external fun nativeSyncNow(handle: Long, peer: ByteArray): Boolean
    private external fun nativeSendOffer(handle: Long, peer: ByteArray, text: ByteArray): Boolean

    private external fun nativeSetPeer(handle: Long, peer: ByteArray, prefs: ByteArray): Boolean

    private external fun nativeForget(handle: Long, peer: ByteArray): Boolean

    private external fun nativeLinkOpen(handle: Long, central: Boolean, maxPacket: Int, port: LinkPort): Long

    private external fun nativeLinkStart(link: Long)

    private external fun nativeLinkPacket(link: Long, data: ByteArray)

    private external fun nativeLinkReady(link: Long)

    private external fun nativeLinkClose(link: Long, down: Boolean)

    private external fun nativeLinkFree(link: Long)

    private external fun nativeOfflineOpen(handle: Long, privateDir: ByteArray): Boolean

    private external fun nativeOfflineCreate(handle: Long): Int

    private external fun nativeOfflineJoin(handle: Long, code: ByteArray): Int

    private external fun nativeOfflineLeave(handle: Long): Int

    private external fun nativeOfflineCode(handle: Long): ByteArray

    private external fun nativeOfflineStatus(handle: Long): ByteArray

    private external fun nativeOfflineSet(handle: Long, parts: ByteArray): Int

    private external fun nativeOfflineBegin(handle: Long, task: ByteArray): ByteArray

    private external fun nativeOfflineAdvance(handle: Long, run: Long, report: ByteArray): Int

    private external fun nativeOfflineEnd(handle: Long, run: Long, error: ByteArray)

    private external fun nativeOfflineInvite(handle: Long, service: ByteArray, address: ByteArray, account: ByteArray): ByteArray

    private external fun nativeOfflineParseInvite(text: ByteArray): ByteArray

    companion object {
        /** FolderSync::Status::NotJoined */
        private const val NOT_OPEN = 3

        private val loaded =
            runCatching { System.loadLibrary("suzu_jni") }
                .onFailure { Timber.w("SyncNative: libsuzu_jni.so not loaded") }
                .isSuccess

        private fun String.utf8() = toByteArray(Charsets.UTF_8)

        private fun ByteArray.str() = String(this, Charsets.UTF_8)
    }
}
