// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.settings.FormulaYamlCodec.Document
import com.osfans.trime.suzu.settings.FormulaYamlCodec.Rule
import com.osfans.trime.suzu.settings.FormulaYamlCodec.RuleKind
import com.osfans.trime.suzu.settings.FormulaYamlCodec.WordEntry
import java.text.Normalizer

internal data class Block(val text: String, val reading: String) {
    val label get() = when (text) {
        "{1}" -> "A"
        "{2}" -> "B"
        else -> text
    }

    companion object {
        val A = Block("{1}", "{1}")
        val B = Block("{2}", "{2}")
        val presets = linkedMapOf(
            "AA又BB" to listOf(A, A, Block("又", "you"), B, B),
            "AABB" to listOf(A, A, B, B),
            "A里AB" to listOf(A, Block("里", "li"), A, B),
            "A不AB" to listOf(A, Block("不", "bu"), A, B),
        )

        // 固定文字可以跨多个音节。按占位符切分，拒绝无法无损映射的公式。
        fun decode(rule: Rule): List<Block> {
            presets[rule.inverse]?.let { return it }
            if (rule.kind == RuleKind.ALIAS) return emptyList()
            val markers = Regex("\\{[12]\\}")   // 安卓的 ICU 正则不认未转义的 }，会抛 PatternSyntaxException
            val words = markers.split(rule.form)
            val sounds = markers.split(rule.spelling)
            val variables = markers.findAll(rule.form).map { it.value }.toList()
            require(variables == markers.findAll(rule.spelling).map { it.value }.toList())
            return buildList {
                for (i in words.indices) {
                    val sound = sounds[i].trim()
                    require(words[i].isEmpty() == sound.isEmpty())
                    if (sound.isNotEmpty()) add(Block(words[i], sound))
                    if (i < variables.size) add(if (variables[i] == "{1}") A else B)
                }
            }
        }
    }
}

internal fun plainPinyin(text: String): String =
    Normalizer.normalize(text.lowercase(), Normalizer.Form.NFD)
        .replace("u\u0308", "v").replace(Regex("\\p{M}+"), "").trim()

internal fun parseWords(raw: String, reading: (String) -> String): List<WordEntry> = buildList {
    for (line in raw.lines()) {
        val parts = line.trim().split(Regex("[\\s,，]+")).filter(String::isNotBlank)
        if (parts.isEmpty()) continue
        if (parts.size > 1 && parts.drop(1).all { it.matches(Regex("[a-zA-ZüÜ]+")) }) {
            add(WordEntry(parts.first(), plainPinyin(parts.drop(1).joinToString(" "))))
        } else {
            parts.forEach { add(WordEntry(it, reading(it))) }
        }
    }
}

internal fun List<Block>.preview(word: String): String {
    if (word.isBlank()) return ""
    val chars = Regex(".").findAll(word).map { it.value }.toList()
    if (chars.size > 2 || (Block.B in this && chars.size < 2)) return ""
    return joinToString("") {
        when (it) {
            Block.A -> chars.first()
            Block.B -> chars[1]
            else -> it.text
        }
    }
}

internal data class FormulaDraft(
    val original: Rule,
    var name: String = original.name,
    var output: String = original.form,
    var reading: String = original.spelling,
    var restore: Boolean = original.restoreContext,
    var words: String = "",
    var sample: String = "",
    val blocks: MutableList<Block> = Block.decode(original).toMutableList(),
) {
    fun applyTo(doc: Document, entries: List<WordEntry>): Document {
        val sets = LinkedHashMap(doc.sets)
        val rules = doc.rules.toMutableList()
        val kind = original.kind
        val alias = kind == RuleKind.ALIAS
        var source = original.source
        if (kind == RuleKind.SET) {
            // 共享词集仅在内容变化时分离，避免修改另一条规则。
            if (source.isEmpty() || (sets[source] != entries && rules.any { it.id != original.id && it.source == source })) {
                source = generateSequence(1) { it + 1 }.map { "set_" + it }.first { it !in sets }
            }
            sets[source] = entries
        }
        val inverse = if (kind == RuleKind.INVERSE) {
            when (blocks) {
                Block.presets["AA又BB"] -> "AA又BB"
                Block.presets["AABB"] -> "AABB"
                else -> "custom"
            }
        } else ""
        val builtin = inverse.isNotEmpty() && inverse != "custom"
        val rule = original.copy(
            name = name.trim(),
            source = source,
            inverse = inverse,
            restoreContext = !alias && restore,
            form = when {
                alias -> output.trim()
                builtin -> ""
                else -> blocks.joinToString("") { it.text }
            },
            spelling = when {
                alias -> plainPinyin(reading)
                builtin -> ""
                else -> blocks.joinToString(" ") { it.reading }
            },
        )
        val index = rules.indexOfFirst { it.id == rule.id }
        if (index < 0) rules.add(rule) else rules[index] = rule
        return Document(sets, rules)
    }
}
