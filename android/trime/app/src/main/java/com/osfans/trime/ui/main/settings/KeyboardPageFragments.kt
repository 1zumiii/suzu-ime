/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main.settings

import androidx.lifecycle.lifecycleScope
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.KeyboardPage
import com.osfans.trime.data.prefs.PreferenceDelegateFragment

/** 外观与键盘的二级页面，每页有哪些项见 [KeyboardPage] */
abstract class KeyboardPageFragment(override val page: KeyboardPage) :
    PreferenceDelegateFragment(AppPrefs.defaultInstance().keyboard)

class CandidateSettingsFragment : KeyboardPageFragment(KeyboardPage.CANDIDATES)

class KeyDisplaySettingsFragment : KeyboardPageFragment(KeyboardPage.KEYS)

class SoundSettingsFragment : KeyboardPageFragment(KeyboardPage.SOUND) {
    override fun onPreferenceUiCreated(screen: PreferenceScreen) {
        screen.findPreference<Preference>(AppPrefs.Keyboard.CUSTOM_SOUND_EFFECT)?.setOnPreferenceClickListener {
            SoundEffectPickerDialog.show(viewLifecycleOwner.lifecycleScope, requireContext())
            true
        }
    }
}

class GestureSettingsFragment : KeyboardPageFragment(KeyboardPage.GESTURES)

class ShortcutSettingsFragment : KeyboardPageFragment(KeyboardPage.SHORTCUTS)
