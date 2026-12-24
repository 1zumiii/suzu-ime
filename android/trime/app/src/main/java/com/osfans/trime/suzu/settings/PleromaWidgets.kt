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
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.osfans.trime.R
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor

private fun Context.dpx(v: Int) = (v * resources.displayMetrics.density).toInt()

private fun pill(color: Int, radius: Float, stroke: Int = 0, strokeColor: Int = 0) =
    GradientDrawable().apply {
        setColor(color)
        cornerRadius = radius
        if (stroke > 0) setStroke(stroke, strokeColor)
    }

/** 模型页最上面的推理方式切换：单模型推理 / 组合推理。选中的一段高亮 */
class InferenceModePreference(
    context: Context,
    private val labels: List<CharSequence>,
    /** 第二段带交叠圆环标识；同一种切换用在别处时关掉 */
    private val fusedIcon: Boolean = true,
    private val onPick: (Int) -> Unit,
) : Preference(context),
    FullBleed {
    var selected = 0

    fun update() = notifyChanged()

    companion object {
        /** 第二段是组合推理，带交叠圆环标识 */
        const val FUSED = 1
    }

    init {
        layoutResource = R.layout.preference_full_bleed_frame
        isSelectable = false
        isPersistent = false
    }

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val root = holder.itemView as? FrameLayout ?: return
        val ctx = root.context
        val pleroma = PleromaTheme.active()
        root.removeAllViews()
        root.clipChildren = !pleroma
        root.clipToPadding = !pleroma
        root.setPadding(ctx.dpx(16), ctx.dpx(8), ctx.dpx(16), ctx.dpx(8))
        root.addView(ctx.inferenceModeToggle(labels, selected, fusedIcon, onPick),
                     FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ctx.inferenceToggleHeight(fusedIcon)))
    }
}

/** 推理方式切换胶囊的高度；普通的分栏切换矮一些 */
fun Context.inferenceToggleHeight(capsule: Boolean = true) = dpx(if (capsule) 54 else 46)

/** 推理方式切换胶囊：模型页顶部和引导页共用，第二段是组合推理，带交叠圆环标识。[fusedIcon] 为 false 时是普通的分栏切换 */
fun Context.inferenceModeToggle(labels: List<CharSequence>, selected: Int, fusedIcon: Boolean = true, onPick: (Int) -> Unit): View {
    val ctx = this
    val density = ctx.resources.displayMetrics.density
    val pleroma = PleromaTheme.active()
    val h = ctx.inferenceToggleHeight(fusedIcon)
    val radius = if (pleroma && !fusedIcon) ctx.dpx(11).toFloat() else h / 2f
    val pad = if (pleroma) ctx.dpx(3) else ctx.dpx(4)
    val row = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL
        clipChildren = !pleroma
        clipToPadding = !pleroma
        background = if (pleroma) {
            ToggleTrackDrawable(density, radius)
        } else {
            pill(ctx.themeColor(R.attr.suzuCardColor), h / 2f)
        }
        setPadding(pad, pad, pad, pad)
    }
    labels.forEachIndexed { i, label ->
        val on = i == selected
        val fg = if (pleroma) {
            if (on) 0xFFFFFFFF.toInt() else ctx.themeColor(MR.attr.colorOnSurfaceVariant)
        } else {
            ctx.themeColor(if (on) MR.attr.colorOnPrimaryContainer else MR.attr.colorOnSurfaceVariant)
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
                    !pleroma -> pill(ctx.themeColor(MR.attr.colorPrimaryContainer), h / 2f)
                    !fusedIcon -> pill(ctx.themeColor(androidx.appcompat.R.attr.colorPrimary), radius - pad)
                    i == InferenceModePreference.FUSED -> FusedToggleDrawable(density)
                    else -> pill(0x29FFFFFF, h / 2f)
                }
            } else {
                val ripple = if (pleroma) 0x24DFD4FF else ctx.themeColor(android.R.attr.colorControlHighlight)
                background = RippleDrawable(
                    ColorStateList.valueOf(ripple),
                    null,
                    pill(0xFFFFFFFF.toInt(), if (radius < h / 2f) radius - pad else h / 2f),
                )
                setOnClickListener { onPick(i) }
            }
        }
        if (fusedIcon && i == InferenceModePreference.FUSED) {
            val sz = ctx.dpx(22)
            seg.addView(
                ImageView(ctx).apply {
                    setImageDrawable(SyzygyIconDrawable(fg, sz))
                    importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
                },
                LinearLayout.LayoutParams(sz, sz).apply { marginEnd = ctx.dpx(8) },
            )
        }
        seg.addView(
            TextView(ctx).apply {
                text = label
                setTextAppearance(com.google.android.material.R.style.TextAppearance_Material3_TitleMedium)
                setTextColor(fg)
                importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
            },
        )
        row.addView(seg, LinearLayout.LayoutParams(0, h - pad * 2, 1f))
    }
    return row
}

