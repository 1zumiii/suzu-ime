// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.data.prefs.SettingsBackup
import com.osfans.trime.suzu.SuzuFeatures
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import com.osfans.trime.suzu.settings.RankSettings.Reply
import com.osfans.trime.util.appContext
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** 功能开关搬进共享设置、设置备份改用三端共用的格式 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class SharedSettingsTest {
    private class FakeCore : RankSettings.Backend {
        val values = mutableMapOf<String, String>()

        override fun describe() = Reply(0, DESCRIBE)

        override fun read(dir: String) = Reply(0, values.entries.joinToString(",", "{", "}") { "\"${it.key}\":${it.value}" })

        override fun write(dir: String, changes: String): Reply {
            for ((k, v) in Json.parseToJsonElement(changes).jsonObject) {
                if (k == "reject/me") return Reply(2, """{"reject/me":"不认识"}""")
            }
            for ((k, v) in Json.parseToJsonElement(changes).jsonObject) values[k] = v.jsonPrimitive.toString()
            return Reply(0, "")
        }
    }

    private val core = FakeCore()
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)

    @Before
    fun setUp() {
        RankSettings.backend = core
        prefs.edit { clear() }
    }

    @After
    fun tearDown() {
        RankSettings.backend = SettingsCore
        prefs.edit { clear() }
    }

    @Test
    fun `legacy switches move into shared settings once`() {
        prefs.edit {
            putBoolean(SuzuFeatures.Feature.Recent.key, false)
            putBoolean(SuzuFeatures.Feature.Generate.key, true)
            putInt(SuzuFeatures.FIX_PAUSE_KEY, 2600)
        }
        assertTrue(SuzuFeatures.migrateLegacy(prefs))
        assertEquals("false", core.values["suzu_personal/recent"])
        assertEquals("true", core.values["llm_rerank/generate"])
        assertEquals("2.5", core.values["suzu_fix/hint_pause"])
        assertFalse(prefs.contains(SuzuFeatures.Feature.Recent.key))
        assertFalse(prefs.contains(SuzuFeatures.FIX_PAUSE_KEY))
        assertFalse(SuzuFeatures.isOn(SuzuFeatures.Feature.Recent))
        assertEquals(2500L, SuzuFeatures.fixPauseMs)
        // 没有旧值时什么都不做，也不覆盖之后改过的设置
        core.values["suzu_personal/recent"] = "true"
        assertFalse(SuzuFeatures.migrateLegacy(prefs))
        assertEquals("true", core.values["suzu_personal/recent"])
    }

    @Test
    fun `backup round trip keeps shared settings mapping and android prefs`() {
        core.values["llm_rerank/unified/top_gate"] = "2.5"
        core.values["suzu_personal/pairs"] = "false"
        val text = SettingsBackup.encode(
            mapOf("auto_check_update" to JsonPrimitive(false)),
            SettingsBackup.coreValues(),
            listOf(EmojiCustom.Entry("haha", "😄 😆")),
        )
        val root = Json.parseToJsonElement(text).jsonObject
        assertEquals("\"suzu-settings\"", root["format"].toString())
        val settings = root["settings"]!!.jsonObject
        assertFalse("GPU 加速跟设备走，不备份", settings.containsKey("suzu_ai/hw_accel"))
        assertEquals("2.5", settings["llm_rerank/unified/top_gate"].toString())

        val c = SettingsBackup.parse(text, prefs)
        assertEquals(2.5, c.core["llm_rerank/unified/top_gate"]!!, 0.0)
        assertEquals(0.0, c.core["suzu_personal/pairs"]!!, 0.0)
        assertEquals(listOf(EmojiCustom.Entry("haha", "😄 😆")), c.mapping)
    }

    @Test
    fun `desktop backups import shared fields and skip the rest`() {
        val desktop = """{"format":"suzu-settings","version":1,"platform":"macos",
            "settings":{"llm_rerank/unified/top_gate":3,"key_binder/drop_cand":"Control+d","suzu_ai/hw_accel":true,
                        "llm_rerank/mixed_mode":2,"llm_rerank/long_sentence_keep":99},
            "candidate_mapping":[{"key":"Ha Ha","candidates":"😄"}],
            "appearance":{"fontSize":17}}"""
        val c = SettingsBackup.parse(desktop, prefs)
        // 中英混输只在桌面端（Android 固定关闭），核心不把它列给 Android，导入时跳过
        assertEquals(mapOf("llm_rerank/unified/top_gate" to 3.0), c.core)
        assertEquals(listOf(EmojiCustom.Entry("haha", "😄")), c.mapping)
        assertTrue(c.prefs.isEmpty())
    }

    @Test
    fun `old android backups still import as preferences`() {
        val old = """{"version":1,"settings":{"suzu_feature_corr":false,"no_such_pref":1}}"""
        val c = SettingsBackup.parse(old, prefs)
        assertEquals(mapOf(SuzuFeatures.Feature.Corr.key to false), c.prefs)
        assertTrue(c.core.isEmpty())
        assertNull(c.mapping)
    }

    companion object {
        private val DESCRIBE = """[
            {"key":"llm_rerank/unified/fp","group":"模糊音","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"suzu_fuzzy/nl","group":"模糊音","type":"bool","label":"","help":"","default":false,"safe":true},
            {"key":"llm_rerank/unified/top_gate","group":"AI 排序","type":"float","label":"","help":"","default":1.5,"min":0,"max":10,"step":0.1},
            {"key":"llm_rerank/long_sentence_keep","group":"AI 排序","type":"int","label":"","help":"","default":2,"min":0,"max":10,"step":1},
            {"key":"llm_rerank/generate","group":"AI 重排","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_fix/hint_pause","group":"输入编辑","type":"float","label":"","help":"","default":1.5,"safe":true,"min":0.5,"max":5,"step":0.5},
            {"key":"suzu_personal/recent","group":"个人习惯","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_personal/pairs","group":"个人习惯","type":"bool","label":"","help":"","default":true,"safe":true},
            {"key":"suzu_ai/hw_accel","group":"AI 重排","type":"bool","label":"","help":"","default":false,"safe":true,"device":true}
        ]"""
    }
}
