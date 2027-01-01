/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.annotation.SuppressLint
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.view.Gravity
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import androidx.core.widget.NestedScrollView
import androidx.fragment.app.Fragment
import androidx.recyclerview.widget.ItemTouchHelper
import androidx.recyclerview.widget.LinearLayoutManager
import androidx.recyclerview.widget.RecyclerView
import com.google.android.material.divider.MaterialDividerItemDecoration
import com.google.android.material.materialswitch.MaterialSwitch
import com.osfans.trime.R
import com.osfans.trime.ime.bar.ui.ToolbarKeys
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor
import com.osfans.trime.ui.main.settings.ToolbarPreviewView
import splitties.dimensions.dp
import com.google.android.material.R as MR

/** 候选栏功能键：开关决定显示与否，拖动调整顺序，改了立即生效 */
class ToolbarKeysFragment : Fragment() {
    private val items = mutableListOf<ToolbarKeys.Item>()
    private val rows = Rows()
    private val dragging = ItemTouchHelper(Drag())
    private var preview: ToolbarPreviewView? = null

    override fun onResume() {
        super.onResume()
        preview?.refresh()
    }

    override fun onDestroyView() {
        preview = null
        super.onDestroyView()
    }

    override fun onCreateView(inflater: LayoutInflater, container: ViewGroup?, savedInstanceState: Bundle?): View {
        val ctx = requireContext()
        items.clear()
        items += ToolbarKeys.load()
        val hint = TextView(ctx).apply {
            setText(R.string.toolbar_keys_hint)
            textSize = 14f
            setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
            setPadding(dp(16), dp(12), dp(16), dp(16))
        }
        val list = RecyclerView(ctx).apply {
            layoutManager = LinearLayoutManager(ctx)
            adapter = rows
            isNestedScrollingEnabled = false
            background = GradientDrawable().apply {
                setColor(ctx.themeColor(R.attr.suzuCardColor))
                cornerRadius = resources.getDimension(R.dimen.settings_card_radius)
            }
            clipToOutline = true
            addItemDecoration(
                MaterialDividerItemDecoration(ctx, MaterialDividerItemDecoration.VERTICAL).apply {
                    dividerColor = ctx.themeColor(MR.attr.colorOutlineVariant)
                    dividerInsetStart = dp(72)
                    dividerInsetEnd = dp(16)
                    isLastItemDecorated = false
                },
            )
        }
        dragging.attachToRecyclerView(list)
        val content = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(8), dp(16), dp(24))
            addView(ToolbarPreviewView(ctx).also { preview = it }, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(hint, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            addView(list, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
        }
        return NestedScrollView(ctx).apply {
            clipToPadding = false
            addView(content, ViewGroup.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            ViewCompat.setOnApplyWindowInsetsListener(this) { v, insets ->
                v.updatePadding(bottom = insets.getInsets(WindowInsetsCompat.Type.navigationBars()).bottom)
                insets
            }
        }
    }

    private fun move(from: Int, to: Int): Boolean {
        if (from !in items.indices || to !in items.indices) return false
        items.add(to, items.removeAt(from))
        rows.notifyItemMoved(from, to)
        return true
    }

    private class Row(val root: LinearLayout, val icon: ImageView, val title: TextView, val toggle: MaterialSwitch) :
        RecyclerView.ViewHolder(root)

    private inner class Rows : RecyclerView.Adapter<Row>() {
        override fun getItemCount() = items.size

        @SuppressLint("ClickableViewAccessibility")
        override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): Row {
            val ctx = parent.context
            val icon = ImageView(ctx)
            val title = TextView(ctx).apply {
                textSize = 16f
                setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
            }
            // 点整行都算，开关自己不接触摸
            val toggle = MaterialSwitch(ctx).apply {
                isClickable = false
                isFocusable = false
            }
            val handle = ImageView(ctx).apply {
                setImageDrawable(ctx.mdi("drag", ctx.themeColor(MR.attr.colorOnSurfaceVariant)))
                scaleType = ImageView.ScaleType.CENTER
                contentDescription = getString(R.string.toolbar_keys_drag)
            }
            val root = LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                minimumHeight = dp(64)
                setPadding(dp(16), 0, dp(4), 0)
                // 拖起来时要盖住下面的行
                setBackgroundColor(ctx.themeColor(R.attr.suzuCardColor))
                layoutParams = RecyclerView.LayoutParams(MATCH_PARENT, WRAP_CONTENT)
                addView(icon, LinearLayout.LayoutParams(dp(24), dp(24)))
                addView(title, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f).apply { marginStart = dp(32) })
                addView(toggle, LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
                addView(handle, LinearLayout.LayoutParams(dp(48), dp(48)))
            }
            val row = Row(root, icon, title, toggle)
            root.setOnClickListener {
                val i = row.bindingAdapterPosition
                if (i !in items.indices) return@setOnClickListener
                items[i] = items[i].copy(visible = !items[i].visible)
                toggle.isChecked = items[i].visible
                ToolbarKeys.save(items)
            }
            handle.setOnTouchListener { _, event ->
                if (event.actionMasked == MotionEvent.ACTION_DOWN) dragging.startDrag(row)
                false
            }
            // 读屏时没法拖，换成操作菜单里的上移、下移
            for ((label, step) in listOf(R.string.toolbar_keys_up to -1, R.string.toolbar_keys_down to 1)) {
                ViewCompat.addAccessibilityAction(root, getString(label)) { _, _ ->
                    val i = row.bindingAdapterPosition
                    move(i, i + step).also { if (it) ToolbarKeys.save(items) }
                }
            }
            return row
        }

        override fun onBindViewHolder(holder: Row, position: Int) {
            val (key, visible) = items[position]
            holder.icon.setImageDrawable(holder.root.context.mdi(key.icon))
            holder.title.setText(key.title)
            holder.toggle.isChecked = visible
        }
    }

    private inner class Drag : ItemTouchHelper.SimpleCallback(ItemTouchHelper.UP or ItemTouchHelper.DOWN, 0) {
        override fun onMove(list: RecyclerView, from: RecyclerView.ViewHolder, to: RecyclerView.ViewHolder): Boolean =
            move(from.bindingAdapterPosition, to.bindingAdapterPosition)

        override fun onSwiped(holder: RecyclerView.ViewHolder, direction: Int) {}

        // 松手才存，拖的过程中键盘不跟着跳
        override fun clearView(list: RecyclerView, holder: RecyclerView.ViewHolder) {
            super.clearView(list, holder)
            ToolbarKeys.save(items)
        }
    }
}
