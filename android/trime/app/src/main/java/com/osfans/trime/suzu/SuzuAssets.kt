/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu

import com.osfans.trime.suzu.dict.DictCatalog
import com.osfans.trime.suzu.ai.AiBackends
import com.osfans.trime.suzu.ai.PleromaCore
import androidx.annotation.StringRes
import android.content.Context
import android.content.Intent
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.R
import com.osfans.trime.receiver.RimeIntentReceiver
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.util.appContext
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONObject
import timber.log.Timber
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import kotlin.coroutines.coroutineContext

/** 下载到用户目录的文件：先写 .part，可断点续传，校验 sha256 后才改成正式文件名 */
/**
 * 不打进 APK 的可选资源。文件在就算启用，删除文件就等于关闭对应的功能。
 * 万象语法模型不再提供下载，只管理已经装了的。
 */
enum class SuzuAsset(@StringRes private val titleRes: Int, val fileNames: List<String>) {
    Model(R.string.suzu_model_name, SuzuModels.BUILTIN.first().files.map { it.name }),
    Grammar(R.string.suzu_grammar_short, listOf(GRAMMAR_FILE)),
    ;

    val title: String get() = appContext.getString(titleRes)
}

private const val GRAMMAR_FILE = "wanxiang-lts-zh-hans.gram"
private const val GRAMMAR_INFO = "wanxiang.grammar.json"
// 关闭语法模型时写入用户目录的补丁（方案末尾以 suzu_grammar:/patch? 引用），打开时删除。
// grammar/language 为空时 octagram 不加载模型、查询直接跳过，这是插件支持的用法，模型文件不动
private const val GRAMMAR_PATCH = "suzu_grammar.yaml"
private const val GRAMMAR_OFF_PATCH = """patch:
  grammar/language: ""
  translator/contextual_suggestions: false
  model_badge_filter/badge: ""
"""
private const val GRAMMAR_PART_DIGEST = "$GRAMMAR_FILE.part.sha256"
private const val KEEPS_GRAMMAR = "suzu_keeps_grammar"
private val SHA256_HEX = Regex("[0-9a-f]{64}")
private const val MODEL_PATCH = "suzu_model.yaml"
private const val MODEL_DOWNLOADS = ".suzu-model-downloads"
private const val MODEL_STORE = ".suzu-models"

object SuzuAssets {
    sealed interface State {
        data object Idle : State

        data class Downloading(val doneBytes: Long, val totalBytes: Long, val model: SuzuModel? = null) : State {
            private val unit = if (model == null) 1_048_576L else 1_000_000L
            val doneMb: Long get() = doneBytes / unit
            val totalMb: Long get() = (totalBytes + unit / 2) / unit
            val percent: Int get() = if (totalBytes > 0) (doneBytes * 100 / totalBytes).toInt().coerceIn(0, 100) else 0
        }

        data class Failed(val message: String) : State
    }

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val jobs = HashMap<SuzuAsset, Job>()
    private val _states = MutableStateFlow(SuzuAsset.entries.associateWith<SuzuAsset, State> { State.Idle })
    val states: StateFlow<Map<SuzuAsset, State>> = _states.asStateFlow()
    private val _revision = MutableStateFlow(0)
    val revision: StateFlow<Int> = _revision.asStateFlow()

    private val userDir get() = DataManager.userDataDir

    internal val modelStoreRoot get() = userDir.resolve(MODEL_STORE)

    private fun modelStoreDir(id: String) = modelStoreRoot.resolve(id)

    private fun modelInUse(dir: File) = SuzuAsset.Model.fileNames.any { PleromaCore.references(dir.resolve(it)) }

    fun isModelCached(model: SuzuModel): Boolean {
        if (isInstalled(SuzuAsset.Model) && installedModelTitle() == model.title) return false
        val dir = modelStoreDir(model.id)
        return model.files.all { f ->
            val target = dir.resolve(f.name)
            target.isFile && target.length() == f.size
        }
    }

    class CachedModel(val id: String, val title: String, val bytes: Long, internal val dir: File)

