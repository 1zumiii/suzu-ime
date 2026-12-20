/*
 * SPDX-FileCopyrightText: 2026 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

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

    /** 词库包、模型等按 SHA-256 存放的文件（Sync Catalog Mirror 工作流上传前已核对哈希，下载后仍要自己核对） */
    fun blobUrls(sha256: String): List<String> =
        sha256.lowercase().takeIf { SHA.matches(it) }?.let { listOf("${BASE}blob/$it") }.orEmpty()

    /** 词库与模型目录的镜像，内容与仓库 main 分支上的相同 */
    fun catalogUrl(name: String) = "${BASE}catalog/$name"

    /** 清单里本机该下的 APK。文件名必须由版本号按命名规则拼出，哈希必须是 64 位十六进制；清单里没有更新说明 */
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
            AppUpdater.Release(version, "", "${AppUpdater.RELEASES_PAGE}/tag/Suzu-ime-v$version", RemoteFile(name, BASE + name, sha, 0L))
        }.getOrNull()

    /** 读镜像清单，再用 HEAD 取 APK 大小（进度条要用）；读不到返回 null */
    fun fetch(i8mm: Boolean): AppUpdater.Release? {
        val release = get(MANIFEST)?.let { parse(it, i8mm) } ?: return null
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
                if (conn.responseCode != HttpURLConnection.HTTP_OK) null else conn.inputStream.bufferedReader().use { it.readText().take(65536) }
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
