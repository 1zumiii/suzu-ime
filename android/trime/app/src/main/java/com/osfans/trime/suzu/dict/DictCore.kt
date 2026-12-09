/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import com.osfans.trime.core.Rime
import com.osfans.trime.data.base.DataManager
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

/**
 * 三端共用的词库核心（input-core/src/dicts）的安卓入口。
 * 导入的词库、启用状态和合并结果都在用户目录的 suzu_dicts/ 里，由核心维护。
 * 合并词库经方案补丁 suzu_dicts.yaml（translator/packs）挂在 suzu 方案上，部署前装上、部署后验证。
 */
object DictCore {
    /** 核心调用的结果：code 是 SuzuStatus（0 成功），body 是 JSON 或简单文本 */
    data class Result(val code: Int, val body: String) {
        val ok get() = code == 0
    }

    @Serializable
    data class Counts(
        val total: Int = 0,
        val with_reading: Int = 0,
        val low_confidence: Int = 0,
        val no_reading: Int = 0,
        val certain: Int = 0,
    )

    @Serializable
    data class Dict(
        val id: String,
        val name: String,
        val format: String = "",
        val source: String = "",
        val mode: String = "supplement",
        val pending: String = "skip",
        val enabled: Boolean = false,
        val imported_at: Long = 0,
        val counts: Counts = Counts(),
    ) {
        /** 还没校对、也没被导入的待确认词条数 */
        val pendingReview get() = if (pending == "skip") counts.low_confidence else 0
    }

    @Serializable
    data class Build(
        val state: String = "ok",
        val last: String = "",
        val message: String = "",
        val time: Long = 0,
        val active_entries: Long = 0,
        val next_entries: Long = 0,
        /** 正在生效的合并词库里来自外部导入词库的条数（不含内置附加词库） */
        val active_user_entries: Long = 0,
        val compose_error: String = "",
    )

    @Serializable
    data class Listing(val dicts: List<Dict> = emptyList(), val build: Build = Build())

    @Serializable
    data class Preview(
        val token: String,
        val name: String = "",
        val format: String = "",
        val counts: Counts = Counts(),
    )

    @Serializable
    data class Entry(val word: String, val reading: String, val source: String = "", val low: Boolean = false)

    @Serializable
    data class Entries(val entries: List<Entry> = emptyList(), val matched: Int = 0)

    @Serializable
    private data class ErrorBody(val error: String = "")

    @Serializable
    private data class CommitBody(val dict: Dict)

    private val json = Json { ignoreUnknownKeys = true }

    /** 核心返回的错误原因代码；没有时为空 */
    fun errorOf(r: Result): String = runCatching { json.decodeFromString<ErrorBody>(r.body).error }.getOrDefault("")

    init {
        // librime_jni 由 Rime 的伴生对象加载
        Rime.Companion
        setMainDict(DictPacks.SCHEMA)
    }

    private val user get() = DataManager.userDataDir.absolutePath
    private val shared get() = DataManager.sharedDataDir.absolutePath

    /** 原权重（内置附加词库）按当前词库包换算；换包后调用，再 [compose] */
    fun syncPack() {
        val map = DictPacks.active()?.let { DictCatalog.pack(it)?.weightMap }
        setSourceWeightMap(map?.flatMap { listOf(it.first, it.second) }?.toDoubleArray() ?: DoubleArray(0))
    }

    fun preview(path: String) = result(preview(user, shared, path))

    fun parsePreview(r: Result): Preview? = runCatching { json.decodeFromString<Preview>(r.body) }.getOrNull()

    fun commit(token: String, optionsJson: String) = result(commit(user, shared, token, optionsJson))

    fun committedDict(r: Result): Dict? = runCatching { json.decodeFromString<CommitBody>(r.body).dict }.getOrNull()

    fun list() = result(list(user))

    /** 读不到时为空列表 */
    fun listing(): Listing = list().takeIf { it.ok }?.let { runCatching { json.decodeFromString<Listing>(it.body) }.getOrNull() } ?: Listing()

    fun update(id: String, changesJson: String) = result(update(user, shared, id, changesJson))

    fun entries(scope: String, filter: String, query: String, offset: Int, limit: Int) =
        result(entries(user, scope, filter, query, offset, limit))

    fun parseEntries(r: Result): Entries? = runCatching { json.decodeFromString<Entries>(r.body) }.getOrNull()

    fun setReading(scope: String, word: String, old: String, new: String) =
        result(setReading(user, shared, scope, word, old, new))

    /** 按当前启用状态和主词库重新合并（换词库包后调用） */
    fun compose() = result(compose(user, shared))

    /**
     * 应用装了新版本后的第一次启动：上次验证失败的那份合并词库再试一次（失败可能来自旧版的方案或打包问题）。
     * 版本以安装时间为准，记在应用私有目录。
     */
    /** 当前安装的标识（安装或升级时间），用来判断是否装了新版本 */
    fun installStamp(): String = runCatching {
        com.osfans.trime.util.appContext.packageManager.getPackageInfo(com.osfans.trime.util.appContext.packageName, 0).lastUpdateTime
    }.getOrDefault(0L).toString()

    fun retryAfterUpgrade() {
        val installed = installStamp()
        val stamp = java.io.File(com.osfans.trime.util.appContext.noBackupFilesDir, "suzu_dicts_retry_stamp")
        if (runCatching { stamp.readText() }.getOrNull() == installed) return
        forgetFailure(user)
        runCatching { stamp.writeText(installed) }
    }

    /** 部署前（Rime 线程）：返回 true 时要做完整检查，并在部署后调用 [verifyAfterDeploy] */
    fun prepareDeploy(): Boolean = prepare(user)

    fun hasPending(): Boolean = hasPending(user)

    /** 部署后（Rime 线程）：返回 none、committed、rolled_back（要再部署一次）或 failed */
    fun verifyAfterDeploy(): String = verifyAfterDeploy(user, DictPacks.SCHEMA)

    private fun result(a: Array<String>) = Result(a[0].toIntOrNull() ?: -1, a[1])

    @JvmStatic private external fun setMainDict(name: String)

    @JvmStatic private external fun setSourceWeightMap(points: DoubleArray)

    @JvmStatic private external fun preview(user: String, shared: String, path: String): Array<String>

    @JvmStatic private external fun commit(user: String, shared: String, token: String, options: String): Array<String>

    @JvmStatic private external fun list(user: String): Array<String>

    @JvmStatic private external fun update(user: String, shared: String, id: String, changes: String): Array<String>

    @JvmStatic private external fun entries(
        user: String,
        scope: String,
        filter: String,
        query: String,
        offset: Int,
        limit: Int,
    ): Array<String>

    @JvmStatic private external fun setReading(
        user: String,
        shared: String,
        scope: String,
        word: String,
        oldReading: String,
        newReading: String,
    ): Array<String>

    @JvmStatic private external fun compose(user: String, shared: String): Array<String>

    @JvmStatic private external fun forgetFailure(user: String)

    @JvmStatic private external fun prepare(user: String): Boolean

    @JvmStatic private external fun hasPending(user: String): Boolean

    @JvmStatic private external fun verifyAfterDeploy(user: String, schema: String): String
}
