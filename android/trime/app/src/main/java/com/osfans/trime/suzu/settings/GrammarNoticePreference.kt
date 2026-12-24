/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.widget.TextView
import androidx.core.graphics.ColorUtils
import androidx.preference.Preference
import androidx.preference.PreferenceViewHolder
import com.osfans.trime.R
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.themeColor

/** 已装万象语法模型时的黄色提示卡片：说明已无收益，由用户选择保留或移除 */
class GrammarNoticePreference(
    context: Context,
    private val onKeep: () -> Unit,
    private val onRemove: () -> Unit,
) : Preference(context),
    FullBleed {
    /** 大小与启用状态 */
    var state: CharSequence = ""
        set(value) {
            if (field != value) {
                field = value
                notifyChanged()
            }
        }

    init {
        layoutResource = R.layout.preference_grammar_notice
        isSelectable = false
        isPersistent = false
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val ctx = holder.itemView.context
        holder.findViewById(R.id.grammar_notice_card).background = GradientDrawable().apply {
            setColor(ColorUtils.blendARGB(ctx.themeColor(R.attr.suzuCardColor), ctx.getColor(R.color.yellow_800), 0.24f))
            cornerRadius = ctx.resources.getDimension(R.dimen.settings_card_radius)
        }
        (holder.findViewById(R.id.grammar_notice_state) as TextView).text = state
        holder.findViewById(R.id.grammar_notice_keep).setOnClickListener { onKeep() }
        holder.findViewById(R.id.grammar_notice_remove).setOnClickListener { onRemove() }
    }
}
