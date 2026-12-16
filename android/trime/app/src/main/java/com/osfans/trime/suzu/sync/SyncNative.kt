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

    /** 开始监听，返回实际端口；失败为 -1 */
    fun start(port: Int = PORT): Int = if (ok) nativeStart(handle, port) else -1

    fun identity(): String = if (ok) nativeIdentity(handle).str() else "{}"

    fun peers(): String = if (ok) nativePeers(handle).str() else "[]"

    /** asHost：本机做主机（本机的配置同步给对方），否则对方做主机 */
    fun pair(
        host: String,
        port: Int,
        asHost: Boolean,
    ): Boolean = ok && nativePair(handle, host.utf8(), port, asHost)

    fun confirm(peer: String, accept: Boolean): Boolean = ok && nativeConfirm(handle, peer.utf8(), accept)

    fun syncNow(peer: String, host: String, port: Int): Boolean = ok && nativeSyncNow(handle, peer.utf8(), host.utf8(), port)

    fun setPeer(peer: String, prefsJson: String): Boolean = ok && nativeSetPeer(handle, peer.utf8(), prefsJson.utf8())

    fun forget(peer: String): Boolean = ok && nativeForget(handle, peer.utf8())

    override fun close() {
        if (handle != 0L) nativeDestroy(handle)
        handle = 0
    }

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

    private external fun nativeStart(handle: Long, port: Int): Int

    private external fun nativeIdentity(handle: Long): ByteArray

    private external fun nativePeers(handle: Long): ByteArray

    private external fun nativePair(handle: Long, host: ByteArray, port: Int, asHost: Boolean): Boolean

    private external fun nativeConfirm(handle: Long, peer: ByteArray, accept: Boolean): Boolean

    private external fun nativeSyncNow(handle: Long, peer: ByteArray, host: ByteArray, port: Int): Boolean

    private external fun nativeSetPeer(handle: Long, peer: ByteArray, prefs: ByteArray): Boolean

    private external fun nativeForget(handle: Long, peer: ByteArray): Boolean

    companion object {
        /** 优先用的固定端口（与桌面端相同，被占用时由系统另挑） */
        const val PORT = 47321

        private val loaded =
            runCatching { System.loadLibrary("rime_jni") }
                .onFailure { Timber.w("SyncNative: librime_jni.so not loaded") }
                .isSuccess

        private fun String.utf8() = toByteArray(Charsets.UTF_8)

        private fun ByteArray.str() = String(this, Charsets.UTF_8)
    }
}
