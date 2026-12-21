/*
 * SPDX-FileCopyrightText: 2026 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.selects.onTimeout
import kotlinx.coroutines.selects.select
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import java.net.HttpURLConnection
import java.net.URL

/**
 * Cloudflare R2 上的下载镜像（download.suzu-ime.com）。GitHub 连不上时，检查更新和下载 APK 改走这里。
 * 镜像由仓库的 Sync Release Mirror 工作流维护：四个安装包都对过 GitHub 发布的 SHA-256，才更新 latest.json。
 */
object ReleaseMirror {
    const val BASE = "https://download.suzu-ime.com/"
    private const val MANIFEST = BASE + "latest.json"
    private val VERSION = Regex("v\\d+\\.\\d+\\.\\d+")
    private val SHA = Regex("[0-9a-f]{64}")

    /** 第二个镜像：腾讯云 EdgeOne 全球加速，回源到同一个 R2，内容相同。Cloudflare 那条线不通时再试它 */
    private const val BACKUP = "https://mirror.suzu-ime.com/"

    /** 镜像地址依次可试的线路：Cloudflare，再 EdgeOne。不是镜像的地址原样返回 */
    fun alternates(url: String): List<String> =
        if (url.startsWith(BASE)) listOf(url, BACKUP + url.removePrefix(BASE)) else listOf(url)

    /** 延迟竞速时，前一路还没结果，隔多久加发下一路 */
    @Volatile var hedgeDelayMs = 1000L

    private val hedgeScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)

    /**
     * 延迟竞速（hedged requests），用于读名录、清单这类小请求：先发第一路（通常是 GitHub），
     * 还没结果时每隔 [hedgeDelayMs] 加发下一路，某一路失败就立刻发下一路。
     * 先拿到有效结果的那路胜出，其余取消（阻塞的连接在后台自行超时，不再等它）；都失败时抛出第一路的错误。
     * GitHub 正常时镜像收不到请求。
     */
    @OptIn(ExperimentalCoroutinesApi::class)
    suspend fun <T> hedged(attempts: List<() -> T>): T {
        require(attempts.isNotEmpty())
        val results = Channel<Pair<Int, Result<T>>>(Channel.UNLIMITED)
        val jobs = mutableListOf<Job>()
        val errors = arrayOfNulls<Throwable>(attempts.size)
        var next = 0
        var pending = 0
        fun start() {
            val i = next++
            pending++
            jobs += hedgeScope.launch { results.send(i to runCatching { attempts[i]() }) }
        }
        start()
        try {
            while (pending > 0) {
                // 结果与计时用 select 一起等：withTimeoutOrNull 包住 receive 时，结果恰在超时那一刻到达会被丢掉，
                // pending 减不到 0，其余几路都失败后最后的 receive 会一直等下去
                val r = if (next < attempts.size) {
                    select<Pair<Int, Result<T>>?> {
                        results.onReceive { it }
                        onTimeout(hedgeDelayMs) { null }
                    }
                } else {
                    results.receive()
                }
                if (r == null) {
                    start()
                    continue
                }
                pending--
                val (i, result) = r
                result.onSuccess { return it }
                errors[i] = result.exceptionOrNull()
                if (next < attempts.size) start()
            }
            throw errors[0] ?: errors.filterNotNull().first()
        } finally {
            jobs.forEach { it.cancel() }
        }
    }

    /** 同上，供已在后台线程上的阻塞代码调用 */
    fun <T> hedgedBlocking(attempts: List<() -> T>): T = runBlocking { hedged(attempts) }

    /** 依次试每个地址，返回第一个成功的结果；都失败时抛出最后一个错误 */
    fun <T> firstOf(urls: List<String>, block: (String) -> T): T {
        var last: Exception = java.io.IOException("No mirror")
        for (url in urls) {
            try {
                return block(url)
            } catch (e: Exception) {
                if (e is kotlinx.coroutines.CancellationException) throw e
                last = e
            }
        }
        throw last
    }

    /** 词库包、模型等按 SHA-256 存放的文件（Sync Catalog Mirror 工作流上传前已核对哈希，下载后仍要自己核对） */
    fun blobUrls(sha256: String): List<String> =
        sha256.lowercase().takeIf { SHA.matches(it) }?.let { alternates("${BASE}blob/$it") }.orEmpty()

    /** 词库与模型目录的镜像，内容与仓库 main 分支上的相同 */
    fun catalogUrls(name: String) = alternates("${BASE}catalog/$name")

    /** 清单里本机该下的 APK。文件名必须由版本号按命名规则拼出，哈希必须是 64 位十六进制；更新说明取清单里的（旧清单没有时为空） */
    fun parse(json: String, i8mm: Boolean): AppUpdater.Release? =
        runCatching {
            val root = Json.parseToJsonElement(json).jsonObject
            val tagVersion = root["version"]?.jsonPrimitive?.content?.takeIf { VERSION.matches(it) } ?: return null
            val version = tagVersion.drop(1)
            val file = root["files"]?.jsonObject?.get(if (i8mm) "mirror-android-i8mm" else "mirror-android")?.jsonObject
                ?: return null
            val name = "suzu-android-v$version-arm64${if (i8mm) "-i8mm" else ""}.apk"
            if (file["name"]?.jsonPrimitive?.content != name) return null
            val sha = file["sha256"]?.jsonPrimitive?.content?.lowercase()
                ?.takeIf { it.length == 64 && it.all { c -> c in '0'..'9' || c in 'a'..'f' } } ?: return null
            val notes = runCatching { root["notes"]?.jsonPrimitive?.content }.getOrNull().orEmpty()
            AppUpdater.Release(version, notes, "${AppUpdater.RELEASES_PAGE}/tag/Suzu-ime-v$version", RemoteFile(name, BASE + name, sha, 0L))
        }.getOrNull()

    /** 读镜像清单，再用 HEAD 取 APK 大小（进度条要用）；读不到返回 null */
    fun fetch(i8mm: Boolean): AppUpdater.Release? {
        val release = alternates(MANIFEST).firstNotNullOfOrNull(::get)?.let { parse(it, i8mm) } ?: return null
        return AppUpdater.Release(release.version, release.notes, release.page, release.apk.copy(size = headSize(release.apk.url)))
    }

    private fun open(url: String) =
        (URL(url).openConnection() as HttpURLConnection).apply {
            connectTimeout = 15_000
            readTimeout = 15_000
            useCaches = false
            setRequestProperty("User-Agent", "Suzu-Android")
        }

    private fun get(url: String): String? =
        runCatching {
            val conn = open(url)
            try {
                if (conn.responseCode != HttpURLConnection.HTTP_OK) null else conn.inputStream.bufferedReader().use { it.readText().take(262144) }
            } finally {
                conn.disconnect()
            }
        }.getOrNull()

    private fun headSize(url: String): Long =
        runCatching {
            val conn = open(url).apply { requestMethod = "HEAD" }
            try {
                if (conn.responseCode == HttpURLConnection.HTTP_OK) conn.contentLengthLong.coerceAtLeast(0L) else 0L
            } finally {
                conn.disconnect()
            }
        }.getOrDefault(0L)
}
