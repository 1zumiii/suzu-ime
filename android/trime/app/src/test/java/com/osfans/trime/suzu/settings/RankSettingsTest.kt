// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.settings.RankSettings.Field
import com.osfans.trime.suzu.settings.RankSettings.Reply
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Before
import org.junit.Test
import java.io.File
import java.nio.file.Files

/**
 * 文件读写、校验和模糊音联动由共享核心负责（input-core/tests 的 test_android_settings_profile）。
 * 这里只测 Kotlin 一侧：解析核心的字段表与取值、按类型编码写入、判断是否要重新部署、转交错误。
 */
class RankSettingsTest {
    private val dir = Files.createTempDirectory("rank").toFile()

    private class FakeCore : RankSettings.Backend {
        var values = mutableMapOf<String, String>()
        val writes = mutableListOf<String>()
        var reject: String? = null
        var readable = true

        override fun describe() = Reply(0, DESCRIBE)

        override fun read(dir: String) =
            if (!readable) Reply(-1, "") else Reply(0, values.entries.joinToString(",", "{", "}") { "\"${it.key}\":${it.value}" })

        override fun write(dir: String, changes: String): Reply {
            reject?.let { return Reply(2, it) }
            writes += changes
            for ((k, v) in Json.parseToJsonElement(changes).jsonObject) values[k] = v.jsonPrimitive.toString()
            return Reply(0, "")
        }
    }

    private val core = FakeCore()

    @Before
    fun setUp() {
        RankSettings.backend = core
    }

    @After
    fun tearDown() {
        RankSettings.backend = SettingsCore
    }

    @Test
    fun `field table comes from the core and every Android key exists there`() {
        val m = RankSettings.meta
        assertEquals(Field.entries.toSet(), m.keys)
        assertEquals(RankSettings.Meta(RankSettings.Type.Float, 0.0, 10.0, 0.1, 3.0), m[Field.FuzzyPenalty])
        assertEquals(RankSettings.Type.Bool, m[Field.FuzzySwitch]!!.type)
        assertEquals(5.0, m[Field.EmojiDefer]!!.def, 0.0)
        // 与核心源码的字段表（settings_fields.h）对照，防止 Kotlin 侧的键与核心脱节
        val srcDir = File("../../../input-core/src/settings").takeIf { it.isDirectory } ?: return
        val text = listOf("settings.cpp", "settings_fields.h").joinToString("\n") { File(srcDir, it).readText() }
        for (f in Field.entries) {
            assertTrue(f.path, text.contains("\"${f.path}\"") || f == Field.FuzzySwitch || f == Field.FuzzyPenalty)
        }
        assertTrue(text.contains("kFuzzySwitch[] = \"${Field.FuzzySwitch.path}\""))
        assertTrue(text.contains("kFuzzyPenalty[] = \"${Field.FuzzyPenalty.path}\""))
    }

    @Test
    fun `values decode booleans and numbers and fall back to defaults`() {
        core.values = mutableMapOf(Field.FuzzySwitch.path to "true", Field.FuzzyPenalty.path to "1.5", Field.LongKeep.path to "4")
        val v = RankSettings.load(dir)
        assertEquals(1.0, v[Field.FuzzySwitch]!!, 0.0)
        assertEquals(1.5, RankSettings.value(Field.FuzzyPenalty, v), 0.0)
        assertEquals(4.0, RankSettings.value(Field.LongKeep, v), 0.0)
        assertEquals(1.5, RankSettings.value(Field.Stick, v), 0.0)
        core.readable = false
        assertTrue(RankSettings.load(dir).isEmpty())
        assertEquals(3.0, RankSettings.value(Field.FuzzyPenalty, RankSettings.load(dir)), 0.0)
    }

    @Test
    fun `save sends only the changed keys with the field's JSON type`() {
        RankSettings.save(mapOf(Field.Typo to 0.0, Field.EmojiDefer to 8.0, Field.FuzzyPenalty to 0.0), dir)
        val sent = Json.parseToJsonElement(core.writes.single()).jsonObject
        assertEquals(setOf(Field.Typo.path, Field.EmojiDefer.path, Field.FuzzyPenalty.path), sent.keys)
        assertEquals("false", sent[Field.Typo.path].toString())
        assertEquals("8", sent[Field.EmojiDefer.path].toString())
        assertEquals("0.0", sent[Field.FuzzyPenalty.path].toString())
    }

    @Test
    fun `deploy is needed only when the pairs reaching the speller change`() {
        assertFalse(RankSettings.save(mapOf(Field.NL to 1.0), dir))
        assertTrue(RankSettings.save(mapOf(Field.FuzzySwitch to 1.0), dir))
        assertFalse(RankSettings.save(mapOf(Field.FuzzyPenalty to 0.5), dir))
        assertTrue(RankSettings.save(mapOf(Field.RL to 1.0), dir))
        assertEquals(listOf("nl", "rl"), RankSettings.fuzzyPairs(RankSettings.load(dir)))
        assertTrue(RankSettings.save(mapOf(Field.FuzzySwitch to 0.0), dir))
        assertEquals(emptyList<String>(), RankSettings.fuzzyPairs(RankSettings.load(dir)))
    }

