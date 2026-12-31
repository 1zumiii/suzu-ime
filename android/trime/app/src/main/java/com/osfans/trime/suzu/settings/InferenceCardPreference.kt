/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.TextView
import androidx.core.view.children
import androidx.core.view.isVisible
import androidx.preference.Preference
import androidx.preference.PreferenceViewHolder
import com.google.android.material.progressindicator.LinearProgressIndicator
import com.osfans.trime.R
import com.osfans.trime.ui.common.FullBleed
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor

/** 模型页顶部的大卡片：模式标识、模型或组合名、权重条、选择入口，汇流再加 Ennoia 的状态。整张卡片可点 */
class InferenceCardPreference(
    context: Context,
    private val tier: InferenceTier,
    private val onCardClick: () -> Unit,
) : Preference(context),
    FullBleed {
    /** 组合的权重：两端文字和模型 A 的百分比 */
    class Weights(val left: CharSequence, val right: CharSequence, val a: Int)

    /** Ennoia 的状态和文件大小；[active] 表示已经加载 */
    class Ennoia(val state: CharSequence, val size: CharSequence, val active: Boolean)

    /** 缺模型时盖住卡片的蒙版；[percent] 不为空表示正在下载，按钮变成停止。[otherPresets] 为真时可以改选别的组合 */
    class Mask(
        val title: CharSequence,
        val size: CharSequence,
        val percent: Int?,
        val enabled: Boolean,
        val otherPresets: Boolean,
        val onClick: () -> Unit,
    )

    var name: CharSequence = ""

    /** 需要用户留意的状态（下载中、失败、缺模型），有就代替模式说明 */
    var status: CharSequence? = null
    var action: CharSequence = ""
    var percent: Int? = null
    var weights: Weights? = null
    var ennoia: Ennoia? = null
    var mask: Mask? = null

    init {
        layoutResource = R.layout.preference_inference_card
        isSelectable = false
        isPersistent = false
    }

    fun update() = notifyChanged()

    override fun onBindViewHolder(holder: PreferenceViewHolder) {
        super.onBindViewHolder(holder)
        val ctx = holder.itemView.context
        val density = ctx.resources.displayMetrics.density
        val radius = ctx.resources.getDimension(R.dimen.settings_card_radius)
        val henosis = tier == InferenceTier.HENOSIS

        fun text(id: Int) = holder.findViewById(id) as TextView

        holder.findViewById(R.id.inference_card).apply {
            background = RippleDrawable(
                ColorStateList.valueOf(ctx.themeColor(android.R.attr.colorControlHighlight)),
                if (tier == InferenceTier.SYZYGY) syzygyArt(ctx, radius, density) else InferenceSceneDrawable(tier, radius, density),
                GradientDrawable().apply {
                    setColor(0xFF000000.toInt())
                    cornerRadius = radius
                },
            )
            setOnClickListener { onCardClick() }
        }
        text(R.id.inference_card_label).apply {
            text = ctx.getString(
                when (tier) {
                    InferenceTier.SINGLE -> R.string.suzu_arche_label
                    InferenceTier.SYZYGY -> R.string.suzu_syzygy_label
                    InferenceTier.HENOSIS -> R.string.suzu_henosis_label
                },
            )
            setTextColor(tier.accent)
            setCompoundDrawablesRelativeWithIntrinsicBounds(tier.icon(tier.accent, (18 * density).toInt()), null, null, null)
        }
        text(R.id.inference_card_name).text = name
        text(R.id.inference_card_tag).apply {
            isVisible = henosis
            setText(R.string.suzu_henosis_tag)
            setTextColor(InferenceTier.GOLD)
            background = chip(0x24F5CF87, 0x4DF5CF87, density)
        }
        text(R.id.inference_card_text).text = status ?: ctx.getString(
            when (tier) {
                InferenceTier.SINGLE -> R.string.suzu_arche_text
                InferenceTier.SYZYGY -> R.string.suzu_syzygy_text
                InferenceTier.HENOSIS -> R.string.suzu_henosis_text
            },
        )
        (holder.findViewById(R.id.inference_card_progress) as LinearProgressIndicator).apply {
            isVisible = percent != null
            progress = percent ?: 0
        }
        holder.findViewById(R.id.inference_card_weights).isVisible = weights != null
        weights?.let { w ->
            text(R.id.inference_card_left).text = w.left
            text(R.id.inference_card_right).text = w.right
            text(R.id.inference_card_join).apply {
                isVisible = henosis
                setTextColor(InferenceTier.GOLD)
            }
            holder.findViewById(R.id.inference_card_bar).background = WeightBarDrawable(w.a, henosis, density)
        }
        text(R.id.inference_card_action).apply {
            text = action
            setCompoundDrawablesRelativeWithIntrinsicBounds(
                null, null, ctx.mdi("chevron_right", ctx.getColor(R.color.pleroma_onPrimaryContainer), 20), null,
            )
        }
        holder.findViewById(R.id.inference_card_ennoia).isVisible = ennoia != null
        ennoia?.let { e ->
            text(R.id.inference_card_ennoia_state).apply {
                text = e.state
                setTextColor(InferenceTier.GOLD)
                background = chip(if (e.active) 0x24F5CF87 else 0, 0x66F5CF87, density)
                val dot = GradientDrawable().apply {
                    shape = GradientDrawable.OVAL
                    setColor(InferenceTier.GOLD)
                    alpha = if (e.active) 255 else 130
                    val size = (6 * density).toInt()
                    setSize(size, size)
                }
                compoundDrawablePadding = (6 * density).toInt()
                setCompoundDrawablesRelativeWithIntrinsicBounds(dot, null, null, null)
            }
            text(R.id.inference_card_ennoia_size).text = e.size
        }
        bindMask(holder, radius, density)
    }

    private fun bindMask(holder: PreferenceViewHolder, radius: Float, density: Float) {
        val ctx = holder.itemView.context
        val m = mask
        // 下面的内容压暗，读屏时跳过
        (holder.findViewById(R.id.inference_card) as ViewGroup).apply {
            children.forEach { it.alpha = if (m == null) 1f else 0.28f }
            importantForAccessibility =
                if (m == null) View.IMPORTANT_FOR_ACCESSIBILITY_AUTO else View.IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS
        }
        val cover = holder.findViewById(R.id.inference_card_mask)
        cover.isVisible = m != null
        m ?: return
        cover.background = GradientDrawable().apply {
            setColor(0x8C14121C.toInt())
            cornerRadius = radius
        }
        (holder.findViewById(R.id.inference_card_mask_icon) as ImageView)
            .setImageDrawable(tier.icon(tier.accent, (32 * density).toInt()))
        (holder.findViewById(R.id.inference_card_mask_text) as TextView).text =
            if (m.percent == null) m.title
            else ctx.getString(R.string.suzu_pleroma_download_progress, m.percent)
        (holder.findViewById(R.id.inference_card_mask_progress) as LinearProgressIndicator).apply {
            isVisible = m.percent != null
            setIndicatorColor(tier.accent)
            progress = m.percent ?: 0
        }
        (holder.findViewById(R.id.inference_card_mask_button) as TextView).apply {
            val downloading = m.percent != null
            text = if (downloading) ctx.getString(R.string.suzu_pleroma_stop_download) else ctx.getString(R.string.suzu_ennoia_download, m.size)
            setTextColor(if (downloading) tier.accent else 0xFF1D1730.toInt())
            background = GradientDrawable(
                GradientDrawable.Orientation.LEFT_RIGHT,
                when {
                    downloading -> intArrayOf(0x1FFFFFFF, 0x1FFFFFFF)
                    tier == InferenceTier.HENOSIS -> intArrayOf(0xFF9B7BF7.toInt(), 0xFFE6B96A.toInt())
                    else -> intArrayOf(InferenceTier.VIOLET, 0xFF9B7BF7.toInt())
                },
            ).apply { cornerRadius = 100 * density }
            isEnabled = m.enabled
            alpha = if (m.enabled) 1f else 0.5f
            setOnClickListener { m.onClick() }
        }
        holder.findViewById(R.id.inference_card_mask_other).apply {
            isVisible = m.otherPresets && m.percent == null
            setOnClickListener { onCardClick() }
        }
    }

    private fun syzygyArt(ctx: Context, radius: Float, density: Float) = PleromaCardDrawable(
        start = ctx.getColor(R.color.pleroma_cardStart),
        end = ctx.getColor(R.color.pleroma_cardEnd),
        stroke = ctx.getColor(R.color.pleroma_cardStroke),
        ring = ctx.getColor(R.color.pleroma_primary),
        gold = ctx.getColor(R.color.pleroma_gold),
        radius = radius,
        density = density,
    )

    private fun chip(fill: Int, stroke: Int, density: Float) = GradientDrawable().apply {
        setColor(fill)
        cornerRadius = 100 * density
        setStroke(density.toInt().coerceAtLeast(1), stroke)
    }
}
