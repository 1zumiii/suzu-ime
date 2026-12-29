// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.common

import android.content.Context
import android.widget.ImageView
import androidx.preference.Preference
import androidx.preference.PreferenceViewHolder
import com.osfans.trime.R

/** 把暂时用不上的几项收成一行，点按展开或收起 */
class FoldPreference(
    context: Context,
    private val onToggle: () -> Unit,
) : Preference(context) {
    var expanded = false
        private set

    init {
        isPersistent = false
        isIconSpaceReserved = false
        widgetLayoutResource = R.layout.preference_widget_chevron
    }

    override fun onClick() {
        expanded = !expanded
        notifyChanged()
        onToggle()
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        (holder.findViewById(android.R.id.widget_frame) as? android.view.ViewGroup)?.getChildAt(0)?.let {
            (it as? ImageView)?.setImageResource(if (expanded) R.drawable.ic_baseline_expand_less_24 else R.drawable.ic_baseline_expand_more_24)
        }
    }
}
