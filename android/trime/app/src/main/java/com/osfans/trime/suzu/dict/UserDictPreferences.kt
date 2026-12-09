/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.dict

import android.content.Context
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.widget.TextViewCompat
import androidx.preference.Preference
import androidx.preference.PreferenceCategory
import androidx.preference.PreferenceViewHolder
import com.google.android.material.R as MR
import com.google.android.material.button.MaterialButton
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.osfans.trime.R
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.badge
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor

/** 分组标题：标题后可跟小标签（如“实验性”），右侧可放一个文字按钮（如“导入”） */
internal class ActionCategory(context: Context) : PreferenceCategory(context) {
    var badgeText: CharSequence? = null
    var actionText: CharSequence? = null
    var actionIcon: String? = null
    var actionEnabled = true
    var onAction: (() -> Unit)? = null

    init {
        layoutResource = R.layout.preference_category_action
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        holder.isDividerAllowedAbove = false
        holder.isDividerAllowedBelow = false
        (holder.findViewById(R.id.category_badge) as? FrameLayout)?.apply {
            removeAllViews()
            badgeText?.let { addView(context.badge(it)) }
        }
        (holder.findViewById(R.id.category_action) as? MaterialButton)?.apply {
            val label = actionText
            visibility = if (label != null) View.VISIBLE else View.GONE
            text = label
            icon = actionIcon?.let { context.mdi(it, context.themeColor(androidx.appcompat.R.attr.colorPrimary), 18) }
            isEnabled = actionEnabled
            setOnClickListener { onAction?.invoke() }
        }
    }
}

/** 分组里没有内容时的空状态卡片：居中图标、标题、说明和主按钮 */
internal class EmptyStatePreference(context: Context) : Preference(context) {
    var iconName = "bookshelf"
    var actionText: CharSequence = ""
    var actionEnabled = true
    var onAction: (() -> Unit)? = null

    init {
        layoutResource = R.layout.preference_udict_empty
        isSelectable = false
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val ctx = holder.itemView.context
        (holder.findViewById(android.R.id.icon) as? ImageView)?.apply {
            visibility = View.VISIBLE
            setImageDrawable(ctx.mdi(iconName, ctx.themeColor(MR.attr.colorOnSurfaceVariant), 40))
        }
        (holder.findViewById(R.id.empty_action) as? MaterialButton)?.apply {
            text = actionText
            icon = ctx.mdi("plus", ctx.themeColor(MR.attr.colorOnPrimary), 18)
            isEnabled = actionEnabled
            setOnClickListener { onAction?.invoke() }
        }
    }
}

/**
 * 分组卡片下方的状态，不是设置项：编译中显示进度条；出错用错误色，可关闭；平时是一行浅色小字。
 */
internal class DictStatusPreference(context: Context) : Preference(context), FullBleed {
    enum class Kind { PROGRESS, ERROR, INFO }

    var kind = Kind.INFO
    var heading: CharSequence = ""
    var detail: CharSequence? = null
    var onDismiss: (() -> Unit)? = null

    init {
        layoutResource = R.layout.preference_empty_frame
        isSelectable = false
    }

    private fun Context.dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun Context.label(s: CharSequence, appearance: Int, color: Int) = TextView(this).apply {
        text = s
        val tv = TypedValue()
        if (theme.resolveAttribute(appearance, tv, true)) TextViewCompat.setTextAppearance(this, tv.resourceId)
        setTextColor(color)
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val frame = holder.itemView as? FrameLayout ?: return
        val ctx = frame.context
        frame.removeAllViews()
        val error = ctx.themeColor(androidx.appcompat.R.attr.colorError)
        val variant = ctx.themeColor(MR.attr.colorOnSurfaceVariant)
        val row = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(ctx.dp(32), ctx.dp(10), ctx.dp(16), ctx.dp(4))
        }
        val texts = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL }
        when (kind) {
            Kind.PROGRESS -> {
                texts.addView(ctx.label(heading, MR.attr.textAppearanceBodyMedium, ctx.themeColor(MR.attr.colorOnSurface)))
                texts.addView(
                    LinearProgressIndicator(ctx).apply { isIndeterminate = true },
                    LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = ctx.dp(8) },
                )
            }
            Kind.ERROR -> {
                row.gravity = Gravity.TOP
                row.addView(
                    ImageView(ctx).apply { setImageDrawable(ctx.mdi("alert_circle_outline", error, 20)) },
                    LinearLayout.LayoutParams(ctx.dp(20), ctx.dp(20)).apply {
                        marginEnd = ctx.dp(12)
                        topMargin = ctx.dp(2)
                    },
                )
                texts.addView(ctx.label(heading, MR.attr.textAppearanceTitleSmall, error))
                detail?.let { texts.addView(ctx.label(it, MR.attr.textAppearanceBodyMedium, variant)) }
            }
            Kind.INFO -> texts.addView(ctx.label(heading, MR.attr.textAppearanceBodySmall, variant))
        }
        row.addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        if (kind == Kind.ERROR && onDismiss != null) {
            row.addView(
                ImageButton(ctx).apply {
                    setImageDrawable(ctx.mdi("close", variant, 20))
                    val tv = TypedValue()
                    ctx.theme.resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, tv, true)
                    setBackgroundResource(tv.resourceId)
                    contentDescription = ctx.getString(R.string.suzu_udict_dismiss)
                    setOnClickListener { onDismiss?.invoke() }
                },
                LinearLayout.LayoutParams(ctx.dp(40), ctx.dp(40)),
            )
        }
        frame.addView(row, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
    }
}
