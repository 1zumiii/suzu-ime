/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.content.Context
import android.text.SpannableString
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.view.View
import android.widget.TextView
import androidx.core.view.isVisible
import androidx.preference.Preference
import androidx.preference.PreferenceViewHolder
import com.google.android.material.button.MaterialButton
import com.osfans.trime.R
import com.osfans.trime.ui.common.themeColor

/** 右侧显示当前值和可选箭头的一行，如“同步配置　不同步 >”或“设备名称　ASUS Zenfone 10” */
internal class ValuePreference(
    ctx: Context,
    private var value: CharSequence,
    private val showChevron: Boolean = true,
) : Preference(ctx) {
    init {
        widgetLayoutResource = R.layout.preference_widget_value_chevron
    }

    fun updateValue(newValue: CharSequence) {
        if (value == newValue) return
        value = newValue
        notifyChanged()
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        (holder.findViewById(R.id.suzu_pref_value) as? TextView)?.text = value
        holder.findViewById(R.id.suzu_pref_chevron)?.isVisible = showChevron
    }
}

/** 右侧带按钮的一行，[prominent] 为 true 时用主色实心按钮突出首要操作 */
internal class ButtonPreference(
    ctx: Context,
    private var label: CharSequence,
    private var enabled: Boolean,
    prominent: Boolean = false,
    // 不能叫 onClick：会先认成 Preference 自己的空方法，点了没反应
    private val action: () -> Unit,
) : Preference(ctx) {
    init {
        widgetLayoutResource =
            if (prominent) R.layout.preference_widget_filled_button else R.layout.preference_widget_tonal_button
    }

    fun updateButton(
        newLabel: CharSequence,
        enabled: Boolean,
    ) {
        if (label == newLabel && this.enabled == enabled) return
        label = newLabel
        this.enabled = enabled
        notifyChanged()
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        (holder.findViewById(R.id.suzu_pref_button) as? MaterialButton)?.apply {
            text = label
            isEnabled = enabled
            setOnClickListener { action() }
        }
    }
}

/** 会删除内容的操作，用警示色 */
internal fun Context.danger(text: String): CharSequence {
    val color = themeColor(androidx.appcompat.R.attr.colorError)
    return SpannableString(text).apply { setSpan(ForegroundColorSpan(color), 0, text.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE) }
}

internal fun platformIcon(platform: String) =
    when (platform) {
        "android" -> "cellphone"
        "macos", "windows" -> "laptop"
        else -> "devices"
    }
