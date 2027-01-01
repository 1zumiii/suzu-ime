/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import android.util.AtomicFile
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.suzu.SuzuAssets
import com.osfans.trime.util.appContext
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import java.io.File

/**
 * 组合推理（Pleroma）：两个模型按权重组合打分。模型库、选择的读写与“实际加载哪些模型”都由核心决定
 * （input-core/src/settings/pleroma），这里只转发并解析核心返回的 JSON。
 * 名录随安装包提供，模型下载到 Rime 用户目录的 pleroma/，选择写入 suzu_pleroma.yaml。
 * 修改选择后重启推理服务，使新配置生效。
 */
object PleromaCore {
    data class Result(val code: Int, val body: String) {
        val ok get() = code == 0

        fun errorMessage(): String? = runCatching { json.decodeFromString<Map<String, String>>(body).values.joinToString("，") }
            .getOrNull()?.takeIf(String::isNotBlank)
    }

    @Serializable
    data class Model(
        val id: String = "",
        val title: String = "",
        val picker_title: String = "",
        val note: String = "",
        val file: String = "",
        val role: String = "generalist",
        val available: Boolean = false,
        val owned: Boolean = true,
        val vocab: String = "",
        val repo: String = "",
        val revision: String = "",
        val size: Long = 0,
        val sha256: String = "",
        val vocab_remote: String = "",
        val vocab_sha256: String = "",
        val vocab_size: Long = 0,
    ) {
        val expert get() = role == "expert"

        /** 精排模型（Ennoia）：只有一个文件，没有词表 */
        val refiner get() = role == "refiner"
        val pickerTitle get() = picker_title.ifBlank { title }

        /** 卡片和提示里用的短名：去掉“Suzu-Pleroma-”“Suzu-UER6-”这类前缀和括号说明，同 Mac */
        val shortTitle: String get() {
            val prefix = "Suzu-Pleroma-"
            if (title.startsWith(prefix) && title.length > prefix.length) return title.removePrefix(prefix)
            if (title.startsWith("Suzu-UER")) title.substringAfterLast('-').takeIf { it.isNotEmpty() }?.let { return it }
            return pickerTitle.substringBefore('（').substringBefore('(').trim().ifEmpty { title }
        }

        val canDownload get() =
            listOf(id, file).all { filename.matches(it) } &&
                repository.matches(repo) && hex40.matches(revision) && hex64.matches(sha256) &&
                size in 1..10_000_000_000L &&
                (
                    refiner || listOf(vocab, vocab_remote).all { filename.matches(it) } &&
                        hex64.matches(vocab_sha256) && vocab_size in 1..10_000_000L
                )
    }

    @Serializable
    data class Preset(
        val id: String = "",
        val title: String = "",
        /** 组合的语义名（如“技术增强”），卡片大字；核心在没配置时用 title */
        val name: String = "",
        val a: String = "",
        val b: String = "",
        val weight_a: Double = 0.5,
    )

    @Serializable
    data class Library(
        val dir: String = "",
        val models: List<Model> = emptyList(),
        val presets: List<Preset> = emptyList(),
        val capabilities: List<String> = emptyList(),
        val error: String? = null,
        val refiners: List<Model> = emptyList(),
    ) {
        /** 汇流用的精排模型；名录里没有时不提供汇流 */
        val refiner get() = refiners.firstOrNull()
    }

    /** 推理服务要加载的模型，核心按选择与文件是否齐全算出；fused 为 false 时只用 model（模型库里的单个模型） */
    @Serializable
    data class Load(
        val fused: Boolean = false,
        val model: String = "",
        val vocab: String = "",
        val model_b: String = "",
        val vocab_b: String = "",
        val weight_a: Double = 1.0,
        val schedule: Int = 1,
        /** 组合之上的精排模型，没有时为空串 */
        val refiner: String = "",
        /** 精排占多少；负数表示用核心的默认值 */
        val refine_weight: Double = -1.0,
    )

