// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import android.app.Application
import android.view.ContextThemeWrapper
import android.view.View
import android.widget.TextView
import androidx.core.view.descendants
import com.google.android.material.chip.Chip
import com.google.android.material.textfield.TextInputEditText
import com.osfans.trime.R
import com.osfans.trime.suzu.settings.FormulaYamlCodec.Rule
import com.osfans.trime.suzu.settings.FormulaYamlCodec.RuleKind
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], application = Application::class, qualifiers = "zh-rCN-w320dp-h640dp-mdpi")
class FormulaEditorTest {
    @Test
    fun previewStartsWithFormulaAndFollowsInput() {
        for (theme in listOf(R.style.Theme_TrimeAppTheme, R.style.Theme_TrimeAppTheme_Pleroma)) {
            val ui = WorkshopViews(ContextThemeWrapper(RuntimeEnvironment.getApplication(), theme))
            val draft = FormulaDraft(Rule("test", RuleKind.INVERSE, inverse = "AABB"))
            val form = FormulaEditor(ui, draft).content()
            form.measure(View.MeasureSpec.makeMeasureSpec(288, View.MeasureSpec.EXACTLY), View.MeasureSpec.UNSPECIFIED)
            form.layout(0, 0, form.measuredWidth, form.measuredHeight)
            val labels = form.descendants.filterIsInstance<TextView>()
            val fields = labels.filterIsInstance<TextInputEditText>().toList()
            assertEquals(2, fields.size)
            assertTrue(fields.all { it.text.isNullOrEmpty() })
            assertTrue(labels.any { it !is Chip && it.text.toString() == "AABB" })
            assertTrue(labels.filterIsInstance<Chip>().all { it.width > 0 && it.right <= (it.parent as View).width })
            fields.last().setText("甲乙")
            assertTrue(labels.any { it.text.endsWith("甲甲乙乙") })
            labels.filterIsInstance<Chip>().first { it.text.toString() == "A不AB" }.performClick()
            assertTrue(labels.any { it.text.endsWith("甲不甲乙") })
            val block = labels.filterIsInstance<Chip>().first { it.text.toString() == "不" }
            assertTrue(block.closeIcon != null && block.performCloseIconClick())
            assertEquals("甲甲乙", draft.blocks.preview("甲乙"))
        }
    }
}
