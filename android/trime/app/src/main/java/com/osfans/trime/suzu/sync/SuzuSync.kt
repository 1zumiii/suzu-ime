/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.content.Context
import android.content.pm.PackageManager
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Build
import android.provider.Settings
import androidx.core.content.ContextCompat
import com.osfans.trime.TrimeApplication
import com.osfans.trime.daemon.RimeDaemon
import com.osfans.trime.data.base.DataManager
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject
import timber.log.Timber
import java.net.Inet4Address
import java.net.InetAddress

/**
 * 设备同步（ime-201）：本机同步服务、局域网发现（DNS-SD，服务类型 [SERVICE_TYPE]）和界面状态。
 *
 * 用到同步功能才启动：打开“设备同步”页，或输入法启动时已有配对设备。启动后监听并对外广播，进程退出时结束。
 * 查找附近设备由同步页发起，每次 30 秒就停；查到的地址留着，供“立即同步”用。
 * “附近的设备”开关（[setNearby]）关掉时既不广播本机也不查找，已配对的设备只能用之前查到的地址同步。
 */
object SuzuSync {
    const val SERVICE_TYPE = "_suzu-sync._tcp"

    data class Nearby(
        val id: String,
        val name: String,
        val platform: String,
        val host: String,
        val port: Int,
        val serviceName: String,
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
        /** 最近一次连通的地址，没开附近设备发现时“立即同步”用它 */
        val addr: String,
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
    )

    data class State(
        val running: Boolean = false,
        val myId: String = "",
        val myName: String = "",
        val nearby: List<Nearby> = emptyList(),
        val peers: List<Peer> = emptyList(),
        val prompt: PairPrompt? = null,
        val busy: Map<String, String> = emptyMap(),
        val pairing: Boolean = false,
        val searching: Boolean = false,
        val nearbyOn: Boolean = false,
        val notice: Notice? = null,
    )

    private val _state = MutableStateFlow(State())
    val state: StateFlow<State> = _state.asStateFlow()

    private var native: SyncNative? = null
    private var port = -1
    private var nsd: NsdManager? = null
    private var registration: NsdManager.RegistrationListener? = null
    private var discovery: NsdManager.DiscoveryListener? = null
    private val resolveQueue = ArrayDeque<NsdServiceInfo>()
    private var resolving = false
    private var noticeSeq = 0L
    private val handler = android.os.Handler(android.os.Looper.getMainLooper())
    private val stopSearch = Runnable { stopDiscovery() }
    private const val SEARCH_MS = 30_000L

    /** Android 17 起访问局域网要 ACCESS_LOCAL_NETWORK；更早的系统不需要 */
    fun needsPermission(ctx: Context): Boolean =
        Build.VERSION.SDK_INT >= 37 &&
            ContextCompat.checkSelfPermission(ctx, LOCAL_NETWORK) != PackageManager.PERMISSION_GRANTED

    const val LOCAL_NETWORK = "android.permission.ACCESS_LOCAL_NETWORK"

    private fun prefs(ctx: Context) = ctx.applicationContext.getSharedPreferences("suzu_sync", Context.MODE_PRIVATE)

    // “发现附近的设备”默认关：要配对时再打开
    fun nearbyEnabled(ctx: Context) = prefs(ctx).getBoolean("nearby", false)

    /** “附近的设备”开关：开时广播本机并查找 30 秒；关时停止广播和查找 */
    @Synchronized
    fun setNearby(
        ctx: Context,
        on: Boolean,
    ) {
        prefs(ctx).edit().putBoolean("nearby", on).apply()
        _state.update { it.copy(nearbyOn = on) }
        if (on) {
            val id = _state.value.myId
            if (native != null) register(ctx.applicationContext, _state.value.myName, id, port)
            startDiscovery(ctx)
        } else {
            stopDiscovery()
            unregister()
        }
    }

    private fun unregister() {
        val l = registration ?: return
        registration = null
        runCatching { nsd?.unregisterService(l) }
    }

