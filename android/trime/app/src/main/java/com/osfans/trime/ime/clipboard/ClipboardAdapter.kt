/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.clipboard

import android.view.ViewGroup
import androidx.paging.PagingDataAdapter
import androidx.recyclerview.widget.DiffUtil
import androidx.recyclerview.widget.RecyclerView
import com.osfans.trime.R
import com.osfans.trime.data.db.DatabaseBean
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.suzu.kbd.android.view.KeyboardPopupMenu
import com.osfans.trime.util.ColorUtils
import kotlin.math.min

abstract class ClipboardAdapter(
    private val scope: ThemeScope,
) : PagingDataAdapter<DatabaseBean, ClipboardAdapter.ViewHolder>(diffCallback) {
    companion object {
        private val diffCallback =
            object : DiffUtil.ItemCallback<DatabaseBean>() {
                override fun areItemsTheSame(
                    oldItem: DatabaseBean,
                    newItem: DatabaseBean,
                ): Boolean = oldItem.id == newItem.id

                override fun areContentsTheSame(
                    oldItem: DatabaseBean,
                    newItem: DatabaseBean,
                ): Boolean = oldItem == newItem
            }

        private fun excerptText(
            str: String,
            lines: Int = 4,
            chars: Int = 128,
        ): String = buildString {
            val length = str.length
            var lineBreak = -1
            for (i in 1..lines) {
                val start = lineBreak + 1 // skip previous '\n'
                val excerptEnd = min(start + chars, length)
                lineBreak = str.indexOf('\n', start)
                if (lineBreak < 0) {
                    // no line breaks remaining, substring to end of text
                    append(str.substring(start, excerptEnd))
                    break
                } else {
                    val end = min(excerptEnd, lineBreak)
                    // append one line exactly
                    appendLine(str.substring(start, end))
                }
            }
        }
    }

    private var popupMenu: KeyboardPopupMenu? = null

    class ViewHolder(
        val ui: ClipboardBeanUi,
    ) : RecyclerView.ViewHolder(ui.root)

    override fun onCreateViewHolder(
        parent: ViewGroup,
        viewType: Int,
    ): ViewHolder = ViewHolder(ClipboardBeanUi(parent.context, scope))

    override fun onBindViewHolder(
        holder: ViewHolder,
        position: Int,
    ) {
        val bean = getItem(position) ?: return
        with(holder.ui) {
            refreshColors()
            setBean(excerptText(bean.text ?: ""), bean.pinned)
            root.setOnClickListener {
                onPaste(bean)
            }
            root.setOnLongClickListener {
                val entries = buildList {
                    add(KeyboardPopupMenu.Entry(ctx.getText(R.string.edit), R.drawable.ic_baseline_edit_24) {
                        onEdit(bean.id)
                    })
                    add(KeyboardPopupMenu.Entry(ctx.getText(R.string.share), R.drawable.ic_baseline_share_24) {
                        onShare(bean)
                    })
                    add(KeyboardPopupMenu.Entry(ctx.getText(R.string.word_segment), R.drawable.ic_baseline_view_comfy_24) {
                        onSegment(bean)
                    })
                    if (enableCollection) {
                        add(KeyboardPopupMenu.Entry(ctx.getText(R.string.collect), R.drawable.ic_baseline_star_24) {
                            onCollect(bean)
                        })
                        if (bean.pinned) {
                            add(KeyboardPopupMenu.Entry(ctx.getText(R.string.simple_key_unpin), R.drawable.ic_outline_push_pin_24) {
                                onUnpin(bean.id)
                            })
                        } else {
                            add(KeyboardPopupMenu.Entry(ctx.getText(R.string.simple_key_pin), R.drawable.ic_baseline_push_pin_24) {
                                onPin(bean.id)
                            })
                        }
                    }
                    add(KeyboardPopupMenu.Entry(ctx.getText(R.string.delete), R.drawable.ic_baseline_delete_24) {
                        onDelete(bean.id)
                    })
                }
                val isDark = ColorUtils.isContrastedDark(scope.colors.backColor)
                popupMenu?.dismiss()
                popupMenu = KeyboardPopupMenu(ctx).apply {
                    show(anchor = it, dark = isDark, entries = entries)
                }
                true
            }
        }
    }

    abstract fun onPaste(bean: DatabaseBean)

    open fun onPin(id: Int) {}

    open fun onUnpin(id: Int) {}

    abstract fun onEdit(id: Int)

    abstract fun onShare(bean: DatabaseBean)

    abstract fun onSegment(bean: DatabaseBean)

    open fun onCollect(bean: DatabaseBean) {}

    abstract fun onDelete(id: Int)

    abstract val enableCollection: Boolean

    fun dismissPopupMenu() {
        popupMenu?.dismiss()
        popupMenu = null
    }

    /** Re-colors the visible rows after a scheme switch; rows re-apply colors on bind. */
    fun refreshColors() {
        notifyDataSetChanged()
    }
}
