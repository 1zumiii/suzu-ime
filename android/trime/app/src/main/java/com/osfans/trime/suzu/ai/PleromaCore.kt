/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.ai

import com.osfans.trime.data.base.DataManager
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put

/**
 * 组合推理（Pleroma）：两个模型按权重组合打分。模型库、选择的读写与“实际加载哪些模型”都由核心决定
 * （input-core/src/settings/pleroma），这里只转发并解析核心返回的 JSON。
 * 模型库是 rime 用户目录下 pleroma/library.json 列出的模型，选择写在 suzu_pleroma.yaml。
 * 推理跑在 :suzu_ai 进程里，改了选择后重启推理服务生效（见 [AiDaemonLauncher.reloadIfRunning]）。
 */
object PleromaCore {
    data class Result(val code: Int, val body: String) {
        val ok get() = code == 0
    }

    @Serializable
    data class Model(
        val id: String = "",
        val title: String = "",
        val note: String = "",
        val file: String = "",
        val role: String = "generalist",
        val available: Boolean = false,
    ) {
        val expert get() = role == "expert"
    }

    @Serializable
    data class Preset(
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
        val error: String? = null,
    )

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
    )

    @Serializable
    data class Selection(
        val enabled: Boolean = false,
        val id_a: String = "",
        val id_b: String = "",
        val weight_a: Double = 0.5,
        val schedule: Int = 1,
        val mode: String = "fused",
        /** 与当前组合一致的预设的语义名（核心匹配），自定义组合时为空串 */
        val preset: String = "",
        val load: Load? = null,
        val status: JsonObject? = null,
    )

    private val json = Json { ignoreUnknownKeys = true }
    private val user get() = DataManager.userDataDir.absolutePath

    fun library(): Library? = parse(runCatching { library(user) }.getOrNull()) { json.decodeFromString<Library>(it) }

    fun selection(): Selection? = parse(runCatching { read(user) }.getOrNull()) { json.decodeFromString<Selection>(it) }

    /** 推理服务启动参数用：当前要加载的模型（JSON），关闭或文件不全时为 null */
    fun loadJson(): String? = selection()?.load?.let { json.encodeToString(Load.serializer(), it) }

    fun decodeLoad(text: String?): Load? = text?.let { runCatching { json.decodeFromString<Load>(it) }.getOrNull() }

    /** 写选择；校验失败时 body 是核心给的 {"键": "原因"} */
    fun setEnabled(on: Boolean) = write(buildJsonObject { put("enabled", on) })

    fun setPair(a: String, b: String, weightA: Double) =
        write(buildJsonObject {
            put("mode", "fused")
            put("id_a", a)
            put("id_b", b)
            put("weight_a", weightA)
        })

    fun setWeight(weightA: Double) = write(buildJsonObject { put("weight_a", weightA) })

    fun setModel(slot: String, id: String) = write(buildJsonObject { put(slot, JsonPrimitive(id)) })

    private fun write(changes: JsonObject): Result {
        val a = runCatching { write(user, changes.toString()) }.getOrNull() ?: return Result(-1, "")
        return Result(a[0].toIntOrNull() ?: -1, a[1])
    }

    private inline fun <T> parse(
        a: Array<String>?,
        decode: (String) -> T,
    ): T? {
        if (a == null || a[0].toIntOrNull() != 0) return null
        return runCatching { decode(a[1]) }.getOrNull()
    }

    @JvmStatic private external fun library(user: String): Array<String>

    @JvmStatic private external fun read(user: String): Array<String>

    @JvmStatic private external fun write(
        user: String,
        changes: String,
    ): Array<String>
}
