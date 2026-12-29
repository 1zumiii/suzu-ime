/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main.settings

import androidx.lifecycle.lifecycleScope
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.suzu.kbd.android.AppColorRules
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.PreferenceDelegateFragment
import com.osfans.trime.ui.main.studio.KeyboardStudioActivity
import com.osfans.trime.util.startActivity

class KeyboardSettingsFragment : PreferenceDelegateFragment(AppPrefs.defaultInstance().keyboard) {
    private val rules by lazy { AppColorRules(requireContext().applicationContext) }
    private var fixedApps: Preference? = null

    override fun onResume() {
        super.onResume()
        refreshCount()
    }

    private fun refreshCount() {
        fixedApps?.summary = getString(R.string.fixed_apps_count, rules.packages().size)
    }

    private fun showFixedApps() {
        val apps = rules.packages().map { it to rules.label(it) }.sortedBy { it.second }
        val dialog = MaterialAlertDialogBuilder(requireContext()).setTitle(R.string.fixed_apps)
        if (apps.isEmpty()) {
            dialog.setMessage(R.string.fixed_apps_empty)
        } else {
            val rows = apps.map { (pkg, name) ->
                val tone = if (rules.dark(pkg) == true) R.string.color_mode_dark else R.string.color_mode_light
                "$name · ${getString(tone)}"
            }
            dialog.setItems(rows.toTypedArray()) { _, index ->
                val (pkg, name) = apps[index]
                val options = arrayOf(getString(R.string.fixed_apps_clear), getString(R.string.color_mode_light), getString(R.string.color_mode_dark))
                MaterialAlertDialogBuilder(requireContext())
                    .setTitle(name)
                    .setSingleChoiceItems(options, if (rules.dark(pkg) == true) 2 else 1) { choice, position ->
                        rules.set(pkg, listOf(null, false, true)[position])
                        refreshCount()
                        choice.dismiss()
                    }
                    .setNegativeButton(android.R.string.cancel, null)
                    .show()
            }
        }
        dialog.setPositiveButton(android.R.string.ok, null).show()
    }

    override fun headerPreference(screen: PreferenceScreen): Preference = KeyboardPreviewPreference(screen.context)

    override fun onPreferenceUiCreated(screen: PreferenceScreen) {
        val mode = AppPrefs.defaultInstance().advanced.preferenceDelegatesUi.first { it.key == AppPrefs.Advanced.UI_MODE }
        screen.findPreference<Preference>(AppPrefs.Keyboard.COLOR_MODE)?.parent?.addPreference(
            mode.createUi(screen.context).apply { order = -2 },
        )
        screen.findPreference<Preference>(AppPrefs.Keyboard.COLOR_MODE)?.parent?.addPreference(
            Preference(screen.context).apply {
                setTitle(R.string.keyboard_theme)
                setSummary(R.string.keyboard_theme_summary)
                isIconSpaceReserved = false
                isPersistent = false
                order = -1
                setOnPreferenceClickListener {
                    context.startActivity<KeyboardStudioActivity>()
                    true
                }
            },
        )
        screen.findPreference<Preference>(AppPrefs.Keyboard.FOLLOW_EDITOR_COLORS)?.let { follow ->
            fixedApps = Preference(screen.context).apply {
                setTitle(R.string.fixed_apps)
                isIconSpaceReserved = false
                order = follow.order
                isPersistent = false
                setOnPreferenceClickListener {
                    showFixedApps()
                    true
                }
            }.also { follow.parent?.addPreference(it) }
            refreshCount()
        }
        screen.findPreference<Preference>("custom_sound_effect_name")?.apply {
            setOnPreferenceClickListener {
                SoundEffectPickerDialog.show(viewLifecycleOwner.lifecycleScope, requireContext())
                true
            }
        }
    }
}