    fun cachedModels(): List<CachedModel> {
        val activeId = SuzuModels.byTitle(installedModelTitle())?.id
        val root = userDir.resolve(MODEL_STORE)
        return root.listFiles()?.filter { it.isDirectory && it.name != activeId }?.mapNotNull { dir ->
            val files = SuzuAsset.Model.fileNames.map { dir.resolve(it) }
            if (!files.all { it.isFile && it.length() > 0 }) return@mapNotNull null
            val bytes = files.sumOf { it.length() }
            val title = SuzuModels.byId(dir.name)?.title
                ?: runCatching { dir.resolve("suzu.name").readLines().firstOrNull()?.trim() }.getOrNull()?.ifBlank { null }
                ?: dir.name
            CachedModel(dir.name, title, bytes, dir)
        }?.sortedBy { it.title } ?: emptyList()
    }

    fun deleteCachedModel(id: String): Boolean = synchronized(PleromaCore) {
        val dir = modelStoreDir(id)
        if (modelInUse(dir)) return@synchronized false
        dir.deleteRecursively().also { _revision.update { n -> n + 1 } }
    }

    fun isInstalled(asset: SuzuAsset) = asset.fileNames.all { userDir.resolve(it).isFile }

    fun isGrammarEnabled() = !userDir.resolve(GRAMMAR_PATCH).exists()

    /** 开关语法模型：写入或删除补丁，返回是否成功。重新部署由调用方经 [SettingsDeploy] 发起 */
    fun setGrammarEnabled(on: Boolean): Boolean {
        val patch = userDir.resolve(GRAMMAR_PATCH)
        return runCatching { if (on) !patch.exists() || patch.delete() else { patch.writeText(GRAMMAR_OFF_PATCH); true } }
            .getOrDefault(false)
    }

    fun grammarSizeMb(): Long = (userDir.resolve(GRAMMAR_FILE).length() + 500_000) / 1_000_000

    /** 用户在提示里选了保留：不再提示，显示开关 */
    var keepsGrammar: Boolean
        get() = PreferenceManager.getDefaultSharedPreferences(appContext).getBoolean(KEEPS_GRAMMAR, false)
        set(value) = PreferenceManager.getDefaultSharedPreferences(appContext).edit { putBoolean(KEEPS_GRAMMAR, value) }

    fun installedGrammarDescription(context: Context): String {
        val target = userDir.resolve(GRAMMAR_FILE)
        val info = runCatching { JSONObject(userDir.resolve(GRAMMAR_INFO).readText()) }.getOrNull()
        if (info == null || info.optLong("size") != target.length() || info.optLong("modified") != target.lastModified()) {
            return GRAMMAR_FILE
        }
        val name = info.optString("name").ifBlank { context.getString(R.string.suzu_grammar_lts_name) }
        val date = info.optString("date")
        val fingerprint = info.optString("sha256").takeIf(SHA256_HEX::matches)?.let { "SHA-256 ${it.take(8)}" }.orEmpty()
        return listOf(name, date, fingerprint).filter { it.isNotEmpty() }.joinToString(" · ")
    }

    fun state(asset: SuzuAsset): State = _states.value.getValue(asset)

    private fun set(asset: SuzuAsset, state: State) {
        // 两项同时下载时各自的协程都会写，原子更新，免得一方用旧快照把另一方的结果覆盖回“下载中”
        _states.update { it + (asset to state) }
    }

    /** 在后台下载或切换已缓存模型，离开页面也继续。重复调用不会重复启动 */
    @Synchronized
    fun start(model: SuzuModel = SuzuModels.default) {
        val asset = SuzuAsset.Model
        if (jobs[asset]?.isCompleted == false) return
        // 模型已装时只有换成另一个模型才切换或下载
        if (isInstalled(asset) && installedModelTitle() == model.title) return
        val estimatedTotal = model.files.sumOf { it.size }
        val cached = isModelCached(model)
        if (!cached) {
            set(asset, State.Downloading(0, estimatedTotal, model))
        }
        jobs[asset] = scope.launch {
            runCatching {
                if (cached) activateOrDownloadModel(model, estimatedTotal) else downloadModel(model, estimatedTotal)
                requestDeploy()
            }.onSuccess {
                set(asset, State.Idle)
                _revision.update { it + 1 }
            }.onFailure {
                Timber.w(it, "Download of %s failed", asset)
                set(asset, if (it is kotlinx.coroutines.CancellationException) State.Idle else State.Failed(it.message ?: it.toString()))
                _revision.update { it + 1 }
            }
        }
    }