    @Serializable
    data class Selection(
        val enabled: Boolean = false,
        val id_a: String = "",
        val id_b: String = "",
        val id_single: String = "",
        val mode: String = "fused",
        val weight_a: Double = 0.5,
        val schedule: Int = 1,
        /** 组合之上开了精排（汇流），且文件在 */
        val refine: Boolean = false,
        /** 与当前组合一致的预设的语义名（核心匹配），自定义组合时为空串 */
        val preset: String = "",
        val load: Load? = null,
        val status: JsonObject? = null,
    )

    private val json = Json { ignoreUnknownKeys = true }
    private val filename = Regex("[A-Za-z0-9_-][A-Za-z0-9_.-]*")
    private val repository = Regex("IzumiThe3rd/[A-Za-z0-9_-]+")
    private val hex40 = Regex("[0-9a-f]{40}")
    private val hex64 = Regex("[0-9a-f]{64}")
    private val user get() = DataManager.userDataDir.absolutePath
    private val models get() = SuzuAssets.modelStoreRoot.absolutePath
    private val catalog by lazy {
        val file = File(appContext.filesDir, "pleroma.json")
        val bundled = appContext.assets.open("pleroma.json").use { it.readBytes() }
        val atomic = AtomicFile(file)
        val current = runCatching { atomic.readFully() }.getOrNull()
        if (current?.contentEquals(bundled) != true) {
            val out = atomic.startWrite()
            try {
                out.write(bundled)
                atomic.finishWrite(out)
            } catch (error: Exception) {
                atomic.failWrite(out)
                throw error
            }
        }
        file.absolutePath
    }

    fun library(): Library? = parse(runCatching { library(user, catalog, models) }.getOrNull()) { json.decodeFromString<Library>(it) }

    fun selection(): Selection? = parse(runCatching { read(user, catalog, models) }.getOrNull()) { json.decodeFromString<Selection>(it) }

    /** 推理服务启动参数用：当前要加载的模型（JSON），关闭或文件不全时为 null */
    fun loadJson(): String? = selection()?.load?.let { json.encodeToString(Load.serializer(), it) }

    fun decodeLoad(text: String?): Load? = text?.let { runCatching { json.decodeFromString<Load>(it) }.getOrNull() }

    /** 写选择；校验失败时 body 是核心给的 {"键": "原因"} */
    fun setEnabled(on: Boolean) = write(buildJsonObject { put("enabled", on) })

    fun setPair(a: String, b: String, weightA: Double, enable: Boolean? = null, refine: Boolean? = null) =
        write(buildJsonObject {
            put("mode", "fused")
            put("id_a", a)
            put("id_b", b)
            put("weight_a", weightA)
            if (enable != null) put("enabled", enable)
            if (refine != null) put("refine", refine)
        })

    fun setWeight(weightA: Double) = write(buildJsonObject { put("weight_a", weightA) })

    fun setModel(slot: String, id: String) = write(buildJsonObject { put(slot, JsonPrimitive(id)) })

    @Synchronized
    fun remove(id: String): Result = result { remove(user, catalog, models, id) }

    fun references(file: File): Boolean =
        file.exists() && runCatching { references(user, file.absolutePath) }.getOrDefault(true)

    @Synchronized
    private fun write(changes: JsonObject): Result {
        return result { write(user, catalog, models, changes.toString()) }
    }

    private inline fun result(call: () -> Array<String>): Result {
        val a = runCatching(call).getOrNull() ?: return Result(-1, "")
        return Result(a[0].toIntOrNull() ?: -1, a[1])
    }

    private inline fun <T> parse(
        a: Array<String>?,
        decode: (String) -> T,
    ): T? {
        if (a == null || a[0].toIntOrNull() != 0) return null
        return runCatching { decode(a[1]) }.getOrNull()
    }

    @JvmStatic private external fun library(user: String, catalog: String, models: String): Array<String>

    @JvmStatic private external fun read(user: String, catalog: String, models: String): Array<String>

    @JvmStatic private external fun write(user: String, catalog: String, models: String, changes: String): Array<String>

    @JvmStatic private external fun remove(user: String, catalog: String, models: String, id: String): Array<String>

    @JvmStatic private external fun references(user: String, path: String): Boolean
}
