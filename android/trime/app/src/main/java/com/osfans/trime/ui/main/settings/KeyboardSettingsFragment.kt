/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main.settings

import androidx.lifecycle.lifecycleScope
import androidx.navigation.fragment.findNavController
import androidx.preference.Preference
import androidx.preference.PreferenceScreen
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.osfans.trime.R
import com.osfans.trime.suzu.kbd.android.AppColorRules
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.PreferenceDelegateFragment
import com.osfans.trime.ime.bar.ui.ToolbarKeys
import com.osfans.trime.ui.common.FoldPreference
import com.osfans.trime.ui.main.NavigationRoute
import com.osfans.trime.util.navigateWithAnim

class KeyboardSettingsFragment : PreferenceDelegateFragment(AppPrefs.defaultInstance().keyboard) {
    private val rules by lazy { AppColorRules(requireContext().applicationContext) }
    private val keyboard get() = AppPrefs.defaultInstance().keyboard
    private var fixedApps: Preference? = null
    private var toolbarKeys: Preference? = null

    private var colorFold: FoldPreference? = null
    private var colorRows: List<Preference> = emptyList()

    override fun onResume() {
        super.onResume()
        refreshCount()
        toolbarKeys?.summary = ToolbarKeys.load().filter { it.visible }.joinToString("、") { getString(it.key.title) }
            .ifEmpty { getString(R.string.toolbar_keys_none) }
        evaluateVisibility()
    }

    override fun onPreferencesEvaluated() = refreshColorRows()

    /** 用自定义主题时，深浅色的三项都用不上，收成一行；点开能看到置灰的各项 */
    private fun refreshColorRows() {
        val fold = colorFold ?: return
        val unused = keyboard.themeDecidesColors
        fold.isVisible = unused
        colorRows.forEach { it.isVisible = !unused || fold.expanded }
        refreshCount()
    }

    private fun refreshCount() {
        val follows = keyboard.colorMode.getValue() == AppPrefs.Keyboard.ColorMode.FOLLOW_SYSTEM
        fixedApps?.isEnabled = follows && !keyboard.themeDecidesColors
        fixedApps?.summary = if (follows) {
            getString(R.string.fixed_apps_count, rules.packages().size)
        } else {
            getString(R.string.follow_editor_colors_needs_follow_system)
        }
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

    override fun headerPreference(screen: PreferenceScreen): Preference {
        KeyboardPreviewView.syncLayout()
        return KeyboardPreviewPreference(screen.context)
    }

    override fun onPreferenceUiCreated(screen: PreferenceScreen) {
        colorFold = FoldPreference(screen.context, ::refreshColorRows).apply {
            setTitle(R.string.keyboard_light_dark)
            setSummary(R.string.default_colors_only)
            order = -1
        }.also { screen.findPreference<Preference>(AppPrefs.Keyboard.COLOR_MODE)?.parent?.addPreference(it) }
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
        }
        screen.findPreference<Preference>(AppPrefs.Keyboard.HIDE_INPUT_BAR)?.let { bar ->
            toolbarKeys = Preference(screen.context).apply {
                setTitle(R.string.toolbar_keys)
                isIconSpaceReserved = false
                order = bar.order
                isPersistent = false
                setOnPreferenceClickListener {
                    findNavController().navigateWithAnim(NavigationRoute.ToolbarKeys)
                    true
                }
            }.also { bar.parent?.addPreference(it) }
        }
        // 页面还没显示就收好，进来时不会看到收起的动画
        colorRows = listOfNotNull(
            screen.findPreference(AppPrefs.Keyboard.COLOR_MODE),
            screen.findPreference(AppPrefs.Keyboard.FOLLOW_EDITOR_COLORS),
            fixedApps,
        )
        refreshColorRows()
        screen.findPreference<Preference>("custom_sound_effect_name")?.apply {
            setOnPreferenceClickListener {
                SoundEffectPickerDialog.show(viewLifecycleOwner.lifecycleScope, requireContext())
                true
            }
        }
    }
}
