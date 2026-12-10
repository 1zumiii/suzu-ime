/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.isActive
import kotlinx.coroutines.suspendCancellableCoroutine
import java.io.EOFException
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.atomic.AtomicLong
import kotlin.coroutines.EmptyCoroutineContext
import kotlin.coroutines.coroutineContext

internal class PleromaTransfer(private val readTimeoutMillis: Int = 30_000) {
    class HttpError(val status: Int) : IOException("HTTP $status")
    class IntegrityError : IOException()
    private class RangeUnsupported : IOException()

    private data class Part(val file: File, val start: Long, val end: Long) {
        val size get() = end - start + 1
        fun written() = file.length().takeIf { it <= size } ?: 0
    }

    suspend fun fetch(url: String, target: File, size: Long, progress: (Long) -> Unit) {
        if (target.isFile && target.length() == size) {
            progress(size)
            return
        }
        val count = (size / MIN_SEGMENT_BYTES).coerceIn(1, 8).toInt()
        val perSegment = (size + count - 1) / count
        val parts = List(count) { index ->
            val start = index * perSegment
            Part(File(target.parentFile, "${target.name}.range-$index"), start, minOf(size, start + perSegment) - 1)
        }
        val single = Part(File(target.parentFile, "${target.name}.single"), 0, size - 1)
        if (single.file.exists()) {
            fetchSingle(url, target, size, single, progress)
            return
        }
        val reported = AtomicLong(parts.sumOf(Part::written))
        progress(reported.get())
        try {
            coroutineScope {
                parts.map { part ->
                    async { fetchPart(url, part, size, progress = { progress(reported.addAndGet(it)) }) }
                }.awaitAll()
            }
            val joining = File(target.parentFile, "${target.name}.joining")
            FileOutputStream(joining).use { out ->
                val buffer = ByteArray(BUFFER_SIZE)
                for (part in parts) {
                    part.file.inputStream().use { input ->
                        while (true) {
                            coroutineContext.ensureActive()
                            val bytes = input.read(buffer)
                            if (bytes < 0) break
                            out.write(buffer, 0, bytes)
                        }
                    }
                }
            }
            if (joining.length() != size) throw IntegrityError()
            if (!joining.renameTo(target)) throw IOException("Cannot install staged file")
            parts.forEach { it.file.delete() }
        } catch (_: RangeUnsupported) {
            parts.forEach { it.file.delete() }
            fetchSingle(url, target, size, single, progress)
        }
    }

    private suspend fun fetchSingle(url: String, target: File, size: Long, single: Part, progress: (Long) -> Unit) {
        var done = single.written()
        progress(done)
        fetchPart(url, single, size, mayRestart = true) {
            done += it
            progress(done)
        }
        if (!single.file.renameTo(target)) throw IOException("Cannot install staged file")
    }

    private suspend fun fetchPart(
        url: String,
        part: Part,
        size: Long,
        mayRestart: Boolean = false,
        progress: (Long) -> Unit,
    ) {
        repeat(4) { attempt ->
            coroutineContext.ensureActive()
            val written = part.written()
            if (written == part.size) return
            try {
                request(url, part, size, written, mayRestart, progress)
                return
            } catch (error: IOException) {
                if (error is RangeUnsupported || error is HttpError && error.status in 400..499 || attempt == 3) throw error
                delay((attempt + 1) * 1000L)
            }
        }
    }

    private suspend fun request(url: String, part: Part, size: Long, written: Long, mayRestart: Boolean, progress: (Long) -> Unit) {
        val conn = URL(url).openConnection() as HttpURLConnection
        try {
            conn.connectTimeout = 15_000
            conn.readTimeout = readTimeoutMillis
            conn.setRequestProperty("Accept-Encoding", "identity")
            conn.setRequestProperty("Range", "bytes=${part.start + written}-${part.end}")
            val offset = when (val status = readNetwork { conn.responseCode }) {
                206 -> {
                    val expected = "bytes ${part.start + written}-${part.end}/$size"
                    if (conn.getHeaderField("Content-Range") != expected) throw RangeUnsupported()
                    written
                }
                200 -> {
                    if (!mayRestart && (part.size != size || written != 0L)) throw RangeUnsupported()
                    progress(-written)
                    0L
                }
                else -> throw HttpError(status)
            }
            val input = readNetwork { conn.inputStream }
            FileOutputStream(part.file, offset > 0).use { out ->
                val buffer = ByteArray(BUFFER_SIZE)
                var done = offset
                while (done < part.size) {
                    val limit = minOf(buffer.size.toLong(), part.size - done).toInt()
                    val bytes = readNetwork { input.read(buffer, 0, limit) }
                    if (bytes < 0) throw EOFException("Download interrupted")
                    coroutineContext.ensureActive()
                    out.write(buffer, 0, bytes)
                    done += bytes
                    progress(bytes.toLong())
                }
            }
        } finally {
            if (coroutineContext.isActive) {
                conn.disconnect()
            } else {
                // disconnect 本身可能等待未返回的 socket 读取。停止时先关闭暂存文件，连接在后台清理。
                Dispatchers.IO.dispatch(EmptyCoroutineContext) { conn.disconnect() }
            }
        }
    }

    private suspend fun <T> readNetwork(read: () -> T): T = suspendCancellableCoroutine { continuation ->
        networkReads.dispatch(continuation.context) {
            if (continuation.isActive) continuation.resumeWith(runCatching(read))
        }
    }

    private companion object {
        const val BUFFER_SIZE = 64 * 1024
        const val MIN_SEGMENT_BYTES = 4L * 1024 * 1024
        val networkReads = Dispatchers.IO.limitedParallelism(16)
    }
}
