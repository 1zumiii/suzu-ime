/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main

import android.os.Bundle
import androidx.annotation.StringRes
import androidx.fragment.app.activityViewModels
import androidx.navigation.fragment.findNavController
import androidx.preference.Preference
import androidx.preference.PreferenceGroup
import com.osfans.trime.R
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.PaddingPreferenceFragment
import com.osfans.trime.ui.common.mdiIcon
import com.osfans.trime.util.addCategory
import com.osfans.trime.util.addPreference
import com.osfans.trime.util.navigateWithAnim

class MainFragment : PaddingPreferenceFragment() {
    private val viewModel: MainViewModel by activityViewModels()

    override fun onStart() {
        super.onStart()
        viewModel.enableTopOptionsMenu()
    }

    override fun onStop() {
        viewModel.disableTopOptionsMenu()
        super.onStop()
    }

    private fun PreferenceGroup.addDestinationPreference(
        @StringRes title: Int,
        icon: String,
        route: NavigationRoute,
    ) {
        addPreference(title) {
            findNavController().navigateWithAnim(route)
        }
        getPreference(preferenceCount - 1).mdiIcon(icon)
    }

    override fun onCreatePreferences(
        savedInstanceState: Bundle?,
        rootKey: String?,
    ) {
        val ctx = requireContext()
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).apply {
            addPreference(
                object : Preference(ctx), FullBleed {}.apply {
                    layoutResource = R.layout.preference_app_header
                    title = getString(R.string.trime_app_name)
                    summary = getString(R.string.trime_app_slogan)
                    isSelectable = false
                },
            )
            addCategory(R.string.main_section_input) {
                addDestinationPreference(R.string.virtual_keyboard, "palette_outline", NavigationRoute.VirtualKeyboard)
                addDestinationPreference(R.string.general, "keyboard_outline", NavigationRoute.General)
                addDestinationPreference(R.string.clipboard, "clipboard_text_outline", NavigationRoute.Clipboard)
                addDestinationPreference(R.string.suzu_personal_words, "playlist_plus", NavigationRoute.PersonalWords)
                addDestinationPreference(R.string.suzu_formula_workshop, "auto_fix", NavigationRoute.FormulaWorkshop)
                addDestinationPreference(R.string.dict_packs, "bookshelf", NavigationRoute.DictPacks)
            }
            addCategory(R.string.main_section_ai) {
                addDestinationPreference(R.string.suzu_features, "robot_outline", NavigationRoute.Features)
                addDestinationPreference(R.string.models, "chip", NavigationRoute.Models)
            }
            addCategory(R.string.main_section_maintenance) {
                addDestinationPreference(R.string.suzu_sync, "sync", NavigationRoute.Sync)
                addDestinationPreference(R.string.advanced, "cog_outline", NavigationRoute.Advanced)
            }
        }
    }
}
