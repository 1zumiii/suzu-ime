/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
package com.osfans.trime.ime.popup

import android.content.Context
import android.graphics.PorterDuff
import android.graphics.PorterDuffColorFilter
import android.graphics.drawable.GradientDrawable
import android.view.ViewOutlineProvider
import android.widget.TextView
import androidx.appcompat.widget.AppCompatImageView
import androidx.core.view.isVisible
import com.mikepenz.iconics.IconicsDrawable
import com.mikepenz.iconics.utils.sizeDp
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.ime.core.AutoScaleTextView
import com.osfans.trime.ime.keyboard.isIconFont
import com.osfans.trime.ime.keyboard.toIconName
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.bottomOfParent
import splitties.views.dsl.constraintlayout.centerHorizontally
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.topOfParent
import splitties.views.dsl.core.Ui
import splitties.views.dsl.core.add
import splitties.views.dsl.core.view
import splitties.views.dsl.core.wrapContent
import splitties.views.gravityCenter

class PopupEntryUi(
    override val ctx: Context,
    private val scope: ThemeScope,
    keyHeight: Int,
    radius: Float,
) : Ui {
    private val theme: Theme get() = scope.theme

    var lastShowTime = -1L

    val textView = view(::AutoScaleTextView) {
        scaleMode = AutoScaleTextView.Mode.Proportional
        textSize = theme.style.popupTextSize
        gravity = gravityCenter
        setTextColor(scope.colors.popupTextColor)
        typeface = theme.fonts.popup
    }

    val imageView = view(::AppCompatImageView) {
        visibility = android.view.View.GONE
    }

    /** 字母下面的字根，平时不显示 */
    val rootsView = view(::TextView) {
        visibility = android.view.View.GONE
        textSize = ROOTS_SP
        gravity = gravityCenter
        includeFontPadding = false
        setTextColor(scope.colors.popupTextColor)
        typeface = theme.fonts.popup
    }

    private val popupBackground = GradientDrawable().apply {
        cornerRadius = radius
        setColor(scope.colors.popupBackColor)
    }

    override val root = constraintLayout {
        background = popupBackground
        outlineProvider = ViewOutlineProvider.BACKGROUND
        elevation = dp(2f)
        add(
            textView,
            lParams(wrapContent, keyHeight) {
                topOfParent()
                centerHorizontally()
            },
        )
        add(
            imageView,
            lParams(wrapContent, keyHeight) {
                topOfParent()
                centerHorizontally()
            },
        )
        add(
            rootsView,
            lParams(wrapContent, wrapContent) {
                bottomOfParent()
                centerHorizontally()
                bottomMargin = dp(ROOTS_MARGIN_DP)
            },
        )
    }

    /** Re-applies the scheme colors, as pooled popups outlive scheme switches. */
    fun refreshColors() {
        popupBackground.setColor(scope.colors.popupBackColor)
        textView.setTextColor(scope.colors.popupTextColor)
        rootsView.setTextColor(scope.colors.popupTextColor)
        imageView.drawable?.colorFilter =
            PorterDuffColorFilter(scope.colors.popupTextColor, PorterDuff.Mode.SRC_IN)
    }

    /** 返回放下这些字根气泡至少多宽、要加多高；没有字根时为 null */
    fun setRoots(roots: List<String>): Pair<Int, Int>? {
        rootsView.isVisible = roots.isNotEmpty()
        if (roots.isEmpty()) return null
        rootsView.text = roots.chunked(ROOTS_PER_LINE).joinToString("\n") { it.joinToString(" ") }
        rootsView.measure(0, 0)
        return rootsView.measuredWidth + ctx.dp(ROOTS_MARGIN_DP) * 2 to rootsView.measuredHeight + ctx.dp(ROOTS_MARGIN_DP)
    }

    fun setText(text: String) {
        if (text.isIconFont) {
            imageView.setImageDrawable(
                IconicsDrawable(ctx, text.toIconName()).apply {
                    sizeDp = theme.style.popupTextSize.toInt()
                    colorFilter = PorterDuffColorFilter(scope.colors.popupTextColor, PorterDuff.Mode.SRC_IN)
                },
            )
            imageView.isVisible = true
            textView.isVisible = false
        } else {
            textView.text = text
            textView.isVisible = true
            imageView.isVisible = false
        }
    }

    private companion object {
        const val ROOTS_SP = 15f
        const val ROOTS_MARGIN_DP = 6
        const val ROOTS_PER_LINE = 5
    }
}
