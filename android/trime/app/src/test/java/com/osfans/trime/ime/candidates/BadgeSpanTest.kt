// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.candidates

import android.text.Spanned
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import com.osfans.trime.suzu.TrimeApplicationStartupShadow

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class BadgeSpanTest {
    private fun spans(s: CharSequence) =
        (s as? Spanned)?.getSpans(0, s.length, BadgeSpan::class.java)?.size ?: 0

    @Test
    fun `grammar and Suzu badges merge into one glyph`() {
        val s = BadgeSpan.apply("❖ ◇")
        assertEquals(1, spans(s))
        val sp = s as Spanned
        val only = sp.getSpans(0, s.length, BadgeSpan::class.java).single()
        assertTrue(only.combo)
        assertEquals(0, sp.getSpanStart(only))
        assertEquals(s.length, sp.getSpanEnd(only))
        assertEquals(1, spans(BadgeSpan.apply("❖◇")))
    }

    @Test
    fun `the model badge is drawn, the grammar badge stays plain text`() {
        for (text in listOf("◇", "◈", "mi gao◇")) {
            val s = BadgeSpan.apply(text) as Spanned
            val span = s.getSpans(0, s.length, BadgeSpan::class.java).single()
            assertFalse(span.combo)
            assertEquals(s.length - 1, s.getSpanStart(span))
        }
        assertTrue(BadgeSpan.apply("❖") is String)
        assertTrue(BadgeSpan.apply("ni hao") is String)
    }
}
