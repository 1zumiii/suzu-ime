/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.location.LocationManager
import android.os.Build
import android.provider.Settings
import androidx.core.content.ContextCompat
import androidx.core.location.LocationManagerCompat
import com.osfans.trime.TrimeApplication
import com.osfans.trime.daemon.RimeDaemon
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.sync.webdav.OfflineCore
import com.osfans.trime.suzu.sync.webdav.OfflineOffer
import com.osfans.trime.suzu.sync.webdav.SuzuOffline
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject
import timber.log.Timber

/**
 * 设备同步（ime-201）：本机同步服务、蓝牙连接（[SyncBluetooth]）和界面状态。
 *
 * 设备之间经蓝牙直连，不需要共同的网络。只在“设备同步”页打开时接通蓝牙（[openPage]），离开就断开（[closePage]）。
 * “发现附近的设备”开关（[setNearby]）没动过时，配对过设备就算开着，否则关着。
 */
object SuzuSync {
    data class Nearby(
        val id: String,
        val name: String,
        val platform: String,
    )

    data class Peer(
        val id: String,
        val name: String,
        val platform: String,
        val userdb: Boolean,
        val cold: Boolean,
        val recent: Boolean,
        val mapping: Boolean,
        /** 本机在这对配对里是主机（配置从主机单向覆盖连接方） */
        val host: Boolean,
        /** 主机是否把配置同步给连接方（开关在主机上） */
        val config: Boolean,
        val pairedMs: Long,
        val lastMs: Long,
        val lastOk: Boolean,
        val lastError: String,
    )

    data class PairPrompt(
        val peer: String,
        val name: String,
        val platform: String,
        val code: String,
        val incoming: Boolean,
        /** 本机在这次配对里是主机 */
        val host: Boolean,
    )

    /** 给界面的一次性结果提示 */
    data class Notice(
        val seq: Long,
        val peer: String,
        val ok: Boolean,
        val text: String,
        /** 是发送 WebDAV 设置的结果 */
        val offer: Boolean = false,
    )

    internal data class State(
        val running: Boolean = false,
        val myId: String = "",
        val myName: String = "",
        val nearby: List<Nearby> = emptyList(),
        val peers: List<Peer> = emptyList(),
        val prompt: PairPrompt? = null,
        val busy: Map<String, String> = emptyMap(),
        val pairing: Boolean = false,
        val nearbyOn: Boolean = false,
        val radio: SyncBluetooth.Radio = SyncBluetooth.Radio.OFF,
        val notice: Notice? = null,
    )

    private val _state = MutableStateFlow(State())
    internal val state: StateFlow<State> = _state.asStateFlow()

    private var native: SyncNative? = null
    private var bluetooth: SyncBluetooth? = null
    private var offline: OfflineCore? = null
    private var pageOpen = false
    private var noticeSeq = 0L