    private suspend fun activateOrDownloadModel(model: SuzuModel, total: Long) {
        val dir = modelStoreDir(model.id)
        val intact = model.files.all { f ->
            val target = dir.resolve(f.name)
            target.isFile && target.length() == f.size && sha256(target) == f.sha256
        }
        if (intact) {
            coroutineContext.ensureActive()
            installModel(model, dir)
        } else {
            synchronized(PleromaCore) {
                check(!modelInUse(dir)) { appContext.getString(R.string.suzu_pleroma_model_in_use) }
                dir.deleteRecursively()
            }
            set(SuzuAsset.Model, State.Downloading(0, total, model))
            downloadModel(model, total)
        }
    }

    private suspend fun downloadModel(model: SuzuModel, total: Long) {
        val dir = userDir.resolve(MODEL_DOWNLOADS).resolve(model.id)
        dir.mkdirs()
        var finished = 0L
        for (file in model.files) {
            coroutineContext.ensureActive()
            val target = dir.resolve(file.name)
            if (!target.isFile || sha256(target) != file.sha256) {
                download(file, target) { done ->
                    set(SuzuAsset.Model, State.Downloading(finished + done, total, model))
                }
            }
            finished += file.size
        }
        coroutineContext.ensureActive()
        installModel(model, dir)
    }

    private fun moveFile(src: File, dst: File): Boolean {
        dst.parentFile?.mkdirs()
        if (dst.exists()) dst.delete()
        if (src.renameTo(dst)) return true
        return runCatching {
            src.copyTo(dst, overwrite = true)
            src.delete()
            true
        }.getOrDefault(false)
    }

    /** 切换模型前把当前在用的已知模型归档到 .suzu-models/<id>/，避免下次切回重新下载 */
    private fun archiveCurrentModel(excludeId: String) {
        if (!isInstalled(SuzuAsset.Model)) return
        val current = SuzuModels.byTitle(installedModelTitle()) ?: return
        if (current.id == excludeId) return
        val dst = modelStoreDir(current.id)
        dst.mkdirs()
        for (name in SuzuAsset.Model.fileNames) {
            val src = userDir.resolve(name)
            val target = dst.resolve(name)
            if (src.isFile && (!target.isFile || target.length() != src.length())) {
                if (!moveFile(src, target)) {
                    dst.deleteRecursively()
                    return
                }
            }
        }
        runCatching { dst.resolve("suzu.name").writeText("${current.title}\n") }
    }

    private fun installModel(model: SuzuModel, staging: File) = synchronized(PleromaCore) {
        check(!modelInUse(userDir) && !modelInUse(staging)) {
            appContext.getString(R.string.suzu_pleroma_model_in_use)
        }
        val prevModel = SuzuModels.byTitle(installedModelTitle())?.takeIf { it.id != model.id }
        val prevArchive = prevModel?.let { modelStoreDir(it.id) }
        archiveCurrentModel(excludeId = model.id)
        staging.resolve("suzu.name").writeText("${model.title}\n")
        staging.resolve(MODEL_PATCH).writeText("patch:\n  llm_rerank/unified/top_gate: ${model.topGate}\n")
        val names = model.files.map { it.name } + listOf("suzu.name", MODEL_PATCH)
        val installed = mutableListOf<String>()
        val backups = staging.resolve("backup")
        backups.mkdirs()
        try {
            for (name in names) {
                val target = userDir.resolve(name)
                if (target.exists()) target.copyTo(backups.resolve(name), overwrite = true)
                check(moveFile(staging.resolve(name), target)) { appContext.getString(R.string.suzu_file_save_failed) }
                installed.add(name)
            }
        } catch (e: Exception) {
            for (name in installed.asReversed()) {
                val backup = backups.resolve(name)
                val target = userDir.resolve(name)
                if (backup.exists()) moveFile(backup, target) else target.delete()
            }
            if (prevArchive != null && prevArchive.isDirectory) {
                for (name in SuzuAsset.Model.fileNames) {
                    val archived = prevArchive.resolve(name)
                    if (archived.isFile && !userDir.resolve(name).isFile) moveFile(archived, userDir.resolve(name))
                }
            }
            throw e
        }
        staging.deleteRecursively()
        // 换好模型后，清理未下完的临时下载目录，但保留 .suzu-models 中已完整缓存的其他模型
        userDir.resolve(MODEL_DOWNLOADS).listFiles()?.forEach { it.deleteRecursively() }
        // AI 服务正在跑时重启它，换上新模型
        AiBackends.reloadIfRunning(appContext)
    }

