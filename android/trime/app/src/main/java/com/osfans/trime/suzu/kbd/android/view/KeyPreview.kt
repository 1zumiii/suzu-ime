// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import android.graphics.Rect
import android.view.ViewGroup
import android.widget.FrameLayout
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.popup.PopupEntryUi
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import splitties.dimensions.dp
import splitties.views.dsl.core.add
import splitties.views.dsl.core.lParams
import java.util.LinkedList

class KeyPreview(
    private val context: Context,
    private val themeScope: ThemeScope,
    private val root: FrameLayout,
    private val scope: CoroutineScope,
    private val popupOnKeyPress: () -> Boolean,
) {
    private val showingEntryUi = HashMap<Int, PopupEntryUi>()
    private val dismissJobs = HashMap<Int, Job>()
    private val freeEntryUi = LinkedList<PopupEntryUi>()

    private val style get() = themeScope.theme.style
    private val popupBottomMargin by lazy { context.dp(style.popupBottomMargin) }
    private val popupWidth by lazy { context.dp(style.popupWidth) }
    private val popupHeight by lazy { context.dp(style.popupHeight) }
    private val popupKeyHeight by lazy { context.dp(style.popupKeyHeight) }
    private val popupRadius by lazy { context.dp(style.roundCorner) }

    fun show(viewId: Int, content: String, bounds: Rect) {
        if (!popupOnKeyPress()) return
        showingEntryUi[viewId]?.apply {
            dismissJobs.remove(viewId)?.cancel()
            lastShowTime = System.currentTimeMillis()
            setText(content)
            return
        }
        val popup = (
            freeEntryUi.poll()
                ?: PopupEntryUi(context, themeScope, popupKeyHeight, popupRadius)
            ).apply {
            lastShowTime = System.currentTimeMillis()
            setText(content)
        }
        placePopup(popup, bounds)
        showingEntryUi[viewId] = popup
    }

    fun dismiss(viewId: Int) {
        showingEntryUi[viewId]?.also { entry ->
            val timeLeft = entry.lastShowTime + HIDE_THRESHOLD_MS - System.currentTimeMillis()
            if (timeLeft <= 0L) {
                dismissEntry(viewId, entry)
            } else {
                dismissJobs[viewId]?.cancel()
                dismissJobs[viewId] = scope.launch {
                    delay(timeLeft)
                    dismissEntry(viewId, entry)
                    dismissJobs.remove(viewId)
                }
            }
        }
    }

    fun dismissAll() {
        dismissJobs.values.forEach { it.cancel() }
        dismissJobs.clear()
        showingEntryUi.values.forEach { entry ->
            root.removeView(entry.root)
            freeEntryUi.add(entry)
        }
        showingEntryUi.clear()
    }

    fun refreshColors() {
        freeEntryUi.forEach { it.refreshColors() }
        showingEntryUi.values.forEach { it.refreshColors() }
    }

    private fun placePopup(ui: PopupEntryUi, bounds: Rect) {
        val v = ui.root
        if (v.parent == root) return
        (v.parent as? ViewGroup)?.removeView(v)
        root.add(
            v,
            root.lParams(popupWidth, popupHeight) {
                topMargin = bounds.bottom - popupHeight - popupBottomMargin
                leftMargin = (bounds.left + bounds.right - popupWidth) / 2
            },
        )
    }

    private fun dismissEntry(viewId: Int, popup: PopupEntryUi) {
        showingEntryUi.remove(viewId)
        root.removeView(popup.root)
        freeEntryUi.add(popup)
    }

    companion object {
        private const val HIDE_THRESHOLD_MS = 100L
    }
}
