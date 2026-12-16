/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.charleskorn.kaml.Yaml
import com.osfans.trime.core.Rime
import com.osfans.trime.data.base.DataManager
import kotlinx.serialization.decodeFromString
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

/**
 * 造词工坊规则的结构化模型与 YAML 编解码（与 suzu_variants.yaml 双向兼容）。
 * 严格解析，不能完整读取的文件不允许直接改写。
 */
object FormulaYamlCodec {
    data class WordEntry(val word: String, val pinyin: String)

    enum class RuleKind { INVERSE, SET, ALIAS }

    data class Rule(
        val id: String,
        val kind: RuleKind,
        val enabled: Boolean = true,
        val inverse: String = "",
        val source: String = "",
        val form: String = "",
        val spelling: String = "",
        val name: String = "",
        val restoreContext: Boolean = false,
    )

    data class Document(
        val sets: LinkedHashMap<String, List<WordEntry>> = linkedMapOf(),
        val rules: MutableList<Rule> = mutableListOf(),
    )

    @Serializable
    private data class FileData(
        val version: Int,
        val sets: Map<String, List<List<String>>>? = null,
        val rules: List<Map<String, String>>? = null,
    )

    fun parse(yaml: String): Document {
        val doc = Document()
        if (yaml.lineSequence().all { it.substringBefore('#').isBlank() }) return doc
        val data = Yaml.default.decodeFromString<FileData>(yaml)
        require(data.version == 1)
        data.sets.orEmpty().forEach { (key, values) ->
            doc.sets[key] = values.map {
                require(it.size == 2)
                WordEntry(it[0], it[1])
            }
        }
        val keys = setOf("id", "name", "enabled", "inverse", "source", "form", "spelling", "context")
        for (fields in data.rules.orEmpty()) {
            require(keys.containsAll(fields.keys))
            val kind = when {
                "inverse" in fields -> RuleKind.INVERSE
                "source" in fields -> RuleKind.SET
                else -> RuleKind.ALIAS
            }
            doc.rules += Rule(
                id = fields.getValue("id"),
                kind = kind,
                name = fields["name"].orEmpty(),
                enabled = fields["enabled"] !in listOf("false", "0"),
                inverse = fields["inverse"].orEmpty(),
                source = fields["source"].orEmpty(),
                form = fields["form"].orEmpty(),
                spelling = fields["spelling"].orEmpty(),
                restoreContext = fields["context"] == "source",
            )
        }
        return doc
    }

    fun serialize(doc: Document): String {
        if (doc.rules.isEmpty() && doc.sets.isEmpty()) return ""
        val sb = StringBuilder()
        sb.append("version: 1\n")
        if (doc.sets.isNotEmpty()) {
            sb.append("sets:\n")
            for ((name, entries) in doc.sets) {
                val items = entries.joinToString(", ") { e ->
                    "[${quote(e.word)}, ${quote(e.pinyin)}]"
                }
                sb.append("  ").append(scalar(name)).append(": [").append(items).append("]\n")
            }
        }
        sb.append("rules:\n")
        for (r in doc.rules) {
            sb.append("  - id: ").append(scalar(r.id)).append('\n')
            if (r.name.isNotEmpty()) sb.append("    name: ").append(quote(r.name)).append('\n')
            if (!r.enabled) sb.append("    enabled: false\n")
            if (r.kind == RuleKind.INVERSE) sb.append("    inverse: ").append(r.inverse).append('\n')
            if (r.kind == RuleKind.SET) sb.append("    source: ").append(scalar(r.source)).append('\n')
            if (r.kind != RuleKind.INVERSE || r.inverse == "custom") {
                sb.append("    form: ").append(quote(r.form)).append('\n')
                sb.append("    spelling: ").append(quote(r.spelling)).append('\n')
            }
            if (r.restoreContext) sb.append("    context: source\n")
        }
        return sb.toString()
    }

    fun nextId(doc: Document, prefix: String): String {
        val existing = doc.rules.mapTo(HashSet()) { it.id }
        var idx = 1
        while ("$prefix-$idx" in existing) idx++
        return "$prefix-$idx"
    }

    private fun scalar(s: String) = if (s.matches(Regex("[A-Za-z0-9_-]+"))) s else quote(s)

    private fun quote(s: String): String {
        val escaped = s.replace("\\", "\\\\").replace("\"", "\\\"")
        return "\"$escaped\""
    }
}

/**
 * 造词工坊：管理用户目录下的 suzu_variants.yaml，与原生核心共用同一套校验与预览结果。
 * 默认空规则，原子保存后在下次组字生效，不影响原有 emoji_custom.txt。
 */
object FormulaWorkshopStore {
    const val FILE_NAME = "suzu_variants.yaml"
    private val file get() = DataManager.userDataDir.resolve(FILE_NAME)
    private val json = Json { ignoreUnknownKeys = true; isLenient = true }

    @Serializable
    data class Diagnostic(val line: Int = 0, val code: String = "", val message: String = "")

    @Serializable
    data class PreviewItem(
        @SerialName("rule_id") val ruleId: String = "",
        val kind: String = "",
        val spelling: String = "",
        val surface: String = "",
        val semantic: String = "",
        @SerialName("has_conflict") val hasConflict: Boolean = false,
        @SerialName("conflict_note") val conflictNote: String = "",
    )

    @Serializable
    private data class StatsPayload(
        @SerialName("compiled_items") val compiledItems: Int = 0,
        @SerialName("inverse_rules") val inverseRules: Int = 0,
    )

    @Serializable
    private data class ValidationPayload(
        val ok: Boolean = false,
        val errors: List<Diagnostic> = emptyList(),
        val warnings: List<Diagnostic> = emptyList(),
        val previews: List<PreviewItem> = emptyList(),
        val stats: StatsPayload? = null,
    )

    data class Validation(
        val ok: Boolean,
        val errors: List<Diagnostic>,
        val warnings: List<Diagnostic>,
        val previews: List<PreviewItem>,
        val compiledItems: Int,
        val inverseRules: Int,
    )

    fun load(): String = if (file.exists()) file.readText() else ""

    fun parseValidationJson(raw: String): Validation {
        if (raw.isBlank()) {
            return Validation(false, listOf(Diagnostic(0, "jni_error", "校验服务未就绪")), emptyList(), emptyList(), 0, 0)
        }
        return runCatching {
            val payload = json.decodeFromString(ValidationPayload.serializer(), raw)
            Validation(
                ok = payload.ok,
                errors = payload.errors,
                warnings = payload.warnings,
                previews = payload.previews,
                compiledItems = payload.stats?.compiledItems ?: 0,
                inverseRules = payload.stats?.inverseRules ?: 0,
            )
        }.getOrElse {
            Validation(false, listOf(Diagnostic(0, "parse_error", "校验结果解析失败")), emptyList(), emptyList(), 0, 0)
        }
    }

    fun validate(yaml: String): Validation {
        val raw = runCatching { Rime.validateFormulaYaml(yaml) }.getOrDefault("")
        return parseValidationJson(raw)
    }

    @Synchronized
    fun save(yaml: String, expected: String) {
        check(load() == expected)
        val tmp = DataManager.userDataDir.resolve("$FILE_NAME.tmp")
        tmp.writeText(yaml)
        check(tmp.renameTo(file))
    }
}
