/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothGattServer
import android.bluetooth.BluetoothGattServerCallback
import android.bluetooth.BluetoothGattService
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.bluetooth.le.AdvertiseCallback
import android.bluetooth.le.AdvertiseData
import android.bluetooth.le.AdvertiseSettings
import android.bluetooth.le.BluetoothLeAdvertiser
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.ParcelUuid
import android.os.SystemClock
import timber.log.Timber
import java.util.UUID

/**
 * 同步页打开期间的蓝牙连接。一个实例用一次：[start] 到 [stop]，收尾后回调 [onFinished]。
 *
 * 安卓同时做两种角色：广播等 Windows 来连（外设），扫描并连接 Mac 和别的手机（中心）。每接上一台就在核心里开一条 link，
 * 之后只搬运包，分片、流控、加密都在核心里（suzu_core.h 的 suzu_sync_link_*）。特征不要求加密，系统不会弹配对窗口。
 *
 * 状态只在 [handler] 线程上改，系统回调一律先转过来。只有 [Conn.send] 在核心的发送线程上直接调系统接口。
 */
@SuppressLint("MissingPermission") // SuzuSync 确认有权限后才创建
internal class SyncBluetooth(
    private val context: Context,
    private val native: SyncNative,
    private val onRadio: (Radio) -> Unit,
    private val onFinished: () -> Unit,
) {
    enum class Radio { OFF, STARTING, ON, DISABLED, UNSUPPORTED }

    private val manager = context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager
    private var server: BluetoothGattServer? = null
    private var output: BluetoothGattCharacteristic? = null
    private var advertiser: BluetoothLeAdvertiser? = null
    private var scanner: BluetoothLeScanner? = null
    private val outgoing = HashMap<String, Outgoing>()
    private val incoming = HashMap<String, Incoming>()
    private val mtus = HashMap<String, Int>()
    private val retryAt = HashMap<String, Long>()
    private var stopping = false
    private var finished = false

    fun start() =
        post {
            context.registerReceiver(
                adapterState,
                IntentFilter(BluetoothAdapter.ACTION_STATE_CHANGED),
                null,
                handler,
            )
            begin()
        }

    /** 离开同步页：先由核心发关闭包请对方断开，等不到就由本机断开 */
    fun stop() =
        post {
            if (stopping || finished) return@post
            stopping = true
            stopScan()
            runCatching { advertiser?.stopAdvertising(advertising) }
            (outgoing.values + incoming.values).forEach { it.leave() }
            if (checkFinished()) return@post
            later(STOP_GRACE_MS) { (outgoing.values + incoming.values).forEach { it.disconnect() } }
            later(STOP_GRACE_MS + DISCONNECT_MS) { finish() }
        }

    private fun begin() {
        val adapter = manager?.adapter ?: return onRadio(Radio.UNSUPPORTED)
        if (!adapter.isEnabled) return onRadio(Radio.DISABLED)
        onRadio(Radio.STARTING)
        startServer(adapter)
        scan(ScanSettings.SCAN_MODE_LOW_LATENCY)
        onRadio(if (scanner == null && server == null) Radio.UNSUPPORTED else Radio.ON)
    }

    private val adapterState =
        object : BroadcastReceiver() {
            override fun onReceive(
                c: Context,
                i: Intent,
            ) {
                if (finished) return
                when (i.getIntExtra(BluetoothAdapter.EXTRA_STATE, 0)) {
                    BluetoothAdapter.STATE_ON -> if (!stopping && server == null && scanner == null) begin()
                    BluetoothAdapter.STATE_TURNING_OFF, BluetoothAdapter.STATE_OFF -> {
                        teardown()
                        if (!checkFinished()) onRadio(Radio.DISABLED)
                    }
                }
            }
        }

    // 蓝牙关掉后系统不一定再给回调，直接放下所有连接
    private fun teardown() {
        stopScan()
        (outgoing.values + incoming.values).forEach { it.gone() }
        runCatching { advertiser?.stopAdvertising(advertising) }
        runCatching { server?.close() }
        advertiser = null
        server = null
        output = null
        mtus.clear()
    }

    private fun checkFinished(): Boolean {
        if (!stopping || outgoing.isNotEmpty() || incoming.isNotEmpty()) return false
        finish()
        return true
    }

    private fun finish() {
        if (finished) return
        finished = true
        teardown()
        runCatching { context.unregisterReceiver(adapterState) }
        onRadio(Radio.OFF)
        onFinished()
    }

    // ---- 一条连接

    private abstract inner class Conn(
        val device: BluetoothDevice,
    ) : SyncNative.LinkPort {
        protected var link: SyncNative.Link? = null
        private var isGone = false

        // 安卓要求等上一个包的回调才能送下一个
        @Volatile private var sending = false

        /** 把包交给系统，成功后系统一定会回调 [sent] */
        protected abstract fun write(packet: ByteArray): Boolean

        /** 本机断开。断开后系统回调到 [gone]，等不到也会走到 */
        abstract fun disconnect()

        protected abstract fun linkClosed(reason: Int)

        protected abstract fun release()

        protected fun open(
            central: Boolean,
            mtu: Int,
        ): Boolean {
            val l = native.openLink(central, (mtu - 3).coerceIn(MIN_PACKET, MAX_PACKET), this) ?: return false
            link = l
            l.start()
            return true
        }

        override fun send(packet: ByteArray): Int {
            if (sending) return 0
            sending = true
            if (runCatching { write(packet) }.getOrDefault(false)) return 1
            sending = false
            later(RETRY_MS) { link?.ready() } // 不会有回调，稍后自己重试。一直不成功时核心会按超时关闭
            return 0
        }

        fun sent() {
            sending = false // 要先清掉再唤醒，否则可能漏掉一次唤醒
            link?.ready()
        }

        fun receive(packet: ByteArray) {
            link?.packet(packet)
        }

        override fun closed(reason: Int) {
            post {
                link?.free()
                link = null
                if (!isGone) linkClosed(reason)
            }
        }

        fun leave() {
            val l = link
            if (l != null) l.close(false) else disconnect()
        }

        /** 连接已经断开 */
        fun gone() {
            if (isGone) return
            isGone = true
            link?.close(true)
            release()
        }
    }

    // ---- 中心：扫描并连接 Mac 和别的手机

    private fun scan(mode: Int) {
        if (stopping || finished) return
        stopScan()
        val s = manager?.adapter?.bluetoothLeScanner ?: return
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(SERVICE)).build()
        runCatching { s.startScan(listOf(filter), ScanSettings.Builder().setScanMode(mode).build(), scanning) }
            .onSuccess { scanner = s }
            .onFailure { Timber.w(it, "sync: scan failed") }
    }

    private fun stopScan() {
        runCatching { scanner?.stopScan(scanning) }
        scanner = null
    }

    private val scanning =
        object : ScanCallback() {
            override fun onScanResult(
                type: Int,
                r: ScanResult,
            ) = post { found(r.device) }

            // 半分钟内开始扫描的次数有上限，过一会儿再试
            override fun onScanFailed(code: Int) =
                post {
                    Timber.w("sync: scan failed $code")
                    scanner = null
                    later(SCAN_RETRY_MS) { if (scanner == null && manager?.adapter?.isEnabled == true) scan(ScanSettings.SCAN_MODE_LOW_LATENCY) }
                }
        }

    private fun found(d: BluetoothDevice) {
        if (stopping || finished || d.address in outgoing) return
        if (outgoing.values.any { !it.ready }) return // 一次只连一台
        if (SystemClock.elapsedRealtime() < (retryAt[d.address] ?: 0L)) return
        stopScan() // 边扫描边连接容易失败
        Outgoing(d).also { outgoing[d.address] = it }.connect()
    }

    private inner class Outgoing(
        device: BluetoothDevice,
    ) : Conn(device) {
        /** 已订阅，能收发 */
        var ready = false
            private set
        private var gatt: BluetoothGatt? = null
        private var input: BluetoothGattCharacteristic? = null
        private var mtu = DEFAULT_MTU
        private var discovering = false
        private var disconnecting = false

        fun connect() {
            gatt =
                when {
                    Build.VERSION.SDK_INT >= 26 ->
                        device.connectGatt(
                            context,
                            false,
                            callback,
                            BluetoothDevice.TRANSPORT_LE,
                            BluetoothDevice.PHY_LE_1M_MASK or BluetoothDevice.PHY_LE_2M_MASK,
                            handler,
                        )
                    Build.VERSION.SDK_INT >= 23 -> device.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
                    else -> device.connectGatt(context, false, callback)
                }
            if (gatt == null) return gone()
            later(SETUP_MS) { if (!ready) fail("timeout") }
        }

        private fun fail(why: String) {
            if (disconnecting) return
            Timber.w("sync: connect failed, $why")
            disconnect()
        }

        // 依次：连接 → 2M 物理层 → MTU → 高速连接 → 取服务 → 订阅。安卓同一时刻只能有一个 GATT 操作
        private val callback =
            object : BluetoothGattCallback() {
                override fun onConnectionStateChange(
                    g: BluetoothGatt,
                    status: Int,
                    state: Int,
                ) = post {
                    if (state == BluetoothProfile.STATE_DISCONNECTED) return@post gone()
                    if (state != BluetoothProfile.STATE_CONNECTED || disconnecting) return@post
                    if (Build.VERSION.SDK_INT >= 26) {
                        g.setPreferredPhy(BluetoothDevice.PHY_LE_2M_MASK, BluetoothDevice.PHY_LE_2M_MASK, BluetoothDevice.PHY_OPTION_NO_PREFERRED)
                    }
                    if (!g.requestMtu(REQUEST_MTU)) fail("mtu")
                }

                override fun onMtuChanged(
                    g: BluetoothGatt,
                    value: Int,
                    status: Int,
                ) = post {
                    if (status == BluetoothGatt.GATT_SUCCESS) mtu = value
                    if (discovering || disconnecting) return@post // 对方也会发起 MTU 协商，只往下走一次
                    discovering = true
                    g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH)
                    if (!g.discoverServices()) fail("discover")
                }

                override fun onServicesDiscovered(
                    g: BluetoothGatt,
                    status: Int,
                ) = post {
                    if (input != null || disconnecting) return@post
                    val service = g.getService(SERVICE)
                    val out = service?.getCharacteristic(OUTPUT)
                    val cccd = out?.getDescriptor(CCCD)
                    input = service?.getCharacteristic(INPUT)
                    if (input == null || cccd == null) return@post fail("no service, status $status")
                    if (!g.setCharacteristicNotification(out, true) || !subscribe(g, cccd)) fail("subscribe")
                }

                override fun onDescriptorWrite(
                    g: BluetoothGatt,
                    d: BluetoothGattDescriptor,
                    status: Int,
                ) = post {
                    if (ready || disconnecting) return@post
                    if (status != BluetoothGatt.GATT_SUCCESS) return@post fail("subscribe status $status")
                    if (stopping || !open(central = true, mtu = mtu)) return@post fail("open link")
                    ready = true
                    early.forEach(::receive)
                    early.clear()
                    scan(ScanSettings.SCAN_MODE_LOW_POWER) // 继续找其他设备，少占传输的时间
                }

                override fun onCharacteristicChanged(
                    g: BluetoothGatt,
                    c: BluetoothGattCharacteristic,
                    value: ByteArray,
                ) = post { arrived(value) }

                @Deprecated("Android 13 以前走这里")
                @Suppress("DEPRECATION")
                override fun onCharacteristicChanged(
                    g: BluetoothGatt,
                    c: BluetoothGattCharacteristic,
                ) {
                    val value = c.value?.copyOf() ?: return
                    post { arrived(value) }
                }

                override fun onCharacteristicWrite(
                    g: BluetoothGatt,
                    c: BluetoothGattCharacteristic,
                    status: Int,
                ) = post { sent() }
            }

        // 对方一收到订阅就可能发包，比本机的订阅回调先到
        private val early = ArrayList<ByteArray>()

        private fun arrived(value: ByteArray) {
            if (ready) receive(value) else early += value
        }

        @Suppress("DEPRECATION")
        private fun subscribe(
            g: BluetoothGatt,
            d: BluetoothGattDescriptor,
        ): Boolean {
            val on = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
            if (Build.VERSION.SDK_INT >= 33) return g.writeDescriptor(d, on) == BluetoothStatusCodes.SUCCESS
            d.value = on
            return g.writeDescriptor(d)
        }

        @Suppress("DEPRECATION")
        override fun write(packet: ByteArray): Boolean {
            val g = gatt ?: return false
            val c = input ?: return false
            val type = BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
            if (Build.VERSION.SDK_INT >= 33) return g.writeCharacteristic(c, packet, type) == BluetoothStatusCodes.SUCCESS
            c.writeType = type
            c.value = packet
            return g.writeCharacteristic(c)
        }

        // 外设不能主动断开，link 一关就由这边断开
        override fun linkClosed(reason: Int) {
            val wait = if (reason == CLOSE_DUPLICATE || reason == CLOSE_VERSION) REFUSED_MS else RECONNECT_MS
            retryAt[device.address] = SystemClock.elapsedRealtime() + wait
            disconnect()
        }

        override fun disconnect() {
            if (disconnecting) return
            disconnecting = true
            val g = gatt ?: return gone()
            g.disconnect()
            later(DISCONNECT_MS) { gone() }
        }

        override fun release() {
            runCatching { gatt?.close() }
            gatt = null
            outgoing.remove(device.address)
            retryAt[device.address] = maxOf(retryAt[device.address] ?: 0L, SystemClock.elapsedRealtime() + RECONNECT_MS)
            if (!checkFinished() && manager?.adapter?.isEnabled == true) scan(ScanSettings.SCAN_MODE_LOW_LATENCY)
        }
    }

    // ---- 外设：广播，等 Windows 和别的手机来连

    private fun startServer(adapter: BluetoothAdapter) {
        val adv = adapter.bluetoothLeAdvertiser ?: return // 有的手机不支持广播，仍可以去连 Mac
        val s = manager?.openGattServer(context, serverCallback) ?: return
        val input =
            BluetoothGattCharacteristic(
                INPUT,
                BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE,
                BluetoothGattCharacteristic.PERMISSION_WRITE,
            )
        val out =
            BluetoothGattCharacteristic(
                OUTPUT,
                BluetoothGattCharacteristic.PROPERTY_NOTIFY,
                BluetoothGattCharacteristic.PERMISSION_READ,
            )
        out.addDescriptor(
            BluetoothGattDescriptor(CCCD, BluetoothGattDescriptor.PERMISSION_READ or BluetoothGattDescriptor.PERMISSION_WRITE),
        )
        val service = BluetoothGattService(SERVICE, BluetoothGattService.SERVICE_TYPE_PRIMARY)
        service.addCharacteristic(input)
        service.addCharacteristic(out)
        advertiser = adv
        server = s
        output = out
        s.addService(service)
    }

    // 广播里只放服务 UUID。带名称只能带系统的设备名，会暴露用户起的名字，也放不下
    private fun advertise() {
        val adv = advertiser ?: return
        if (stopping) return
        val settings =
            AdvertiseSettings
                .Builder()
                .setAdvertiseMode(AdvertiseSettings.ADVERTISE_MODE_LOW_LATENCY)
                .setTxPowerLevel(AdvertiseSettings.ADVERTISE_TX_POWER_HIGH)
                .setConnectable(true)
                .build()
        val data = AdvertiseData.Builder().addServiceUuid(ParcelUuid(SERVICE)).build()
        runCatching {
            adv.stopAdvertising(advertising)
            adv.startAdvertising(settings, data, advertising)
        }.onFailure { Timber.w(it, "sync: advertise failed") }
    }

    private val advertising =
        object : AdvertiseCallback() {
            override fun onStartFailure(code: Int) = Timber.w("sync: advertise failed $code")
        }

    private val serverCallback =
        object : BluetoothGattServerCallback() {
            override fun onServiceAdded(
                status: Int,
                service: BluetoothGattService,
            ) = post { if (status == BluetoothGatt.GATT_SUCCESS) advertise() else Timber.w("sync: add service failed $status") }

            // 本机主动连出去的设备也会报到这里，所以连接时什么都不做，等对方订阅
            override fun onConnectionStateChange(
                d: BluetoothDevice,
                status: Int,
                state: Int,
            ) = post {
                if (state != BluetoothProfile.STATE_DISCONNECTED) return@post
                mtus.remove(d.address)
                incoming[d.address]?.gone()
            }

            override fun onMtuChanged(
                d: BluetoothDevice,
                mtu: Int,
            ) = post { mtus[d.address] = mtu }

            override fun onDescriptorReadRequest(
                d: BluetoothDevice,
                id: Int,
                offset: Int,
                desc: BluetoothGattDescriptor,
            ) = post {
                val on = d.address in incoming
                val value = if (on) BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE else BluetoothGattDescriptor.DISABLE_NOTIFICATION_VALUE
                server?.sendResponse(d, id, BluetoothGatt.GATT_SUCCESS, offset, value.copyOfRange(offset.coerceIn(0, value.size), value.size))
            }

            override fun onDescriptorWriteRequest(
                d: BluetoothDevice,
                id: Int,
                desc: BluetoothGattDescriptor,
                prepared: Boolean,
                needResponse: Boolean,
                offset: Int,
                value: ByteArray?,
            ) = post {
                val ours = desc.uuid == CCCD && !stopping
                if (needResponse) {
                    server?.sendResponse(d, id, if (ours) BluetoothGatt.GATT_SUCCESS else BluetoothGatt.GATT_FAILURE, offset, value)
                }
                if (!ours) return@post
                incoming[d.address]?.gone()
                if (value.contentEquals(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE)) {
                    Incoming(d).also { incoming[d.address] = it }.subscribed()
                }
            }

            override fun onCharacteristicWriteRequest(
                d: BluetoothDevice,
                id: Int,
                ch: BluetoothGattCharacteristic,
                prepared: Boolean,
                needResponse: Boolean,
                offset: Int,
                value: ByteArray?,
            ) = post {
                if (needResponse) server?.sendResponse(d, id, BluetoothGatt.GATT_SUCCESS, offset, value)
                if (ch.uuid == INPUT && value != null) incoming[d.address]?.receive(value)
            }

            override fun onNotificationSent(
                d: BluetoothDevice,
                status: Int,
            ) = post { incoming[d.address]?.sent() }
        }

    private inner class Incoming(
        device: BluetoothDevice,
    ) : Conn(device) {
        fun subscribed() {
            val s = server ?: return gone()
            s.connect(device, false) // 服务端也登记这条连接，之后 cancelConnection 才能真正断开
            if (Build.VERSION.SDK_INT >= 26) {
                s.setPreferredPhy(device, BluetoothDevice.PHY_LE_2M_MASK, BluetoothDevice.PHY_LE_2M_MASK, BluetoothDevice.PHY_OPTION_NO_PREFERRED)
            }
            if (!open(central = false, mtu = mtus[device.address] ?: DEFAULT_MTU)) disconnect()
        }

        @Suppress("DEPRECATION")
        override fun write(packet: ByteArray): Boolean {
            val s = server ?: return false
            val c = output ?: return false
            if (Build.VERSION.SDK_INT >= 33) return s.notifyCharacteristicChanged(device, c, false, packet) == BluetoothStatusCodes.SUCCESS
            // 旧接口经特征对象传值，几台设备共用它，各自的发送线程要错开
            return synchronized(c) {
                c.value = packet
                s.notifyCharacteristicChanged(device, c, false)
            }
        }

        // 约定由中心断开，等不到再由本机断开
        override fun linkClosed(reason: Int) = later(PEER_DISCONNECT_MS) { disconnect() }

        override fun disconnect() {
            if (incoming[device.address] !== this) return
            server?.cancelConnection(device)
            later(DISCONNECT_MS) { gone() }
        }

        override fun release() {
            if (incoming[device.address] === this) incoming.remove(device.address)
            if (!checkFinished()) advertise() // 有的系统接上一台后就不再广播，断开后重新开始
        }
    }

    companion object {
        private val SERVICE = UUID.fromString("7062DE7D-EDB9-4225-A2E3-C54371B9714C")
        private val INPUT = UUID.fromString("3EA2051B-9A9B-47B3-A120-DC1ED327CCB1") // 中心 → 外设，无响应写
        private val OUTPUT = UUID.fromString("FC49797B-D17A-431C-AA87-F11A28C2C029") // 外设 → 中心，通知
        private val CCCD = UUID.fromString("00002902-0000-1000-8000-00805F9B34FB")

        private const val DEFAULT_MTU = 23
        private const val REQUEST_MTU = 517
        private const val MIN_PACKET = 20
        private const val MAX_PACKET = 512

        // 核心关闭 link 的原因（packet_stream.h 的 LinkClose）
        private const val CLOSE_VERSION = 4
        private const val CLOSE_DUPLICATE = 6

        private const val RETRY_MS = 10L
        private const val SETUP_MS = 15_000L
        private const val RECONNECT_MS = 3_000L
        private const val REFUSED_MS = 60_000L
        private const val SCAN_RETRY_MS = 10_000L
        private const val PEER_DISCONNECT_MS = 1_000L
        private const val STOP_GRACE_MS = 1_500L
        private const val DISCONNECT_MS = 3_000L

        // 进程内共用一个线程，不退出：核心可能在页面关掉之后才报告 link 用完
        private val handler by lazy { Handler(HandlerThread("suzu-sync-ble").apply { start() }.looper) }

        private fun post(block: () -> Unit) {
            handler.post(block)
        }

        private fun later(
            ms: Long,
            block: () -> Unit,
        ) {
            handler.postDelayed(block, ms)
        }
    }
}