    @Test
    fun `core validation errors surface as the exception message`() {
        core.reject = """{"suzu_ai/fuzzy_penalty":"超出范围 0～10"}"""
        try {
            RankSettings.save(mapOf(Field.FuzzyPenalty to 11.0), dir)
            fail()
        } catch (e: IllegalStateException) {
            assertEquals("超出范围 0～10", e.message)
        }
    }

    @Test
    fun `sliders follow the core step and range`() {
        val p = RankSettings.meta[Field.FuzzyPenalty]!!
        assertEquals(100, p.maxProgress)
        assertEquals(15, p.sliderProgress(1.5))
        assertEquals(0.0, p.sliderValue(0), 0.0)
        assertEquals(1.6, p.sliderValue(16), 1e-9)
        val keep = RankSettings.meta[Field.LongKeep]!!
        assertEquals(10, keep.maxProgress)
        assertEquals(2, keep.sliderProgress(2.0))
        assertEquals("3", RankSettings.format(Field.LongKeep, 3.0))
        assertEquals("1.5", RankSettings.format(Field.FuzzyPenalty, 1.5))
        assertEquals("true", RankSettings.format(Field.Typo, 1.0))
    }

    @Test
    fun `all numeric core fields are listed with choice options and the device flag`() {
        val byKey = RankSettings.fields.associateBy { it.key }
        assertFalse("快捷键不是数值字段", byKey.containsKey("key_binder/drop_cand"))
        assertEquals(listOf("关闭", "仅大写开头", "大小写"), byKey["llm_rerank/mixed_mode"]!!.options)
        assertEquals("首位门控", byKey["llm_rerank/unified/top_gate"]!!.label)
        assertTrue(byKey["suzu_ai/hw_accel"]!!.device)
        assertFalse(byKey["llm_rerank/unified/top_gate"]!!.device)
    }

    @Test
    fun `saveAll writes by path and null removes the override`() {
        RankSettings.saveAll(mapOf("llm_rerank/unified/top_gate" to 2.0, "suzu_personal/recent" to 0.0, "llm_rerank/long_sentence_keep" to null), dir)
        val w = Json.parseToJsonElement(core.writes.last()).jsonObject
        assertEquals("2.0", w["llm_rerank/unified/top_gate"].toString())
        assertEquals("false", w["suzu_personal/recent"].toString())
        assertEquals("null", w["llm_rerank/long_sentence_keep"].toString())
    }

    @Test
    fun `cached value follows saves`() {
        core.values = mutableMapOf(Field.FixHint.path to "true")
        assertEquals(1.0, RankSettings.cached(Field.FixHint, dir), 0.0)
        RankSettings.save(mapOf(Field.FixHint to 0.0), dir)
        assertEquals(0.0, RankSettings.cached(Field.FixHint, dir), 0.0)
        assertEquals(1.5, RankSettings.cached(Field.FixPause, dir), 0.0)
    }

    companion object {
        // 摘自核心 describe_json 的输出格式
        private val DESCRIBE = """[
            {"key":"llm_rerank/unified/fp","group":"模糊音","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"suzu_fuzzy/nl","group":"模糊音","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"suzu_fuzzy/rl","group":"模糊音","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"suzu_fuzzy/fh","group":"模糊音","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"suzu_ai/fuzzy_penalty","group":"AI 排序","type":"float","label":"","help":"","default":3,"min":0,"max":10,"step":0.1},
            {"key":"llm_rerank/unified/stick","group":"AI 排序","type":"float","label":"","help":"","default":1.5,"min":0,"max":5,"step":0.1},
            {"key":"llm_rerank/long_sentence_keep","group":"AI 排序","type":"int","label":"","help":"","default":2,"min":0,"max":10,"step":1},
            {"key":"llm_rerank/typo","group":"输入编辑","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"llm_rerank/mixed_mode","group":"中英混输","type":"choice","label":"","help":"","default":0,"safe":true,"options":["关闭","仅大写开头","大小写"],"min":0,"max":2,"step":1},
            {"key":"llm_rerank/mixed_ambiguous","group":"中英混输","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"llm_rerank/lattice_async","group":"AI 重排","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"emoji_defer_filter/min_position","group":"候选显示","type":"int","label":"","help":"","default":5,"safe":true,"min":0,"max":20,"step":1},
            {"key":"llm_rerank/stage2","group":"AI 重排","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"llm_rerank/generate","group":"AI 重排","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_fix/hint","group":"输入编辑","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_fix/hint_pause","group":"输入编辑","type":"float","label":"","help":"","default":1.5,"safe":true,"min":0.5,"max":5,"step":0.5},
            {"key":"suzu_fix/cursor_swap","group":"输入编辑","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_fix/predict","group":"输入编辑","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_personal/recent","group":"个人习惯","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_personal/pairs","group":"个人习惯","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_personal/corr","group":"个人习惯","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"llm_rerank/unified/top_gate","group":"AI 排序","type":"float","label":"首位门控","help":"说明","default":1.5,"min":0,"max":10,"step":0.1},
            {"key":"suzu_ai/hw_accel","group":"AI 重排","type":"bool","label":"","help":"","default":false,"safe":true,"device":true},
            {"key":"key_binder/drop_cand","group":"快捷键","type":"key","label":"","help":"","default":"Control+d","safe":true}
        ]"""
    }
}