/** Syzygy 模式下模型页顶部的大卡片：组合名、两个模型的权重条和“选择组合预设”入口 */
class PleromaCardPreference(
    context: Context,
    private val onCardClick: () -> Unit,
) : Preference(context),
    FullBleed {
    var label: CharSequence = ""
    var name: CharSequence = ""
    var status: CharSequence? = null
    var left: CharSequence = ""
    var right: CharSequence = ""
    var weightA = 50
    var action: CharSequence = ""

    init {
        layoutResource = R.layout.preference_pleroma_card
        isSelectable = false
        isPersistent = false
    }

    fun update() = notifyChanged()

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val ctx = holder.itemView.context
        val fg = ctx.getColor(R.color.pleroma_onPrimaryContainer)
        val density = ctx.resources.displayMetrics.density
        val radius = ctx.resources.getDimension(R.dimen.settings_card_radius)
        val card = holder.findViewById(R.id.pleroma_card)
        val art = PleromaCardDrawable(
            start = ctx.getColor(R.color.pleroma_cardStart),
            end = ctx.getColor(R.color.pleroma_cardEnd),
            stroke = ctx.getColor(R.color.pleroma_cardStroke),
            ring = ctx.getColor(R.color.pleroma_primary),
            gold = ctx.getColor(R.color.pleroma_gold),
            radius = radius,
            density = density,
        )
        card.background = RippleDrawable(
            ColorStateList.valueOf(ctx.themeColor(android.R.attr.colorControlHighlight)),
            art,
            pill(0xFF000000.toInt(), radius),
        )
        card.setOnClickListener { onCardClick() }
        (holder.findViewById(R.id.pleroma_card_icon) as ImageView).setImageDrawable(SyzygyIconDrawable(fg, ctx.dpx(32)))
        (holder.findViewById(R.id.pleroma_card_label) as TextView).text = label
        (holder.findViewById(R.id.pleroma_card_name) as TextView).text = name
        (holder.findViewById(R.id.pleroma_card_status) as TextView).apply {
            text = status
            visibility = if (status.isNullOrEmpty()) View.GONE else View.VISIBLE
        }
        (holder.findViewById(R.id.pleroma_card_left) as TextView).text = left
        (holder.findViewById(R.id.pleroma_card_right) as TextView).text = right
        (holder.findViewById(R.id.pleroma_card_weight) as LinearProgressIndicator).apply {
            setIndicatorColor(ctx.getColor(R.color.pleroma_primary))
            trackColor = ctx.getColor(R.color.pleroma_track)
            progress = weightA
        }
        (holder.findViewById(R.id.pleroma_card_action) as TextView).apply {
            text = action
            setCompoundDrawablesRelativeWithIntrinsicBounds(null, null, ctx.mdi("chevron_right", fg, 20), null)
        }
    }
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
