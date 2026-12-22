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

    fun setPeer(peer: String, prefsJson: String): Boolean = ok && nativeSetPeer(handle, peer.utf8(), prefsJson.utf8())

    fun forget(peer: String): Boolean = ok && nativeForget(handle, peer.utf8())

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

    private external fun nativeSetPeer(handle: Long, peer: ByteArray, prefs: ByteArray): Boolean

    private external fun nativeForget(handle: Long, peer: ByteArray): Boolean

    private external fun nativeLinkOpen(handle: Long, central: Boolean, maxPacket: Int, port: LinkPort): Long

    private external fun nativeLinkStart(link: Long)

    private external fun nativeLinkPacket(link: Long, data: ByteArray)

    private external fun nativeLinkReady(link: Long)

    private external fun nativeLinkClose(link: Long, down: Boolean)

    private external fun nativeLinkFree(link: Long)

    companion object {
        private val loaded =
            runCatching { System.loadLibrary("suzu_jni") }
                .onFailure { Timber.w("SyncNative: libsuzu_jni.so not loaded") }
                .isSuccess

        private fun String.utf8() = toByteArray(Charsets.UTF_8)

        private fun ByteArray.str() = String(this, Charsets.UTF_8)
    }
}
