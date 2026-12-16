/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.dict.DeletedWordsProtocol
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DeletedWordsAndFormulaTest {
    @Test
    fun parsesDeletedWordsListAndRestoreJson() {
        val listJson = """
            {
              "status": 0,
              "entries": [
                {"dict":"suzu","code":"ni hao","raw_code":"ni hao ","text":"你好","readonly":false},
                {"dict":"强制删词","code":"全局屏蔽","raw_code":"__cold_drop__","text":"错词","readonly":false}
              ],
              "total": 2,
              "all_total": 5,
              "offset": 0,
              "limit": 100,
              "readonly": false,
              "any_readonly": true
            }
        """.trimIndent()
        val parsed = DeletedWordsProtocol.parseList(listJson).getOrThrow()
        assertEquals(0, parsed.status)
        assertEquals(2, parsed.entries.size)
        assertEquals("ni hao ", parsed.entries[0].rawCode)
        assertEquals("强制删词", parsed.entries[1].dict)
        assertEquals(5, parsed.allTotal)
        assertFalse(parsed.readonly)
        assertTrue(parsed.anyReadonly)

        val restoreJson = """{"status":0,"restored":true,"already_restored":true,"dict":"suzu","code":"ni hao","text":"你好"}"""
        val restored = DeletedWordsProtocol.parseRestore(restoreJson).getOrThrow()
        assertEquals(0, restored.status)
        assertTrue(restored.restored)
        assertTrue(restored.alreadyRestored)
        assertEquals("你好", restored.text)
    }

    @Test
    fun roundTripsFormulaYamlDocument() {
        val yaml = """
            version: 1
            sets:
              elements: [[碳, "tan"], [氖, "nai"]]
            rules:
              - id: open-repeat-1
                inverse: AA又BB
                context: source
              - id: elements-1
                enabled: false
                source: elements
                form: "{1}基米"
                spelling: "{1} ji mi"
              - id: alias-1
                form: "谷谷歌歌"
                spelling: "gu gu ga ga"
        """.trimIndent()

        val doc = FormulaYamlCodec.parse(yaml)
        assertEquals(2, doc.sets["elements"]?.size)
        assertEquals(3, doc.rules.size)
        assertEquals(FormulaYamlCodec.RuleKind.INVERSE, doc.rules[0].kind)
        assertTrue(doc.rules[0].restoreContext)
        assertFalse(doc.rules[1].enabled)
        assertEquals(FormulaYamlCodec.RuleKind.ALIAS, doc.rules[2].kind)
        assertEquals("open-repeat-2", FormulaYamlCodec.nextId(doc, "open-repeat"))

        val serialized = FormulaYamlCodec.serialize(doc)
        val reparsed = FormulaYamlCodec.parse(serialized)
        assertEquals(doc.sets, reparsed.sets)
        assertEquals(doc.rules, reparsed.rules)
    }

    @Test
    fun parsesFormulaValidationPayload() {
        val raw = """
            {
              "ok": true,
              "errors": [],
              "warnings": [{"line": 3, "code": "conflict", "message": "存在重码"}],
              "previews": [{"rule_id":"alias-1","kind":"alias","spelling":"gu gu ga ga","surface":"谷谷歌歌","semantic":"","has_conflict":true,"conflict_note":"咕咕嘎嘎"}],
              "stats": {"compiled_items": 4, "inverse_rules": 1}
            }
        """.trimIndent()
        val v = FormulaWorkshopStore.parseValidationJson(raw)
        assertTrue(v.ok)
        assertEquals(1, v.warnings.size)
        assertEquals(3, v.warnings[0].line)
        assertEquals(1, v.previews.size)
        assertTrue(v.previews[0].hasConflict)
        assertEquals(4, v.compiledItems)
        assertEquals(1, v.inverseRules)
    }

    @Test
    fun macCustomRuleSurvivesEditingAnotherRule() {
        val yaml = """
            version: 1
            rules:
              - id: custom-1
                name: "自定义 #1"
                enabled: false
                inverse: custom
                form: "{1}里{1}{2}"
                spelling: "{1} li {1} {2}"
                context: source
        """.trimIndent()
        val original = FormulaYamlCodec.parse(yaml)
        val rule = original.rules.single()
        assertEquals("自定义 #1", rule.name)
        assertFalse(rule.enabled)
        assertEquals(Block.presets["A里AB"], Block.decode(rule))
        val added = FormulaDraft(FormulaYamlCodec.Rule("other", FormulaYamlCodec.RuleKind.ALIAS),
            output = "文字", reading = "wen zi").applyTo(original, emptyList())
        val reread = FormulaYamlCodec.parse(FormulaYamlCodec.serialize(added))
        assertEquals(rule, reread.rules.first())
        assertEquals(added, reread)
        assertEquals(rule, FormulaDraft(rule).applyTo(original, emptyList()).rules.single())
    }

    @Test
    fun presetsCompileAndPreviewWithIndependentContext() {
        val outputs = listOf("甲甲又乙乙", "甲甲乙乙", "甲里甲乙", "甲不甲乙")
        Block.presets.values.forEachIndexed { i, blocks ->
            val draft = FormulaDraft(
                FormulaYamlCodec.Rule("rule-1", FormulaYamlCodec.RuleKind.INVERSE, inverse = "AABB"),
                blocks = blocks.toMutableList(), restore = i % 2 == 0,
            )
            val doc = draft.applyTo(FormulaYamlCodec.Document(), emptyList())
            val rule = FormulaYamlCodec.parse(FormulaYamlCodec.serialize(doc)).rules.single()
            assertEquals(i % 2 == 0, rule.restoreContext)
            assertEquals(outputs[i], Block.decode(rule).preview("甲乙"))
            assertEquals("", Block.decode(rule).preview("甲"))
            assertEquals(i >= 2, rule.inverse == "custom")
        }
    }

    @Test
    fun separateEditedSetWithoutChangingSharedRules() {
        val doc = FormulaYamlCodec.parse("""
            version: 1
            sets:
              group:
                - ["甲", "jia"]
            rules:
              - id: first
                source: group
                form: "{1}字"
                spelling: "{1} zi"
              - id: second
                source: group
                form: "{1}{1}"
                spelling: "{1} {1}"
        """.trimIndent())
        val entries = parseWords("乙 丙\n行 hang") { if (it == "乙") "yi" else "bing" }
        assertEquals(listOf("yi", "bing", "hang"), entries.map { it.pinyin })
        val changed = FormulaDraft(doc.rules.first()).applyTo(doc, entries)
        assertEquals("group", changed.rules.last().source)
        assertEquals("甲", changed.sets.getValue("group").single().word)
        assertEquals(entries, changed.sets[changed.rules.first().source])
        assertEquals(changed, FormulaYamlCodec.parse(FormulaYamlCodec.serialize(changed)))
        assertEquals("lv se", plainPinyin("Lǜ sè"))
    }

    @Test
    fun unknownFieldsCannotBeSilentlyDropped() {
        assertTrue(runCatching {
            FormulaYamlCodec.parse("version: 1\nrules:\n  - id: future\n    advanced: true")
        }.isFailure)
        assertTrue(FormulaYamlCodec.parse("version: 1\nrules:\n").rules.isEmpty())
    }

    @Test
    fun rimeImplementsEverySessionMethod() {
        val impl = com.osfans.trime.core.Rime::class.java
        for (method in com.osfans.trime.core.RimeApi::class.java.declaredMethods) {
            if (!java.lang.reflect.Modifier.isAbstract(method.modifiers)) continue
            val target = impl.getMethod(method.name, *method.parameterTypes)
            assertFalse(method.name, java.lang.reflect.Modifier.isAbstract(target.modifiers))
        }
    }
}
