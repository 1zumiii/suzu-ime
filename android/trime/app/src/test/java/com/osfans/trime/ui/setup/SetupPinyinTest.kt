// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.setup

import android.app.Application
import android.view.ContextThemeWrapper
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.TextView
import androidx.appcompat.app.AlertDialog
import androidx.core.view.descendants
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.RankSettings
import com.osfans.trime.suzu.settings.ShuangpinPrefs
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config
import org.robolectric.shadows.ShadowDialog

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = Application::class, qualifiers = "zh-rCN-w320dp-h640dp-mdpi")
class SetupPinyinTest {
    private val scheme = ShuangpinPrefs.KEY
    private val nine = ShuangpinPrefs.KEY_T9
    private val meta = RankSettings.Meta(RankSettings.Type.Int, 0.0, 2.0, 1.0, 0.0)
    private val fields = listOf(
        RankSettings.Info(scheme, "", "", "", meta, listOf("全拼", "小鹤双拼", "自然码双拼")),
        RankSettings.Info(nine, "", "", "", meta),
    )
    private val cards = LinearLayout(ContextThemeWrapper(RuntimeEnvironment.getApplication(), R.style.Theme_TrimeAppTheme))
    private val values = mutableMapOf<String, Double>()
    private var deployments = 0
    private fun selected() = cards.descendants.filterIsInstance<RadioButton>().indexOfFirst { it.isChecked }
    private fun pickDouble(): AlertDialog {
        cards.getChildAt(1).performClick()
        return ShadowDialog.getLatestDialog() as AlertDialog
    }

    @Test fun twoLevelsAndOneDeploymentPerChange() {
        val writes = mutableListOf<Map<String, Double>>()
        SetupPinyin(cards, { deployments++ }, { fields }, { values }) {
            writes.add(it)
            values.putAll(it)
        }.render()
        assertEquals(3, cards.childCount)
        assertEquals(0, selected())
        cards.getChildAt(0).performClick()
        val dialog = pickDouble()
        assertEquals(2, dialog.listView.count)
        assertEquals("小鹤双拼", dialog.listView.getItemAtPosition(0))
        dialog.cancel()
        assertTrue(writes.isEmpty())
        pickDouble().listView.performItemClick(null, 1, 1L)
        assertEquals(1, selected())
        assertTrue(cards.descendants.filterIsInstance<TextView>().any { it.text == "自然码双拼" })
        cards.getChildAt(2).performClick()
        assertEquals(mapOf(nine to 1.0), writes.last())
        assertEquals(2, selected())
        cards.getChildAt(0).performClick()
        assertEquals(mapOf(scheme to 0.0, nine to 0.0), writes.last())
        val restored = pickDouble()
        assertEquals(1, restored.listView.checkedItemPosition)
        restored.cancel()
        assertEquals(3, writes.size)
        assertEquals(3, deployments)
    }

    @Test fun shapeCodeKeepsShuangpinChoice() {
        val code = RankSettings.Info(ShuangpinPrefs.KEY_CODE, "", "", "", meta.copy(max = 1.0), listOf("不用形码", "五笔 86"), values = listOf("", "wubi86"))
        val writes = mutableListOf<Map<String, Double>>()
        values[scheme] = 2.0
        SetupPinyin(cards, { deployments++ }, { fields + code }, { values }) {
            writes.add(it)
            values.putAll(it)
        }.render()
        assertEquals(4, cards.childCount)
        cards.getChildAt(2).performClick()
        (ShadowDialog.getLatestDialog() as AlertDialog).listView.performItemClick(null, 0, 0L)
        assertEquals(mapOf(code.key to 1.0), writes.last())
        assertEquals(2, selected())
        cards.getChildAt(3).performClick()
        assertEquals(mapOf(nine to 1.0), writes.last())
        cards.getChildAt(0).performClick()
        assertEquals(mapOf(scheme to 0.0, code.key to 0.0, nine to 0.0), writes.last())
        assertEquals(3, deployments)
    }

    @Test fun failedSaveKeepsSelectionAndOlderCoreOmitsNine() {
        values[scheme] = 2.0
        SetupPinyin(cards, { deployments++ }, { fields.take(1) }, { values }) { error("write failed") }.render()
        assertEquals(2, cards.childCount)
        cards.getChildAt(0).performClick()
        assertEquals(1, selected())
        assertEquals(0, deployments)
    }

    @Test fun retryRestoresSavedNineWithoutWriting() {
        var available = emptyList<RankSettings.Info>()
        values[scheme] = 1.0
        values[nine] = 1.0
        SetupPinyin(cards, { error("unexpected deploy") }, { available }, { values }) { error("unexpected write") }.render()
        assertEquals(1, cards.childCount)
        available = fields
        cards.getChildAt(0).performClick()
        assertEquals(2, selected())
        pickDouble().cancel()
        assertEquals(2, selected())
    }
}
