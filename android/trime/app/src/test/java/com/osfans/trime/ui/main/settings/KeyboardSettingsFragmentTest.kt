// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.settings

import android.graphics.Color
import android.os.Looper
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.edit
import androidx.preference.Preference
import androidx.preference.PreferenceManager
import androidx.preference.SwitchPreferenceCompat
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Keyboard
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.BackgroundMode
import com.osfans.trime.data.prefs.AppPrefs.Keyboard.ColorMode
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.suzu.TrimeApplicationStartupShadow
import com.osfans.trime.ui.common.FoldPreference
import com.osfans.trime.util.appContext
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import androidx.fragment.app.Fragment
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/** 外观设置页：跟随系统的开关，以及用自定义主题时收起深浅色的几项 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34], instrumentedPackages = ["com.osfans.trime"], shadows = [TrimeApplicationStartupShadow::class])
class KeyboardSettingsFragmentTest {
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)
    private val keyboard get() = AppPrefs.defaultInstance().keyboard

    @Before
    fun setUp() {
        clear()
        AppPrefs.initDefault(prefs)
    }

    @After
    fun clear() = prefs.edit(commit = true) { clear() }

    private fun idle() = shadowOf(Looper.getMainLooper()).idle()

    private fun <T : Fragment> open(page: T): T {
        val activity = Robolectric.buildActivity(AppCompatActivity::class.java).apply { get().setTheme(R.style.Theme_TrimeAppTheme) }.setup().get()
        activity.supportFragmentManager.beginTransaction().add(android.R.id.content, page).commitNow()
        idle()
        return page
    }

    @Test
    fun `每一项设置都在首页或某个二级页面里，且只出现一次`() {
        val pages = listOf(
            KeyboardSettingsFragment(), CandidateSettingsFragment(), KeyDisplaySettingsFragment(),
            SoundSettingsFragment(), GestureSettingsFragment(), ShortcutSettingsFragment(),
        ).map { open(it) }
        keyboard.preferenceDelegatesUi.forEach { ui ->
            assertEquals(ui.key, 1, pages.count { it.findPreference<Preference>(ui.key) != null })
        }
    }

    @Test
    fun `自定义主题下收成一行，回到默认配色又铺开`() {
        val activity = Robolectric.buildActivity(AppCompatActivity::class.java).apply { get().setTheme(R.style.Theme_TrimeAppTheme) }.setup().get()
        val page = KeyboardSettingsFragment()
        activity.supportFragmentManager.beginTransaction().add(android.R.id.content, page).commitNow()
        idle()
        val follow = page.findPreference<SwitchPreferenceCompat>(Keyboard.COLOR_MODE)!!
        val app = page.findPreference<Preference>(Keyboard.FOLLOW_EDITOR_COLORS)!!
        val group = follow.parent!!
        val fold = (0 until group.preferenceCount).map(group::getPreference).filterIsInstance<FoldPreference>().single()
        assertFalse(fold.isVisible)
        assertTrue(follow.isVisible && follow.isEnabled && follow.isChecked && app.isEnabled)

        follow.performClick()
        idle()
        assertEquals(ColorMode.LIGHT, keyboard.colorMode.getValue())
        assertEquals(activity.getString(R.string.color_mode_fixed_light), follow.summary)
        assertFalse(app.isEnabled)
        follow.performClick()
        idle()
        assertEquals(ColorMode.FOLLOW_SYSTEM, keyboard.colorMode.getValue())
        assertTrue(app.isEnabled)

        KeyboardStyle(background = BackgroundMode.COLOR, backColor = Color.BLACK).save(keyboard)
        idle()
        assertTrue(fold.isVisible)
        assertFalse(follow.isVisible || app.isVisible)
        fold.performClick()
        assertTrue(follow.isVisible && app.isVisible)
        assertFalse(follow.isEnabled || app.isEnabled)

        KeyboardStyle().save(keyboard)
        idle()
        assertFalse(fold.isVisible)
        assertTrue(follow.isVisible && follow.isEnabled && app.isEnabled)
    }
}
