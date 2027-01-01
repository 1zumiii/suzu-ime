/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.os.Bundle
import com.osfans.trime.ui.common.PaddingPreferenceFragment

class InputToolsFragment : PaddingPreferenceFragment() {
    private var tools: InputTools? = null

    override fun onCreatePreferences(savedInstanceState: Bundle?, rootKey: String?) {
        val ctx = requireContext()
        preferenceScreen = preferenceManager.createPreferenceScreen(ctx).also { screen ->
            tools = InputTools(ctx).also { it.addTo(screen) }
        }
    }

    override fun onResume() {
        super.onResume()
        tools?.refresh()
    }
}
