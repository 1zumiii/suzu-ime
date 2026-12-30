/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.view.LayoutInflater
import android.view.View
import android.widget.FrameLayout
import androidx.appcompat.app.AppCompatActivity
import androidx.preference.PreferenceViewHolder
import com.osfans.trime.R
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/** 同步页上带按钮的一行：点按钮要真的执行 */
@RunWith(RobolectricTestRunner::class)
@Config(application = android.app.Application::class, sdk = [34])
class ButtonPreferenceTest {
    @Test
    fun `点按钮执行操作，停用时不执行`() {
        val ctx = Robolectric.buildActivity(AppCompatActivity::class.java).apply { get().setTheme(R.style.Theme_TrimeAppTheme) }.setup().get()
        var clicks = 0
        val row = ButtonPreference(ctx, "开启", true) { clicks++ }
        val view = FrameLayout(ctx).also { LayoutInflater.from(ctx).inflate(R.layout.preference_widget_tonal_button, it) }
        val holder = PreferenceViewHolder.createInstanceForTests(view)
        val button = view.findViewById<View>(R.id.suzu_pref_button)
        row.onBindViewHolder(holder)
        button.performClick()
        assertEquals(1, clicks)
        row.updateButton("开启", false)
        row.onBindViewHolder(holder)
        assertEquals(false, button.isEnabled)
    }
}
