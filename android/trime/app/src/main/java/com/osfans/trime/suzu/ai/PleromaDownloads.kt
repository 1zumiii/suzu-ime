/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import com.osfans.trime.BuildConfig
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.ReleaseMirror
import com.osfans.trime.util.appContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import kotlin.coroutines.coroutineContext

object PleromaDownloads {
    data class State(val id: String, val percent: Int, val stopping: Boolean = false)

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val hosts = if (BuildConfig.DEBUG) {
        listOf("http://127.0.0.1:8765")
    } else {
        listOf("https://huggingface.co", "https://hf-mirror.com")
    }
    private val installer get() = PleromaInstaller(DataManager.userDataDir.resolve("pleroma"), hosts, mirror = !BuildConfig.DEBUG)
    private var job: Job? = null
    private val _state = MutableStateFlow<State?>(null)
    val state = _state.asStateFlow()
    private val _error = MutableStateFlow<String?>(null)
    val error = _error.asStateFlow()

    @Synchronized
    fun cleanup() {
        if (job?.isCompleted == false) return
        installer.cleanup()
    }

    fun hasPartial(model: PleromaCore.Model): Boolean = installer.hasPartial(model)

    @Synchronized
    fun start(model: PleromaCore.Model) {
        if (job?.isCompleted == false || !model.canDownload || model.available) return
        _error.value = null
        _state.value = State(model.id, 0)
        val download = scope.launch {
            try {
                installer.install(model) { done, total ->
                    val percent = (100 * done / total).toInt().coerceIn(0, 100)
                    _state.update { state -> state?.copy(percent = maxOf(state.percent, percent)) }
                }
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                _error.value = when (error) {
                    is PleromaTransfer.IntegrityError -> appContext.getString(R.string.suzu_file_checksum_failed)
                    is PleromaTransfer.HttpError -> appContext.getString(R.string.suzu_download_http_error, error.status)
                    else -> error.localizedMessage ?: appContext.getString(R.string.suzu_file_save_failed)
                }
            }
        }
        job = download
        download.invokeOnCompletion {
            synchronized(this) {
                if (job === download) _state.value = null
            }
        }
    }

    /**
     * 组合用到、还没下载的模型逐个下载。只负责资产和进度，是否启用由 [PleromaActivation] 决定。
     * 全部成功后在下载线程上调用 onFinish(true)；失败或被停止时调用 onFinish(false)。返回是否开始了下载。
     */
    @Synchronized
    fun startCombination(models: List<PleromaCore.Model>, onFinish: (Boolean) -> Unit): Boolean {
        val missing = models.filter { !it.available }
        if (job?.isCompleted == false || missing.isEmpty() || missing.any { !it.canDownload }) return false
        _error.value = null
        _state.value = State(COMBINATION, 0)
        val total = missing.sumOf { it.size + it.vocab_size }.coerceAtLeast(1)
        var finished = false
        val download = scope.launch {
            try {
                var base = 0L
                for (model in missing) {
                    installer.install(model) { done, _ ->
                        val percent = (100 * (base + done) / total).toInt().coerceIn(0, 100)
                        _state.update { state -> state?.copy(percent = maxOf(state.percent, percent)) }
                    }
                    base += model.size + model.vocab_size
                }
                finished = true
                onFinish(true)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                _error.value = when (error) {
                    is PleromaTransfer.IntegrityError -> appContext.getString(R.string.suzu_file_checksum_failed)
                    is PleromaTransfer.HttpError -> appContext.getString(R.string.suzu_download_http_error, error.status)
                    else -> error.localizedMessage ?: appContext.getString(R.string.suzu_file_save_failed)
                }
            }
        }
        job = download
        download.invokeOnCompletion {
            synchronized(this) {
                if (job === download) _state.value = null
            }
            if (!finished) onFinish(false)
        }
        return true
    }

    /** 组合下载在 [State.id] 里用的标记 */
    const val COMBINATION = "@combination"

    @Synchronized
    fun stop() {
        _state.update { it?.copy(stopping = true) }
        job?.cancel()
    }
}