    fun deviceName(ctx: Context): String =
        runCatching { Settings.Global.getString(ctx.contentResolver, Settings.Global.DEVICE_NAME) }.getOrNull()
            ?.takeIf { it.isNotBlank() } ?: Build.MODEL

    /** 已有配对设备时启动（输入法启动时调用，没配对过就什么都不做） */
    fun startIfPaired(ctx: Context) {
        if (needsPermission(ctx)) return
        val peers = DataManager.userDataDir.resolve("suzu_sync/peers.tsv")
        // 解除配对的设备仍留一行（公钥列为空，保留历史同步状态），不算已配对
        if (!peers.isFile || peers.readLines().none { !it.startsWith("#") && it.split('\t').getOrNull(3)?.isNotEmpty() == true }) return
        start(ctx)
    }

    @Synchronized
    fun start(ctx: Context): Boolean {
        if (native != null) return true
        val app = ctx.applicationContext
        val name = deviceName(app)
        val n = SyncNative(DataManager.userDataDir.absolutePath, name, ::onEvent)
        if (!n.ok) return false
        val p = n.start()
        if (p <= 0) {
            n.close()
            return false
        }
        native = n
        port = p
        val id = runCatching { JSONObject(n.identity()).optString("id") }.getOrDefault("")
        val on = nearbyEnabled(app)
        _state.update { it.copy(running = true, myId = id, myName = name, nearbyOn = on) }
        refreshPeers()
        if (on) register(app, name, id, p)
        return true
    }

    private fun register(
        ctx: Context,
        name: String,
        id: String,
        port: Int,
    ) {
        if (registration != null) return
        val manager = ctx.getSystemService(Context.NSD_SERVICE) as? NsdManager ?: return
        nsd = manager
        val info =
            NsdServiceInfo().apply {
                serviceName = name
                serviceType = SERVICE_TYPE
                setPort(port)
                setAttribute("id", id)
                setAttribute("platform", "android")
            }
        val l =
            object : NsdManager.RegistrationListener {
                override fun onServiceRegistered(info: NsdServiceInfo) = Timber.d("sync: registered ${info.serviceName}")

                override fun onRegistrationFailed(
                    info: NsdServiceInfo,
                    code: Int,
                ) = Timber.w("sync: register failed $code")

                override fun onServiceUnregistered(info: NsdServiceInfo) {}

                override fun onUnregistrationFailed(
                    info: NsdServiceInfo,
                    code: Int,
                ) {}
            }
        runCatching { manager.registerService(info, NsdManager.PROTOCOL_DNS_SD, l) }
            .onSuccess { registration = l }
            .onFailure { Timber.w(it, "sync: register failed") }
    }

    /** 查找附近设备 30 秒（已在查找时从现在起重新计时） */
    @Synchronized
    fun startDiscovery(ctx: Context) {
        if (!nearbyEnabled(ctx)) return
        handler.removeCallbacks(stopSearch)
        handler.postDelayed(stopSearch, SEARCH_MS)
        if (discovery != null) return
        val manager = nsd ?: (ctx.applicationContext.getSystemService(Context.NSD_SERVICE) as? NsdManager) ?: return
        nsd = manager
        val l =
            object : NsdManager.DiscoveryListener {
                override fun onDiscoveryStarted(type: String) {}

                override fun onDiscoveryStopped(type: String) {}

                override fun onStartDiscoveryFailed(
                    type: String,
                    code: Int,
                ) {
                    Timber.w("sync: discovery failed $code")
                    synchronized(this@SuzuSync) { discovery = null }
                }

                override fun onStopDiscoveryFailed(
                    type: String,
                    code: Int,
                ) {}

                override fun onServiceFound(info: NsdServiceInfo) = enqueueResolve(info)

                override fun onServiceLost(info: NsdServiceInfo) {
                    _state.update { s -> s.copy(nearby = s.nearby.filterNot { it.serviceName == info.serviceName }) }
                }
            }
        runCatching { manager.discoverServices(SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, l) }
            .onSuccess {
                discovery = l
                _state.update { it.copy(searching = true) }
            }.onFailure { Timber.w(it, "sync: discovery failed") }
    }

