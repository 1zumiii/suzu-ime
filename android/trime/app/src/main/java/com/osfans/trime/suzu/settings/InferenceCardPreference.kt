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
import android.widget.TextView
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

    var name: CharSequence = ""

    /** 需要用户留意的状态（下载中、失败、缺模型），有就代替模式说明 */
    var status: CharSequence? = null
    var action: CharSequence = ""
    var percent: Int? = null
    var weights: Weights? = null
    var ennoia: Ennoia? = null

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
