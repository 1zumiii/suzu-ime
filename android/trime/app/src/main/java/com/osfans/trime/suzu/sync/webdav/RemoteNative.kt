/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync.webdav

import androidx.annotation.Keep
import org.json.JSONArray
import org.json.JSONObject

/** 共享的搬运流程与 WebDAV 适配器，JNI 在 suzu_remote_jni.cc。probe 和 run 会阻塞，期间在同一个线程上回调 [Port] */
internal object RemoteNative {
    interface Port {
        /** 返回值依次为状态码、错误代号、正文，之后是名称、值交替的响应头 */
        @Keep
        fun http(
            method: ByteArray,
            path: Array<ByteArray>,
            directory: Boolean,
            headers: Array<ByteArray>,
            body: ByteArray,
        ): Array<ByteArray>

        @Keep
        fun cancelled(): Boolean

        /** 没能开始时返回 null */
        @Keep
        fun begin(task: ByteArray): ByteArray?

        @Keep
        fun advance(
            run: Long,
            report: ByteArray,
        ): ByteArray

        @Keep
        fun end(
            run: Long,
            error: ByteArray,
        )
    }

    /** 可用的一种服务，由适配器声明 */
    data class Adapter(
        val id: String,
        val name: String,
        /** 预先填好的地址，没有时为空 */
        val preset: String,
        val passwordLabel: String,
        val passwordHelp: String,
    )

    val adapters: List<Adapter> by lazy {
        runCatching {
            val a = JSONArray(nativeAdapters().decodeToString())
            (0 until a.length()).map { i ->
                val o = a.getJSONObject(i)
                val fields = o.getJSONArray("fields")
                val byKind = (0 until fields.length()).map { fields.getJSONObject(it) }.associateBy { it.optString("kind") }
                Adapter(
                    o.getString("id"),
                    o.getString("name"),
                    byKind["url"]?.optString("preset").orEmpty(),
                    byKind["password"]?.optString("label").orEmpty(),
                    byKind["password"]?.optString("help_url").orEmpty(),
                )
            }
        }.getOrDefault(emptyList())
    }

    fun probe(
        adapter: String,
        name: String,
        port: Port,
    ) = JSONObject(nativeProbe(adapter.encodeToByteArray(), name.encodeToByteArray(), port).decodeToString())

    fun run(
        adapter: String,
        task: String,
        server: String,
        port: Port,
    ) = JSONObject(nativeRun(adapter.encodeToByteArray(), task.encodeToByteArray(), server.encodeToByteArray(), port).decodeToString())

    /** 失败后等多少秒可以自动重试，-1 为要等用户处理 */
    fun retry(
        failure: String,
        retryAfter: Int,
        failures: Int,
    ): Int = nativeRetry(failure.encodeToByteArray(), retryAfter, failures)

    private external fun nativeAdapters(): ByteArray

    private external fun nativeProbe(
        adapter: ByteArray,
        name: ByteArray,
        port: Port,
    ): ByteArray

    private external fun nativeRun(
        adapter: ByteArray,
        task: ByteArray,
        server: ByteArray,
        port: Port,
    ): ByteArray

    private external fun nativeRetry(
        failure: ByteArray,
        retryAfter: Int,
        failures: Int,
    ): Int
}