internal class PleromaInstaller(
    private val directory: File,
    private val hosts: List<String>,
    private val transfer: PleromaTransfer = PleromaTransfer(),
    /** 各源都不通时，最后按哈希从 Suzu 的 Cloudflare 镜像下载；装之前照样核对哈希 */
    private val mirror: Boolean = false,
) {
    private val stagingRoot get() = directory.resolve(".downloads")

    fun cleanup() {
        val cutoff = System.currentTimeMillis() - 3 * 24 * 60 * 60 * 1000L
        stagingRoot.listFiles()?.filter { it.lastModified() < cutoff }?.forEach { it.deleteRecursively() }
    }

    fun hasPartial(model: PleromaCore.Model): Boolean =
        staging(model).listFiles()?.any { it.length() > 0 } == true

    suspend fun install(model: PleromaCore.Model, report: (Long, Long) -> Unit) {
        require(model.canDownload)
        val stage = staging(model)
        check(stage.isDirectory || stage.mkdirs())
        stage.setLastModified(System.currentTimeMillis())
        val weights = stage.resolve("weights")
        val vocab = stage.resolve("vocabulary")
        val installedVocab = directory.resolve(model.vocab)
        // 已在的共享词表校验通过才复用；损坏时（核心此时显示为需下载）重新下载一份，装好后原子替换
        val shared = model.refiner || installedVocab.exists() && intact(installedVocab, model.vocab_size, model.vocab_sha256)
        val total = model.size + model.vocab_size
        try {
            download(model, model.file, model.sha256, weights, model.size) { report(it, total) }
            if (!shared) {
                download(model, model.vocab_remote, model.vocab_sha256, vocab, model.vocab_size) { report(model.size + it, total) }
            }
            verify(weights, model.size, model.sha256)
            if (!shared) verify(vocab, model.vocab_size, model.vocab_sha256)
            coroutineContext.ensureActive()
            synchronized(PleromaCore) {
                if (!shared) {
                    // 校验过的新词表：没有就放进去，已有（损坏，或另一个下载刚装好的同一份）就整体替换，读者不会看到半个文件
                    if (!vocab.renameTo(installedVocab)) throw IOException("Cannot install vocabulary")
                } else if (!model.refiner && (!installedVocab.exists() || installedVocab.length() != model.vocab_size)) {
                    throw PleromaTransfer.IntegrityError()
                }
                // 同名旧文件（例如大小不符的残留）同样整体替换；改名失败时旧文件原样保留
                if (!weights.renameTo(directory.resolve(model.file))) throw IOException("Cannot install model")
            }
            stage.deleteRecursively()
        } catch (error: PleromaTransfer.IntegrityError) {
            stage.deleteRecursively()
            throw error
        } finally {
            stage.setLastModified(System.currentTimeMillis())
        }
    }

    private suspend fun download(model: PleromaCore.Model, remote: String, sha256: String, target: File, size: Long, progress: (Long) -> Unit) {
        var lastError: IOException? = null
        val urls = hosts.map { "$it/${model.repo}/resolve/${model.revision}/$remote" } +
            (if (mirror) ReleaseMirror.blobUrls(sha256) else emptyList())
        for (url in urls) {
            try {
                transfer.fetch(url, target, size, progress)
                return
            } catch (error: IOException) {
                if (error is PleromaTransfer.IntegrityError) throw error
                lastError = error
            }
        }
        throw checkNotNull(lastError)
    }

    private fun staging(model: PleromaCore.Model): File {
        val identity = "${model.repo}/${model.revision}/${model.file}"
        val hash = MessageDigest.getInstance("SHA-256").digest(identity.toByteArray()).hex()
        return stagingRoot.resolve("${model.id}-$hash")
    }

    private suspend fun intact(file: File, size: Long, expected: String): Boolean =
        try {
            verify(file, size, expected)
            true
        } catch (error: PleromaTransfer.IntegrityError) {
            false
        }

    private suspend fun verify(file: File, size: Long, expected: String) {
        if (!file.isFile || file.length() != size) throw PleromaTransfer.IntegrityError()
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { stream ->
            val buffer = ByteArray(64 * 1024)
            while (true) {
                coroutineContext.ensureActive()
                val bytes = stream.read(buffer)
                if (bytes < 0) break
                digest.update(buffer, 0, bytes)
            }
        }
        if (digest.digest().hex() != expected) throw PleromaTransfer.IntegrityError()
    }

    private fun ByteArray.hex() = joinToString("") { "%02x".format(it) }
}