    /** 用蓝牙要的权限：Android 12 起是“附近的设备”，更早的系统扫描蓝牙要位置权限 */
    val permissions: Array<String> =
        when {
            Build.VERSION.SDK_INT >= 31 ->
                arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT, Manifest.permission.BLUETOOTH_ADVERTISE)
            Build.VERSION.SDK_INT >= 23 -> arrayOf(Manifest.permission.ACCESS_FINE_LOCATION)
            else -> emptyArray()
        }

    fun needsPermission(ctx: Context): Boolean =
        permissions.any { ContextCompat.checkSelfPermission(ctx, it) != PackageManager.PERMISSION_GRANTED }

    /** Android 11 及更早：系统定位关着时扫描不报错，也扫不到任何设备 */
    fun needsLocation(ctx: Context): Boolean =
        Build.VERSION.SDK_INT in 23..30 &&
            (ctx.getSystemService(Context.LOCATION_SERVICE) as? LocationManager)?.let { !LocationManagerCompat.isLocationEnabled(it) } == true

    private fun prefs(ctx: Context) = ctx.applicationContext.getSharedPreferences("suzu_sync", Context.MODE_PRIVATE)

    // 局域网时代的开关（键 nearby）关着也能同步，不能当成用户关了蓝牙，所以换了键
    private fun nearbyEnabled(ctx: Context) = prefs(ctx).getBoolean("bluetooth", hasPeers())

    private fun hasPeers(): Boolean {
        val peers = DataManager.userDataDir.resolve("suzu_sync/peers.tsv")
        // 解除配对的设备仍留一行（公钥列为空，保留历史同步状态），不算已配对
        return peers.isFile && peers.readLines().any { !it.startsWith("#") && it.split('\t').getOrNull(3)?.isNotEmpty() == true }
    }

    @Synchronized
    fun setNearby(
        ctx: Context,
        on: Boolean,
    ) {
        prefs(ctx).edit().putBoolean("bluetooth", on).apply()
        _state.update { it.copy(nearbyOn = on) }
        updateBluetooth(ctx.applicationContext)
    }

    /** 同步页打开了，或刚拿到权限。返回 false 表示同步服务没能启动 */
    @Synchronized
    fun openPage(ctx: Context): Boolean {
        pageOpen = true
        if (!start(ctx)) return false
        refreshPeers()
        updateBluetooth(ctx.applicationContext)
        return true
    }

    @Synchronized
    fun closePage() {
        pageOpen = false
        bluetooth?.stop()
    }

    @Synchronized
    private fun updateBluetooth(app: Context) {
        val n = native
        if (n == null || !pageOpen || !_state.value.nearbyOn || needsPermission(app)) {
            bluetooth?.stop()
            return
        }
        if (bluetooth != null) return // 正在收尾的，结束后会再到这里
        bluetooth =
            SyncBluetooth(
                app,
                n,
                onRadio = { r -> _state.update { it.copy(radio = r) } },
                onFinished = {
                    synchronized(this) { bluetooth = null }
                    updateBluetooth(app)
                },
            ).also { it.start() }
    }

    fun deviceName(ctx: Context): String =
        runCatching { Settings.Global.getString(ctx.contentResolver, Settings.Global.DEVICE_NAME) }.getOrNull()
            ?.takeIf { it.isNotBlank() } ?: Build.MODEL

    @Synchronized
    private fun start(ctx: Context): Boolean {
        if (native != null) return true
        val app = ctx.applicationContext
        val name = deviceName(app)
        val n = SyncNative(DataManager.userDataDir.absolutePath, name, ::onEvent)
        if (!n.ok) return false
        native = n
        val id = runCatching { JSONObject(n.identity()).optString("id") }.getOrDefault("")
        _state.update { it.copy(running = true, myId = id, myName = name, nearbyOn = nearbyEnabled(app)) }
        return true
    }

    /** WebDAV 同步用的核心，不会打开蓝牙。privateDir 放同步码和同步包。没能启动时返回 null */
    @Synchronized
    internal fun offline(
        ctx: Context,
        privateDir: String,
    ): OfflineCore? {
        offline?.let { return it }
        if (!start(ctx)) return null
        val n = native?.takeIf { it.offlineOpen(privateDir) } ?: return null
        return OfflineCore(n).also { offline = it }
    }

    // ---- 操作（主线程调用，结果见事件）

    /** asHost：本机做主机（本机的配置同步给对方），否则对方做主机 */
    fun pair(
        n: Nearby,
        asHost: Boolean,
    ): Boolean {
        _state.update { it.copy(pairing = true) } // 先标再发起，理由同 syncNow
        val ok = native?.pair(n.id, asHost) == true
        if (!ok) _state.update { it.copy(pairing = false) }
        return ok
    }

    fun confirm(accept: Boolean) {
        val p = _state.value.prompt ?: return
        native?.confirm(p.peer, accept)
        _state.update { it.copy(prompt = null) }
    }

    /** 对方没接上时返回 false */
    fun syncNow(peer: String): Boolean {
        if (_state.value.nearby.none { it.id == peer }) return false
        // 先标“同步中”再发起：连不上时 synced 事件可能在调用返回前就到了，后标会一直转圈
        _state.update { it.copy(busy = it.busy + (peer to "connect")) }
        val ok = native?.syncNow(peer) == true
        if (!ok) _state.update { it.copy(busy = it.busy - peer) }
        return ok
    }

    /** 把 WebDAV 设置发给已配对的设备，由对方确认。没接上时返回 false */
    internal fun sendOffer(
        peer: String,
        offer: OfflineOffer,
    ): Boolean {
        val s = _state.value
        if (peer in s.busy || s.nearby.none { it.id == peer }) return false
        _state.update { it.copy(busy = it.busy + (peer to "offer")) }
        val ok = native?.sendOffer(peer, offer.text) == true
        if (!ok) _state.update { it.copy(busy = it.busy - peer) }
        return ok
    }

    fun setUserdb(
        peer: String,
        on: Boolean,
    ) = setPeer(peer, JSONObject().put("userdb", on))

    fun setCold(
        peer: String,
        on: Boolean,
    ) = setPeer(peer, JSONObject().put("cold", on))

    fun setRecent(
        peer: String,
        on: Boolean,
    ) = setPeer(peer, JSONObject().put("recent", on))

    fun setMapping(
        peer: String,
        on: Boolean,
    ) = setPeer(peer, JSONObject().put("mapping", on))

    /** 只有主机能改：是否把本机配置同步给对方 */
    fun setConfig(
        peer: String,
        on: Boolean,
    ) = setPeer(peer, JSONObject().put("config", on))

    private fun setPeer(
        peer: String,
        prefs: JSONObject,
    ): Boolean {
        val ok = native?.setPeer(peer, prefs.toString()) == true
        refreshPeers()
        return ok
    }

    fun forget(
        ctx: Context,
        peer: String,
    ): Boolean {
        // 解除最后一台后开关的默认值会变成关，先记下它是开着的，下次打开页面还能重新配对
        if (_state.value.nearbyOn) prefs(ctx).edit().putBoolean("bluetooth", true).apply()
        val ok = native?.forget(peer) == true
        refreshPeers()
        return ok
    }

    fun refreshPeers() {
        val raw = native?.peers() ?: return
        val list =
            runCatching {
                val a = JSONArray(raw)
                (0 until a.length()).map { i ->
                    val o = a.getJSONObject(i)
                    Peer(
                        o.optString("id"),
                        o.optString("name"),
                        o.optString("platform"),
                        o.optBoolean("userdb", true),
                        o.optBoolean("cold", true),
                        o.optBoolean("recent", true),
                        o.optBoolean("mapping", true),
                        o.optString("role") == "host",
                        o.optBoolean("config", true),
                        o.optLong("paired_ms"),
                        o.optLong("last_ms"),
                        o.optBoolean("last_ok"),
                        o.optString("last_error"),
                    )
                }
            }.getOrDefault(emptyList())
        _state.update { it.copy(peers = list) }
    }

    // ---- 原生层事件（工作线程）

    private fun onEvent(
        event: String,
        detail: String,
    ) {
        if (event.startsWith("offline_")) {
            offline?.onEvent(event, detail)
            return
        }
        val o = runCatching { JSONObject(detail) }.getOrDefault(JSONObject())
        val peer = o.optString("peer")
        when (event) {
            "link" ->
                _state.update { s ->
                    val others = s.nearby.filterNot { it.id == peer }
                    s.copy(nearby = if (o.optBoolean("up")) others + Nearby(peer, o.optString("name"), o.optString("platform")) else others)
                }

            "pair_code" ->
                _state.update {
                    it.copy(
                        prompt =
                            PairPrompt(
                                peer, o.optString("name"), o.optString("platform"), o.optString("code"),
                                o.optBoolean("incoming"), o.optString("role") == "host",
                            ),
                    )
                }

            "paired" -> {
                _state.update { it.copy(prompt = null, pairing = false) }
                refreshPeers()
            }

            "unpaired" -> {
                _state.update { it.copy(busy = it.busy - peer) }
                refreshPeers()
            }

            "pair_failed" ->
                _state.update {
                    it.copy(prompt = null, pairing = false, notice = Notice(++noticeSeq, peer, false, o.optString("error")))
                }

            // 含密码，只交给界面，不留在这里
            "offer" -> SuzuOffline.receive(TrimeApplication.getInstance(), o.optString("text"), o.optString("name"))

            "offered" ->
                _state.update {
                    it.copy(busy = it.busy - peer, notice = Notice(++noticeSeq, peer, o.optBoolean("ok"), o.optString("error"), offer = true))
                }

            "sync_progress" ->
                _state.update { it.copy(busy = it.busy + (peer to o.optString("stage"))) }

            "synced" -> {
                val ok = o.optBoolean("ok")
                val unpaired = o.optBoolean("unpaired")
                val text = if (ok) o.optString("note") else o.optString("error")
                _state.update { it.copy(busy = it.busy - peer, notice = Notice(++noticeSeq, peer, ok || unpaired, text)) }
                refreshPeers()
                if (ok && o.optString("config_applied", "[]") != "[]") redeploy()
            }
        }
    }

    // 收到对方的配置后重新部署，让需要部署的设置（模糊音、方案开关等）生效
    private fun redeploy() {
        TrimeApplication.getInstance().coroutineScope.launch(Dispatchers.Default) {
            val name = "SuzuSyncDeploy"
            val session = RimeDaemon.createSession(name)
            try {
                runCatching { session.runOnReady { deploy() } }.onFailure { Timber.w(it, "sync: deploy failed") }
            } finally {
                RimeDaemon.destroySession(name)
            }
        }
    }
}
