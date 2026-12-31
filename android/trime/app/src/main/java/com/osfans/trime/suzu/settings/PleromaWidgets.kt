/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.preference.Preference
import androidx.preference.PreferenceViewHolder
import com.google.android.material.R as MR
import com.osfans.trime.R
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.themeColor

private fun Context.dpx(v: Int) = (v * resources.displayMetrics.density).toInt()

private fun pill(color: Int, radius: Float, stroke: Int = 0, strokeColor: Int = 0) =
    GradientDrawable().apply {
        setColor(color)
        cornerRadius = radius
        if (stroke > 0) setStroke(stroke, strokeColor)
    }

/** 模型页最上面的推理模式切换：原初、交织、汇流，顺序同 [InferenceTier]。选中的一段高亮 */
class InferenceModePreference(
    context: Context,
    private val labels: List<CharSequence>,
    /** 各段带推理模式的图标；同一种切换用在别处时关掉 */
    private val tiers: Boolean = true,
    private val onPick: (Int) -> Unit,
) : Preference(context),
    FullBleed {
    var selected = 0

    fun update() = notifyChanged()

    init {
        layoutResource = R.layout.preference_full_bleed_frame
        isSelectable = false
        isPersistent = false
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val root = holder.itemView as? FrameLayout ?: return
        val ctx = root.context
        root.removeAllViews()
        root.clipChildren = false
        root.clipToPadding = false
        root.setPadding(ctx.dpx(16), ctx.dpx(8), ctx.dpx(16), ctx.dpx(8))
        root.addView(ctx.inferenceModeToggle(labels, selected, tiers, onPick),
                     FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ctx.inferenceToggleHeight(tiers)))
    }
}

/** 推理方式切换胶囊的高度；普通的分栏切换矮一些 */
fun Context.inferenceToggleHeight(capsule: Boolean = true) = dpx(if (capsule) 54 else 46)

/** 推理模式切换胶囊：模型页顶部和引导页共用，各段带 [InferenceTier] 的图标。[tiers] 为 false 时是普通的分栏切换 */
fun Context.inferenceModeToggle(labels: List<CharSequence>, selected: Int, tiers: Boolean = true, onPick: (Int) -> Unit): View {
    val ctx = this
    val density = ctx.resources.displayMetrics.density
    val h = ctx.inferenceToggleHeight(tiers)
    val radius = if (!tiers) ctx.dpx(11).toFloat() else h / 2f
    val pad = ctx.dpx(3)
    val row = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL
        clipChildren = false
        clipToPadding = false
        background = ToggleTrackDrawable(density, radius)
        setPadding(pad, pad, pad, pad)
    }
    labels.forEachIndexed { i, label ->
        val on = i == selected
        val tier = InferenceTier.entries.getOrNull(i).takeIf { tiers }
        val fg = when {
            on && tier == InferenceTier.HENOSIS -> 0xFF1D1730.toInt()
            on -> 0xFFFFFFFF.toInt()
            else -> ctx.themeColor(MR.attr.colorOnSurfaceVariant)
        }
        // 图标和文字一起居中：放进居中的横排里，不用 TextView 的复合图标（它会贴到按钮边上）
        val seg = LinearLayout(ctx).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            isClickable = true
            isFocusable = true
            contentDescription = label
            if (on) {
                background = when {
                    tier == null -> pill(ctx.themeColor(androidx.appcompat.R.attr.colorPrimary), radius - pad)
                    tier == InferenceTier.SINGLE -> pill(0x29FFFFFF, h / 2f)
                    else -> FusedToggleDrawable(density, henosis = tier == InferenceTier.HENOSIS)
                }
            } else {
                val ripple = 0x24DFD4FF
                background = RippleDrawable(
                    ColorStateList.valueOf(ripple),
                    null,
                    pill(0xFFFFFFFF.toInt(), if (radius < h / 2f) radius - pad else h / 2f),
                )
                setOnClickListener { onPick(i) }
            }
        }
        if (tier != null) {
            val sz = ctx.dpx(18)
            seg.addView(
                ImageView(ctx).apply {
                    setImageDrawable(tier.icon(fg, sz))
                    importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
                },
                LinearLayout.LayoutParams(sz, sz).apply { marginEnd = ctx.dpx(6) },
            )
        }
        seg.addView(
            TextView(ctx).apply {
                text = label
                maxLines = 1
                setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_TitleMedium)
                setTextColor(fg)
                importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            },
        )
        row.addView(seg, LinearLayout.LayoutParams(0, h - pad * 2, 1f))
    }
    return row
}

/** 分组下方的一行说明文字（不在卡片里） */
class FootnotePreference(
    context: Context,
) : Preference(context),
    FullBleed {
    init {
        layoutResource = R.layout.preference_full_bleed_frame
        isSelectable = false
        isPersistent = false
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val root = holder.itemView as? FrameLayout ?: return
        val ctx = root.context
        root.removeAllViews()
        root.addView(
            TextView(ctx).apply {
                text = summary
                setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_BodyMedium)
                setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                setPadding(ctx.dpx(28), ctx.dpx(8), ctx.dpx(28), ctx.dpx(4))
            },
        )
    }
}
