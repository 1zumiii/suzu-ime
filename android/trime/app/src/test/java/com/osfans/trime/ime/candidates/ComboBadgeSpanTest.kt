// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ime.candidates

import android.text.Spanned
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import com.osfans.trime.suzu.TrimeApplicationStartupShadow

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class ComboBadgeSpanTest {
    private fun spans(s: CharSequence) =
        (s as? Spanned)?.getSpans(0, s.length, ComboBadgeSpan::class.java)?.size ?: 0

    @Test
    fun `grammar and Suzu badges merge into one glyph`() {
        val s = ComboBadgeSpan.apply("❖ ◇")
        assertEquals(1, spans(s))
        val sp = s as Spanned
        val only = sp.getSpans(0, s.length, ComboBadgeSpan::class.java).single()
        assertEquals(0, sp.getSpanStart(only))
        assertEquals(s.length, sp.getSpanEnd(only))
        assertEquals(1, spans(ComboBadgeSpan.apply("❖◇")))
    }

    @Test
    fun `single badges stay plain text`() {
        assertEquals(0, spans(ComboBadgeSpan.apply("◇")))
        assertEquals(0, spans(ComboBadgeSpan.apply("❖")))
        assertTrue(ComboBadgeSpan.apply("◈") is String)
    }
}