    /** 当前装的模型名（suzu.name 第一行），没有模型时为 null */
    fun installedModelTitle(): String? =
        if (!isInstalled(SuzuAsset.Model)) {
            null
        } else {
            runCatching { userDir.resolve("suzu.name").readLines().firstOrNull()?.trim() }.getOrNull()?.ifBlank { null }
        }

    @Synchronized
    fun cancel(asset: SuzuAsset) {
        jobs[asset]?.cancel()
        set(asset, State.Idle)
    }

    /** 没下完的文件（中途取消或失败后留下，下次下载同一项时续传）。正在下载的不算 */
    class Leftover(val title: String, val bytes: Long, internal val files: List<File>)

    fun leftovers(): List<Leftover> {
        val out = mutableListOf<Leftover>()
        val downloadingModel = (state(SuzuAsset.Model) as? State.Downloading)?.model?.id
        userDir.resolve(MODEL_DOWNLOADS).listFiles()?.filter { it.isDirectory && it.name != downloadingModel }?.forEach { dir ->
            val bytes = dir.walk().filter { it.isFile }.sumOf { it.length() }
            if (bytes > 0) out += Leftover(SuzuModels.byId(dir.name)?.title ?: dir.name, bytes, listOf(dir))
        }
        // 旧版没下完的语法模型
        val parts = listOf(userDir.resolve("$GRAMMAR_FILE.part"), userDir.resolve("$GRAMMAR_FILE.import"), userDir.resolve(GRAMMAR_PART_DIGEST))
            .filter { it.isFile }
        val bytes = parts.sumOf { it.length() }
        if (bytes > 0) out += Leftover(appContext.getString(R.string.suzu_grammar_title), bytes, parts)
        return out
    }

    fun deleteLeftover(l: Leftover) = l.files.forEach { it.deleteRecursively() }

    /** 删除资源和没下完的部分，对应的功能随之关闭 */
    fun delete(asset: SuzuAsset): Boolean {
        val running = synchronized(PleromaCore) {
            if (asset == SuzuAsset.Model && modelInUse(userDir)) return false
            jobs[asset]?.takeIf { !it.isCompleted }.also {
                cancel(asset)
                deleteFiles(asset)
            }
        }
        // 取消只是请求，下载协程可能在收到取消前把文件存好。等它真正结束后再删一次（期间没有重新开始下载才删）
        if (running != null) {
            scope.launch {
                running.join()
                synchronized(PleromaCore) {
                    if (jobs[asset]?.isCompleted != false && (asset != SuzuAsset.Model || !modelInUse(userDir))) deleteFiles(asset)
                }
            }
        }
        requestDeploy()
        return true
    }

