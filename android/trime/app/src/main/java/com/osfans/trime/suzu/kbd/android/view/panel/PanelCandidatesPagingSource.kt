// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import androidx.paging.PagingSource
import androidx.paging.PagingState
import com.osfans.trime.core.CandidateProto
import com.osfans.trime.suzu.kbd.KeyboardActions
import kotlinx.coroutines.CancellationException

internal class PanelCandidatesPagingSource(
    private val actions: KeyboardActions,
    private val total: Int,
    private val offset: Int,
) : PagingSource<Int, CandidateProto>() {
    override suspend fun load(params: LoadParams<Int>): LoadResult<Int, CandidateProto> {
        val start = params.key ?: offset
        val size = params.loadSize
        return try {
            val candidates = actions.loadCandidates(start, size).map {
                CandidateProto(text = it.text, comment = it.comment.orEmpty(), label = "")
            }
            val prevKey = (start - size).takeIf { it >= offset }
            val hasMore = candidates.size == size && (total <= 0 || start + size + 1 < total)
            LoadResult.Page(candidates, prevKey, if (hasMore) start + size else null)
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            LoadResult.Error(e)
        }
    }

    override fun getRefreshKey(state: PagingState<Int, CandidateProto>): Int? = null
}
