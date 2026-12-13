// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import com.osfans.trime.suzu.settings.RankSettings.Field
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.file.Files

class RankSettingsTest {
    private val dir = Files.createTempDirectory("rank").toFile()

    @Test
    fun `old preferences and all fuzzy combinations survive reload and reset`() {
        val file = dir.resolve(RankSettings.FILE)
        file.writeText("patch:\n  llm_rerank/unified/stick: 1.8\n")
        assertEquals(3.0, RankSettings.value(Field.FuzzyPenalty, RankSettings.load(dir)), 0.0)
        for (mask in 7 downTo 0) {
            val fields = RankSettings.pairs.keys.toList()
            val values = RankSettings.load(dir).toMutableMap()
            fields.forEachIndexed { i, f -> values[f] = ((mask shr i) and 1).toDouble() }
            values[Field.FuzzyPenalty] = if (mask == 0) 3.0 else 2.0
            RankSettings.saveFuzzy(values, dir)
            val saved = RankSettings.load(dir)
            val yaml = file.readText()
            assertEquals(1.8, saved[Field.Stick]!!, 0.0)
            assertNull(saved[Field.LongKeep])
            assertEquals(values[Field.FuzzyPenalty], saved[Field.FuzzyPenalty])
            assertEquals(mask != 0, yaml.contains("speller/algebra/+"))
            fields.forEachIndexed { i, f ->
                val pair = listOf("nl", "rl", "fh")[i]
                assertEquals(values[f], saved[f])
                for (p in listOf(pair, pair.reversed())) {
                    assertEquals(values[f] == 1.0, yaml.contains("derive/^${p[0]}/${p[1]}/"))
                }
            }
            if (mask == 7) assertTrue(yaml.indexOf("^l/r/") < yaml.indexOf("^n/l/"))
        }
    }

    @Test
    fun `pairs only reach the speller while the AI switch is on`() {
        val file = dir.resolve(RankSettings.FILE)
        // 开关关着：勾选只保存，不写拼写规则，也不需要部署
        assertEquals(false, RankSettings.saveFuzzy(mapOf(Field.NL to 1.0), dir))
        assertEquals(false, file.readText().contains("speller/algebra/+"))
        assertEquals(1.0, RankSettings.load(dir)[Field.NL]!!, 0.0)
        // 打开开关：规则变化，需要部署
        assertEquals(true, RankSettings.saveFuzzy(mapOf(Field.FuzzyPenalty to 2.0), dir))
        assertTrue(file.readText().contains("derive/^n/l/"))
        assertEquals(true, RankSettings.saveFuzzy(mapOf(Field.RL to 1.0), dir))
        assertEquals(true, RankSettings.saveFuzzy(mapOf(Field.FuzzyPenalty to 3.0), dir))
        assertEquals(false, file.readText().contains("speller/algebra/+"))
        // 没勾音对时切换开关只热更新
        RankSettings.saveFuzzy(mapOf(Field.NL to 0.0, Field.RL to 0.0), dir)
        assertEquals(false, RankSettings.saveFuzzy(mapOf(Field.FuzzyPenalty to 2.0), dir))
    }

    @Test
    fun `defaults apply without a file`() {
        val v = RankSettings.load(dir)
        assertEquals(1.5, RankSettings.value(Field.Stick, v), 0.0)
        assertEquals(2.0, RankSettings.value(Field.LongKeep, v), 0.0)
        assertEquals(5.0, RankSettings.value(Field.EmojiDefer, v), 0.0)
    }

    @Test
    fun `emoji defer writes the shared hot-reload key as an integer within 0 to 20`() {
        RankSettings.save(mapOf(Field.EmojiDefer to 8.0), dir)
        assertTrue(dir.resolve(RankSettings.FILE).readText().contains("  emoji_defer_filter/min_position: 8\n"))
        assertEquals(8.0, RankSettings.load(dir)[Field.EmojiDefer]!!, 0.0)
        assertEquals(0.0, RankSettings.parse(Field.EmojiDefer, "0")!!, 0.0)
        assertEquals(20.0, RankSettings.parse(Field.EmojiDefer, "20")!!, 0.0)
        assertNull(RankSettings.parse(Field.EmojiDefer, "21"))
        assertNull(RankSettings.parse(Field.EmojiDefer, "2.5"))
        assertEquals(20, Field.EmojiDefer.sliderProgress(20.0))
    }