    private fun deleteFiles(asset: SuzuAsset) {
        for (name in asset.fileNames) {
            userDir.resolve(name).delete()
            userDir.resolve(name + ".part").delete()
        }
        if (asset == SuzuAsset.Model) {
            userDir.resolve("suzu.name").delete()
            userDir.resolve(MODEL_PATCH).delete()
            userDir.resolve(MODEL_DOWNLOADS).deleteRecursively()
            // AI 服务目录里也有一份模型副本：停掉 AI 服务并删掉它，不然手机里还留着约 50～100 MB
            AiBackends.stopAndRemoveCopies(appContext)
        } else {
            userDir.resolve(GRAMMAR_INFO).delete()
            userDir.resolve(GRAMMAR_PART_DIGEST).delete()
            userDir.resolve("$GRAMMAR_FILE.import").delete()
            userDir.resolve(GRAMMAR_PATCH).delete()
        }
        _revision.update { it + 1 }
    }

    /** 输入法服务没在运行时广播会被忽略，下次启动时 Rime 也会读到新文件 */
    private fun requestDeploy() {
        appContext.sendBroadcast(Intent(RimeIntentReceiver.ACTION_DEPLOY).setPackage(appContext.packageName))
    }

    /**
     * 下载到 [target]。sha256 对不上时删掉临时文件，下次从头下载。
     * GitHub、Hugging Face 都连不上时按哈希改从 Suzu 的 Cloudflare 镜像下载；已下的部分是同一个文件，接着续传。
     */
    suspend fun download(file: RemoteFile, target: File, dictionary: Boolean = false, progress: (Long) -> Unit) {
        try {
            downloadFrom(file.url, file, target, dictionary, progress)
        } catch (e: Exception) {
            if (e is CancellationException) throw e
            for (url in (ReleaseMirror.alternates(file.url).drop(1) + ReleaseMirror.blobUrls(file.sha256)).filter { it != file.url }) {
                try {
                    return downloadFrom(url, file, target, dictionary, progress)
                } catch (m: Exception) {
                    if (m is CancellationException) throw m
                    Timber.i("Mirror download failed: %s", m.message)
                }
            }
            throw e
        }
    }

    private suspend fun downloadFrom(url: String, file: RemoteFile, target: File, dictionary: Boolean, progress: (Long) -> Unit) {
        val part = File(target.parentFile, target.name + ".part")
        var have = if (part.isFile) part.length() else 0L
        // 名录里的地址每次跳转都要检查；镜像地址是自己的域名，文件最后照样核对大小与哈希
        val conn = if (dictionary && url == file.url) DictCatalog.openDownload(url, have) else (URL(url).openConnection() as HttpURLConnection).apply {
            connectTimeout = 15_000
            readTimeout = 30_000
            instanceFollowRedirects = true
            if (have > 0) setRequestProperty("Range", "bytes=$have-")
        }
        try {
            val code = conn.responseCode
            // 服务器不支持续传，或临时文件已经完整（416）时从头开始
            if (code == 416 || code == 200) have = 0
            check(code == 200 || code == 206 || code == 416) { appContext.getString(R.string.suzu_download_http_error, code) }
            if (code != 416) {
                conn.inputStream.use { input ->
                    java.io.FileOutputStream(part, have > 0).use { out ->
                        val buf = ByteArray(64 * 1024)
                        var done = have
                        var reported = 0L
                        while (true) {
                            coroutineContext.ensureActive()
                            val n = input.read(buf)
                            if (n < 0) break
                            if (dictionary && done + n > file.size) {
                                // 坏的临时文件要删掉，不然下次续传还是同一份坏数据
                                part.delete()
                                error(appContext.getString(R.string.suzu_dict_size_mismatch))
                            }
                            out.write(buf, 0, n)
                            done += n
                            if (done - reported >= 131072) {
                                progress(done)
                                reported = done
                            }
                        }
                    }
                }
            }
        } finally {
            conn.disconnect()
        }
        if ((dictionary && part.length() != file.size) || sha256(part) != file.sha256) {
            part.delete()
            error(appContext.getString(R.string.suzu_file_checksum_failed))
        }
        check(part.renameTo(target)) { appContext.getString(R.string.suzu_file_save_failed) }
    }

    private fun sha256(file: File): String {
        val md = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buf = ByteArray(64 * 1024)
            while (true) {
                val n = input.read(buf)
                if (n < 0) break
                md.update(buf, 0, n)
            }
        }
        return md.digest().joinToString("") { "%02x".format(it) }
    }
}
