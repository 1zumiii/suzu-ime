/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.voice

import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.RemoteFile
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.suzu.SuzuModels
import com.osfans.trime.util.appContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import timber.log.Timber
import java.io.File
import java.util.zip.GZIPInputStream

/**
 * 语音输入要用的模型：TinyASR 的中文识别模型、Silero 语音检测，以及纠错用的 PG200。
 * 放在应用的内部存储，第一次用语音时下载。手机里已有 PG200 就直接用那一份，不复制也不下载。
 */
object VoiceModels {
    sealed interface State {
        data object Missing : State

        data class Downloading(val percent: Int) : State

        data object Ready : State

        data class Failed(val message: String) : State
    }

    private const val HOST = "https://huggingface.co"
    private const val BACKUP_HOST = "https://hf-mirror.com"
    private const val SPEECH = "$HOST/TelegramMessenger/TinyASR/resolve/e536ec4abc61625b162a37275b9bdb6b23c1cc5d/models"

    /** 一个文件：下载什么，装好后叫什么、多大 */
    private class Part(val name: String, val size: Long, val remote: RemoteFile, val packed: Boolean)

    private val speech = listOf(
        Part(
            "zh.tzf", 49_852_403,
            RemoteFile("zh.tzf.gz", "$SPEECH/zh.tzf.gz", "533cd1ccf30fc6f4e0308dfa81f80f0323bacc51a927c1850a24e7a8e176bb59", 37_248_428),
            packed = true,
        ),
        Part(
            "silero_vad.onnx", 2_204_103,
            RemoteFile("silero_vad.onnx.gz", "$SPEECH/silero_vad.onnx.gz", "4f4fd094f7d05a852d037c5c190c91fd2c0b87047f4f788da63ad7322e7fbc13", 1_936_861),
            packed = true,
        ),
    )
    private val language = SuzuModels.BUILTIN.first { it.id == "PG200" }.files.map { Part(it.name, it.size, it, packed = false) }
    private val dir get() = File(appContext.noBackupFilesDir, "suzu_voice").also { it.mkdirs() }
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private var job: Job? = null
    private val _state = MutableStateFlow<State>(State.Missing)
    val state = _state.asStateFlow()

    private val Part.installed get() = File(dir, name).length() == size

    /** 纠错用的 PG200。核心把权重重排后存在 [cache]，再次加载时直接映射 */
    class LanguageModel(val model: File, val vocab: File, val cache: File)

    /**
     * 先用推理服务复制到内部存储的那份，重排好的权重也一起共用；再用模型库里的原件；都没有才用语音自己下载的。
     * 用户可能随时换掉或删掉它们，所以每次启动语音服务前重新找
     */
    fun languageModel(): LanguageModel? {
        val (weights, vocab) = language
        val service = File(appContext.noBackupFilesDir, "suzu_ai")
        val user = DataManager.userDataDir
        fun pair(dir: File, model: String, words: String, cache: File) =
            LanguageModel(File(dir, model), File(dir, words), File(cache, ".r8-v2"))
                .takeIf { it.model.length() == weights.size && it.vocab.length() == vocab.size }
        fun library(dir: File, cache: File) = pair(dir, "suzu-uer6-pg200.q8_0.gguf", "suzu-uer.vocab.txt", cache)
        fun single(dir: File, cache: File) = pair(dir, weights.name, vocab.name, cache)
        return library(service.resolve("pleroma"), service.resolve("pleroma"))
            ?: single(service, service)
            ?: library(user.resolve("pleroma"), dir)
            ?: single(user, dir)
            ?: single(SuzuAssets.modelStoreRoot.resolve("PG200"), dir)
            ?: single(dir, dir)
    }

    /** 已经有别处的 PG200 时，语音自己的那份（连同重排的权重）不留 */
    private fun dropOwnCopy() {
        val found = languageModel() ?: return
        if (found.model.parentFile == dir) return
        language.forEach { File(dir, it.name).delete() }
        if (found.cache.parentFile != dir) File(dir, ".r8-v2").deleteRecursively()
    }

    /** 重新看一遍文件在不在，正在下载时不变 */
    @Synchronized
    fun refresh() {
        if (job?.isCompleted == false) return
        dropOwnCopy()
        _state.value = if (missing().isEmpty()) State.Ready else State.Missing
    }

    /** 还要下载多少（MB） */
    fun downloadMb(): Long = missing().sumOf { it.remote.size }.let { (it + 500_000) / 1_000_000 }

    private fun missing() = speech.filterNot { it.installed } + if (languageModel() == null) language else emptyList()

    @Synchronized
    fun download() {
        if (job?.isCompleted == false) return
        _state.value = State.Downloading(0)
        job = scope.launch {
            _state.value = try {
                install()
                State.Ready
            } catch (e: CancellationException) {
                _state.value = State.Missing
                throw e
            } catch (e: Exception) {
                Timber.w(e, "voice models")
                State.Failed(e.localizedMessage ?: e.javaClass.simpleName)
            }
        }
    }

    @Synchronized
    fun cancelDownload() {
        job?.cancel()
    }

    /** 语音占用的空间（MB），不含和打字共用的 PG200 */
    fun usedMb(): Long = dir.walkTopDown().filter { it.isFile }.sumOf { it.length() }.let { (it + 500_000) / 1_000_000 }

    /** 删掉语音自己的文件，打字用的模型不在这里 */
    @Synchronized
    fun delete() {
        if (job?.isCompleted == false) return
        VoiceInput.unload()
        dir.deleteRecursively()
        refresh()
    }

    private suspend fun install() {
        val todo = missing()
        val total = todo.sumOf { it.remote.size }.coerceAtLeast(1)
        var finished = 0L
        for (part in todo) {
            val file = File(dir, part.remote.name)
            fetch(part.remote, file) { done ->
                _state.value = State.Downloading(((finished + done) * 100 / total).toInt().coerceIn(0, 100))
            }
            if (part.packed) {
                unpack(file, File(dir, part.name))
                file.delete()
            }
            check(part.installed) { "${part.name}：文件不完整" }
            finished += part.remote.size
        }
    }

    /** Hugging Face 连不上时换它的镜像，已下的部分接着续传。两边都核对 SHA-256 */
    private suspend fun fetch(remote: RemoteFile, target: File, progress: (Long) -> Unit) {
        try {
            SuzuAssets.download(remote, target, progress = progress)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Timber.i("voice models: %s, trying the mirror", e.message)
            SuzuAssets.download(remote.copy(url = remote.url.replace(HOST, BACKUP_HOST)), target, progress = progress)
        }
    }

    private fun unpack(file: File, target: File) {
        val tmp = File(target.path + ".tmp")
        GZIPInputStream(file.inputStream().buffered()).use { input -> tmp.outputStream().use { input.copyTo(it, 1 shl 20) } }
        check(tmp.renameTo(target)) { "${target.name}：保存失败" }
    }

    fun path(name: String): String = File(dir, name).path

    val asr get() = path(speech[0].name)
    val vad get() = path(speech[1].name)
    val dictionaries
        get() = listOf("8105", "base", "ext")
            .map { DataManager.userDataDir.resolve("cn_dicts_frost/$it.dict.yaml").path }.toTypedArray()
}
