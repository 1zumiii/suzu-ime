// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.content.Context
import android.graphics.drawable.ShapeDrawable
import android.graphics.drawable.shapes.RectShape
import android.view.View
import android.view.ViewGroup
import androidx.paging.Pager
import androidx.paging.PagingConfig
import androidx.recyclerview.widget.RecyclerView
import com.google.android.flexbox.AlignItems
import com.google.android.flexbox.FlexboxLayoutManager
import com.google.android.flexbox.JustifyContent
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.candidates.CandidateViewHolder
import com.osfans.trime.ime.candidates.unrolled.PagingCandidateViewAdapter
import com.osfans.trime.ime.candidates.unrolled.UnrolledCandidateLayout
import com.osfans.trime.ime.candidates.unrolled.decoration.FlexboxHorizontalDecoration
import com.osfans.trime.suzu.kbd.KeyboardActions
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import splitties.dimensions.dp
import kotlin.math.max

internal class UnrolledCandidatesPanel(
    context: Context,
    private val themeScope: ThemeScope,
    private val scope: CoroutineScope,
    private val actions: () -> KeyboardActions,
    private val showMenu: (Int, String, String, View) -> Unit,
) : KeyboardPanel {
    private var total = -1
    private var collectJob: Job? = null
    private val separator = ShapeDrawable(RectShape()).apply {
        val spacing = themeScope.theme.style.candidateSpacing
        val size = max(spacing, context.dp(spacing)).toInt()
        intrinsicWidth = size
        intrinsicHeight = size
        paint.color = themeScope.colors.candidateSeparatorColor
    }

    private val candidatesAdapter = object : PagingCandidateViewAdapter(themeScope) {
        override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): CandidateViewHolder =
            super.onCreateViewHolder(parent, viewType).apply {
                itemView.minimumWidth = itemView.dp(40)
                val height = themeScope.theme.style.run { candidateViewHeight + commentHeight }
                itemView.layoutParams = FlexboxLayoutManager.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, itemView.dp(height),
                ).apply { flexGrow = 1f }
            }

        override fun onBindViewHolder(holder: CandidateViewHolder, position: Int) {
            super.onBindViewHolder(holder, position)
            holder.itemView.setOnClickListener {
                if (holder.bindingAdapterPosition != RecyclerView.NO_POSITION) actions().selectCandidate(holder.idx)
            }
            holder.itemView.setOnLongClickListener { anchor ->
                if (holder.bindingAdapterPosition == RecyclerView.NO_POSITION) return@setOnLongClickListener false
                showMenu(holder.idx, holder.text, holder.comment, anchor)
                true
            }
        }
    }

    override val view = UnrolledCandidateLayout(context, themeScope).apply {
        recyclerView.apply {
            adapter = candidatesAdapter
            layoutManager = FlexboxLayoutManager(context).apply {
                justifyContent = JustifyContent.SPACE_AROUND
                alignItems = AlignItems.FLEX_START
            }
            itemAnimator = null
            addItemDecoration(FlexboxHorizontalDecoration(separator))
        }
    }

    fun refresh(offset: Int, total: Int, highlighted: Int, candidatesChanged: Boolean = false) {
        if (offset <= 0) return
        val changed = offset != candidatesAdapter.offset || total != this.total || highlighted != candidatesAdapter.highlightedIndex
        if (!changed && !candidatesChanged && collectJob != null) return
        this.total = total
        view.resetPosition()
        candidatesAdapter.refreshWith(offset, highlighted)
        if (collectJob == null) {
            collectJob = scope.launch {
                Pager(PagingConfig(pageSize = 48, enablePlaceholders = false)) {
                    PanelCandidatesPagingSource(actions(), this@UnrolledCandidatesPanel.total, candidatesAdapter.offset)
                }.flow.collectLatest { candidatesAdapter.submitData(it) }
            }
        }
    }

    override fun refreshColors() {
        separator.paint.color = themeScope.colors.candidateSeparatorColor
        view.refreshColors()
        candidatesAdapter.notifyDataSetChanged()
    }

    override fun onClose() {
        collectJob?.cancel()
        collectJob = null
    }
}