    @Test
    fun `save writes all fields explicitly and round-trips including defaults`() {
        RankSettings.save(mapOf(Field.Stick to 0.8, Field.LongKeep to 2.0), dir)
        val text = dir.resolve(RankSettings.FILE).readText()
        assertTrue(text.contains("patch:\n  llm_rerank/unified/stick: 0.8\n"))
        assertTrue(text.contains("  llm_rerank/long_sentence_keep: 2\n"))
        assertTrue(text.contains("  llm_rerank/mixed_ambiguous: false\n"))
        assertEquals(0.8, RankSettings.load(dir)[Field.Stick]!!, 1e-9)
        RankSettings.save(mapOf(Field.Stick to 1.5), dir)
        val resetText = dir.resolve(RankSettings.FILE).readText()
        assertTrue(resetText.contains("  llm_rerank/unified/stick: 1.5\n"))
        assertEquals(1.5, RankSettings.load(dir)[Field.Stick]!!, 1e-9)
    }

    @Test
    fun `typo defaults on and toggles independently of fuzzy settings`() {
        RankSettings.saveFuzzy(mapOf(Field.FuzzyPenalty to 2.0, Field.NL to 1.0), dir)
        assertEquals(1.0, RankSettings.value(Field.Typo, RankSettings.load(dir)), 0.0)
        for (v in listOf(0.0, 1.0)) {
            RankSettings.save(RankSettings.load(dir) + (Field.Typo to v), dir)
            assertTrue(dir.resolve(RankSettings.FILE).readText().contains("  llm_rerank/typo: ${v != 0.0}\n"))
            assertEquals(v, RankSettings.load(dir)[Field.Typo]!!, 0.0)
            assertEquals(listOf("nl"), RankSettings.fuzzyPairs(RankSettings.load(dir)))
        }
    }

    @Test
    fun `lattice async defaults on and is written explicitly`() {
        assertEquals(1.0, RankSettings.value(Field.LatticeAsync, RankSettings.load(dir)), 0.0)
        RankSettings.save(mapOf(Field.Stick to 1.5), dir)
        assertTrue(dir.resolve(RankSettings.FILE).readText().contains("  llm_rerank/lattice_async: true\n"))
        RankSettings.save(mapOf(Field.LatticeAsync to 0.0), dir)
        assertTrue(dir.resolve(RankSettings.FILE).readText().contains("  llm_rerank/lattice_async: false\n"))
    }

    @Test
    fun `bool field defaults off and round-trips as true and false`() {
        assertEquals(0.0, RankSettings.value(Field.MixedAmbiguous, RankSettings.load(dir)), 0.0)
        RankSettings.save(mapOf(Field.MixedAmbiguous to 1.0), dir)
        val text = dir.resolve(RankSettings.FILE).readText()
        assertTrue(text.contains("  llm_rerank/mixed_ambiguous: true\n"))
        assertEquals(1.0, RankSettings.load(dir)[Field.MixedAmbiguous]!!, 0.0)
        RankSettings.save(mapOf(Field.MixedAmbiguous to 0.0), dir)
        val offText = dir.resolve(RankSettings.FILE).readText()
        assertTrue(offText.contains("  llm_rerank/mixed_ambiguous: false\n"))
        assertEquals(0.0, RankSettings.load(dir)[Field.MixedAmbiguous]!!, 0.0)
    }

    @Test
    fun `parse checks range and integer fields`() {
        assertEquals(0.0, RankSettings.parse(Field.Stick, "0")!!, 0.0)
        assertNull(RankSettings.parse(Field.Stick, "6"))
        assertNull(RankSettings.parse(Field.LongKeep, "1.5"))
        assertEquals(3.0, RankSettings.parse(Field.LongKeep, " 3 ")!!, 0.0)
        assertNull(RankSettings.parse(Field.LongKeep, "abc"))
        assertEquals("3", RankSettings.format(Field.LongKeep, 3.0))
        assertEquals("1.5", RankSettings.format(Field.Stick, 1.5))
    }

    @Test
    fun `sliders map discrete positions to the configured increments and limits`() {
        assertEquals(15, Field.Stick.sliderProgress(1.5))
        assertEquals(1.6, Field.Stick.sliderValue(16), 0.0)
        assertEquals(50, Field.Stick.sliderProgress(5.0))
        assertEquals(2, Field.LongKeep.sliderProgress(2.0))
        assertEquals(0.0, Field.LongKeep.sliderValue(0), 0.0)
        assertEquals(10.0, Field.LongKeep.sliderValue(10), 0.0)
    }
}
