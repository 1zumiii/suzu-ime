// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.annotation.DrawableRes
import androidx.core.graphics.ColorUtils
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.osfans.trime.data.theme.ThemeScope
import splitties.dimensions.dp

/** 菜单面板的条目：状态块和跨两列的配色块 */
internal sealed class MenuItem {
    abstract val onClick: (View) -> Unit

    /** [glyph] 为空时显示 [icon]；[active] 为真时整块加亮 */
    class Tile(
        val title: String,
        val state: String,
        val glyph: String?,
        @param:DrawableRes val icon: Int,
        val active: Boolean,
        /** 用不了时变淡，点按仍会说明原因 */
        val dimmed: Boolean = false,
        override val onClick: (View) -> Unit,
    ) : MenuItem()

    class Wide(
        val title: String,
        val value: String,
        @param:DrawableRes val icon: Int,
        override val onClick: (View) -> Unit,
    ) : MenuItem()
}

internal class MenuGridAdapter(
    private val scope: ThemeScope,
) : RecyclerView.Adapter<MenuGridAdapter.Holder>() {
    class Holder(view: View) : RecyclerView.ViewHolder(view)

    private var items: List<MenuItem> = emptyList()

    /** 每行的高度，由面板按可用高度均分后设置 */
    var rowHeight = 0
        private set

    fun submit(next: List<MenuItem>) {
        items = next
        notifyDataSetChanged()
    }

    fun rowCount(): Int {
        val spans = items.sumOf { if (it is MenuItem.Wide) 2 else 1 }
        return (spans + SPAN_COUNT - 1) / SPAN_COUNT
    }

    fun updateRowHeight(height: Int) {
        if (height == rowHeight) return
        rowHeight = height
        notifyDataSetChanged()
    }

    fun refreshColors() = notifyDataSetChanged()

    val spanSizeLookup = object : GridLayoutManager.SpanSizeLookup() {
        override fun getSpanSize(position: Int) = when (items.getOrNull(position)) {
            is MenuItem.Wide -> 2
            else -> 1
        }
    }

    override fun getItemCount() = items.size

    override fun getItemViewType(position: Int) = when (items[position]) {
        is MenuItem.Tile -> TYPE_TILE
        is MenuItem.Wide -> TYPE_WIDE
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Holder {
        val ctx = parent.context
        val wide = viewType == TYPE_WIDE
        val view = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = if (wide) Gravity.START or Gravity.CENTER_VERTICAL else Gravity.CENTER
            layoutParams = RecyclerView.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ctx.dp(MIN_ROW_DP)).apply {
                setMargins(ctx.dp(4), ctx.dp(4), ctx.dp(4), ctx.dp(4))
            }
            if (wide) setPadding(ctx.dp(14), 0, ctx.dp(14), 0)
            addView(ImageView(ctx).apply { scaleType = ImageView.ScaleType.FIT_CENTER })
            addView(textView(ctx, 20f, bold = true))
            addView(textView(ctx, 12f, bold = false))
            addView(textView(ctx, 11f, bold = false))
        }
        return Holder(view)
    }

    override fun onBindViewHolder(holder: Holder, position: Int) {
        val item = items[position]
        val view = holder.itemView
        val ctx = view.context
        val colors = scope.colors
        val fg = colors.keyTextColor
        val base = colors.keyboardBackColor
        val secondary = ColorUtils.setAlphaComponent(fg, 0x9E)
        view as LinearLayout
        view.layoutParams.height = rowHeight.coerceAtLeast(ctx.dp(MIN_ROW_DP))
        val icon = view.getChildAt(0) as ImageView
        val glyph = view.getChildAt(1) as TextView
        val title = view.getChildAt(2) as TextView
        val state = view.getChildAt(3) as TextView
        view.setOnClickListener { item.onClick(it) }
        view.alpha = if ((item as? MenuItem.Tile)?.dimmed == true) DIMMED_ALPHA else 1f

        val iconRes: Int
        var glyphText: String? = null
        when (item) {
            is MenuItem.Tile -> {
                iconRes = item.icon
                glyphText = item.glyph
                title.text = item.title
                state.text = item.state
                state.visibility = View.VISIBLE
                val tint = if (item.active) ACTIVE_TINT else IDLE_TINT
                view.background = tile(ctx, ColorUtils.blendARGB(base, fg, tint), fg)
                title.setTextColor(fg)
                state.setTextColor(if (item.active) fg else secondary)
            }
            is MenuItem.Wide -> {
                iconRes = item.icon
                title.text = item.title
                state.text = item.value
                state.visibility = View.VISIBLE
                view.background = tile(ctx, ColorUtils.blendARGB(base, fg, IDLE_TINT), fg)
                title.setTextColor(fg)
                state.setTextColor(secondary)
            }
        }
        title.setTypeface(null, if (item is MenuItem.Wide) Typeface.BOLD else Typeface.NORMAL)
        glyph.setTextColor(fg)
        if (glyphText != null) {
            glyph.text = glyphText
            glyph.visibility = View.VISIBLE
            icon.visibility = View.GONE
        } else {
            glyph.visibility = View.GONE
            icon.visibility = if (iconRes != 0) View.VISIBLE else View.GONE
            if (iconRes != 0) {
                icon.setImageResource(iconRes)
                icon.imageTintList = ColorStateList.valueOf(fg)
            }
        }
        val iconSize = ctx.dp(if (item is MenuItem.Tile) 24 else 22)
        icon.layoutParams = LinearLayout.LayoutParams(iconSize, iconSize).apply {
            bottomMargin = ctx.dp(if (item is MenuItem.Wide) 6 else 4)
        }
    }

    private fun textView(ctx: Context, sp: Float, bold: Boolean) = TextView(ctx).apply {
        setTextSize(TypedValue.COMPLEX_UNIT_SP, sp)
        if (bold) setTypeface(typeface, Typeface.BOLD)
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
        includeFontPadding = false
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = ctx.dp(2)
        }
    }

    private fun tile(ctx: Context, fill: Int, fg: Int): RippleDrawable {
        val radius = ctx.dp(14).toFloat()
        val shape = GradientDrawable().apply {
            cornerRadius = radius
            setColor(fill)
        }
        val mask = GradientDrawable().apply {
            cornerRadius = radius
            setColor(Color.WHITE)
        }
        return RippleDrawable(ColorStateList.valueOf(ColorUtils.setAlphaComponent(fg, 0x33)), shape, mask)
    }

    companion object {
        const val SPAN_COUNT = 4

        /** 块的上下外边距之和（dp），面板均分行高时扣掉 */
        const val ROW_MARGIN_DP = 8
        private const val MIN_ROW_DP = 64

        /** 底色向字色混合的比例：关闭的块接近底色，开启的块明显更亮或更暗 */
        private const val IDLE_TINT = 0.07f
        private const val DIMMED_ALPHA = 0.45f
        private const val ACTIVE_TINT = 0.30f

        private const val TYPE_TILE = 0
        private const val TYPE_WIDE = 1
    }
}