    // 停止查找；查到的地址留着（对方换了地址时立即同步会连不上，再查一次即可）
    @Synchronized
    fun stopDiscovery() {
        handler.removeCallbacks(stopSearch)
        val l = discovery ?: return
        discovery = null
        runCatching { nsd?.stopServiceDiscovery(l) }
        resolveQueue.clear()
        _state.update { it.copy(searching = false) }
    }

    // 旧系统上 NsdManager 同一时间只能解析一个服务，排队逐个解析
    @Synchronized
    private fun enqueueResolve(info: NsdServiceInfo) {
        resolveQueue.addLast(info)
        resolveNext()
    }

    @Synchronized
    private fun resolveNext() {
        if (resolving) return
        val manager = nsd ?: return
        val info = resolveQueue.removeFirstOrNull() ?: return
        resolving = true
        val l =
            object : NsdManager.ResolveListener {
                override fun onResolveFailed(
                    info: NsdServiceInfo,
                    code: Int,
                ) = done()

                override fun onServiceResolved(info: NsdServiceInfo) {
                    onResolved(info)
                    done()
                }

                private fun done() {
                    synchronized(this@SuzuSync) { resolving = false }
                    resolveNext()
                }
            }
        @Suppress("DEPRECATION")
        runCatching { manager.resolveService(info, l) }.onFailure {
            resolving = false
        }
    }

    private fun onResolved(info: NsdServiceInfo) {
        val id = info.attributes["id"]?.let { String(it, Charsets.UTF_8) } ?: return
        if (id.isEmpty() || id == _state.value.myId) return
        val platform = info.attributes["platform"]?.let { String(it, Charsets.UTF_8) } ?: ""
        val host = pickAddress(info) ?: return
        val n = Nearby(id, info.serviceName, platform, host, info.port, info.serviceName)
        _state.update { s -> s.copy(nearby = s.nearby.filterNot { it.id == id } + n) }
    }

    private fun pickAddress(info: NsdServiceInfo): String? {
        val all: List<InetAddress> =
            if (Build.VERSION.SDK_INT >= 34) {
                info.hostAddresses
            } else {
                @Suppress("DEPRECATION")
                listOfNotNull(info.host)
            }
        val a = all.firstOrNull { it is Inet4Address } ?: all.firstOrNull() ?: return null
        return a.hostAddress
    }

    // ---- 操作（主线程调用，结果见事件）

    /** asHost：本机做主机（本机的配置同步给对方），否则对方做主机 */
    fun pair(
        n: Nearby,
        asHost: Boolean,
    ): Boolean {
        val ok = native?.pair(n.host, n.port, asHost) == true
        if (ok) _state.update { it.copy(pairing = true) }
        return ok
    }

    fun confirm(accept: Boolean) {
        val p = _state.value.prompt ?: return
        native?.confirm(p.peer, accept)
        _state.update { it.copy(prompt = null) }
    }

    /** 不知道对方地址（没查到过、也没连通过）时返回 false */
    fun syncNow(peer: String): Boolean {
        val n = _state.value.nearby.firstOrNull { it.id == peer }
        // 刚查到的地址优先，否则用上次连通的地址（由核心记录）
        // 先标“同步中”再发起：连不上时 synced 事件可能在调用返回前就到了，后标会一直转圈
        _state.update { it.copy(busy = it.busy + (peer to "connect")) }
        val ok = native?.syncNow(peer, n?.host ?: "", n?.port ?: 0) == true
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

    fun forget(peer: String): Boolean {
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
                        o.optString("addr"),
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
        val o = runCatching { JSONObject(detail) }.getOrDefault(JSONObject())
        val peer = o.optString("peer")
        when (event) {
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
