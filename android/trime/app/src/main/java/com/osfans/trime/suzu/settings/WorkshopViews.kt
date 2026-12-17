// SPDX-FileCopyrightText: 2026 1zumiii
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.settings

import android.content.Context
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.widget.TextViewCompat
import com.google.android.material.R as MR
import com.google.android.material.button.MaterialButton
import com.osfans.trime.R
import com.osfans.trime.ui.common.themeColor

internal class WorkshopViews(val ctx: Context) {
    fun dp(n: Int) = (ctx.resources.displayMetrics.density * n).toInt()
    fun column() = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }
    fun row() = LinearLayout(ctx).apply { gravity = Gravity.CENTER_VERTICAL }

    fun LinearLayout.flex(v: View) = addView(v, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))

    fun LinearLayout.place(v: View, gap: Int = 12) {
        addView(v, LinearLayout.LayoutParams(if (orientation == LinearLayout.VERTICAL) -1 else -2, WRAP_CONTENT).apply {
            if (this@place.orientation == LinearLayout.VERTICAL) topMargin = dp(gap) else marginStart = dp(gap)
        })
    }

    fun card(hero: Boolean = false) = column().apply {
        setPadding(dp(16), dp(12), dp(16), dp(12))
        background = GradientDrawable().apply {
            cornerRadius = ctx.resources.getDimension(R.dimen.settings_card_radius)
            setStroke(dp(1), ctx.themeColor(R.attr.suzuCardStroke))
            if (hero) {
                this.orientation = GradientDrawable.Orientation.TL_BR
                colors = intArrayOf(ctx.themeColor(MR.attr.colorPrimaryContainer), ctx.themeColor(R.attr.suzuCardColor))
            } else {
                setColor(ctx.themeColor(R.attr.suzuCardColor))
            }
        }
    }

    fun label(value: String, style: Int = MR.attr.textAppearanceBodyMedium, color: Int = MR.attr.colorOnSurfaceVariant) =
        TextView(ctx).apply {
            val attrs = ctx.obtainStyledAttributes(intArrayOf(style))
            TextViewCompat.setTextAppearance(this, attrs.getResourceId(0, 0))
            attrs.recycle()
            text = value
            setTextColor(ctx.themeColor(color))
        }

    fun title(value: String) = label(value, MR.attr.textAppearanceTitleMedium, MR.attr.colorOnSurface)

    fun button(value: String, style: Int = MR.attr.materialButtonTonalStyle, action: () -> Unit) =
        MaterialButton(ctx, null, style).apply {
            text = value
            isAllCaps = false
            minimumWidth = 0
            minWidth = 0
            setPadding(dp(14), 0, dp(14), 0)
            setOnClickListener { action() }
        }

    fun tile(block: Block) = title(block.label).apply {
        gravity = Gravity.CENTER
        val variable = block == Block.A || block == Block.B
        setTextColor(ctx.themeColor(if (variable) MR.attr.colorOnPrimaryContainer else MR.attr.colorOnSurface))
        background = GradientDrawable().apply {
            cornerRadius = dp(10).toFloat()
            setColor(ctx.themeColor(if (variable) MR.attr.colorPrimaryContainer else MR.attr.colorSurfaceContainerHigh))
        }
        setPadding(dp(10), dp(6), dp(10), dp(6))
        minimumWidth = dp(34)
    }
}
