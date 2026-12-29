/*
 * SPDX-FileCopyrightText: 2015 - 2026 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.candidates

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.InsetDrawable
import android.graphics.drawable.RippleDrawable
import android.view.View
import androidx.constraintlayout.widget.ConstraintLayout
import androidx.core.graphics.ColorUtils
import androidx.core.view.isVisible
import com.osfans.trime.core.CandidateProto
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.data.theme.model.GeneralStyle
import com.osfans.trime.ime.core.AutoScaleTextView
import com.osfans.trime.ime.keyboard.GestureFrame
import splitties.dimensions.dp
import splitties.views.dsl.constraintlayout.baselineToBaselineOf
import splitties.views.dsl.constraintlayout.bottomOfParent
import splitties.views.dsl.constraintlayout.bottomToTopOf
import splitties.views.dsl.constraintlayout.centerHorizontally
import splitties.views.dsl.constraintlayout.centerInParent
import splitties.views.dsl.constraintlayout.centerVertically
import splitties.views.dsl.constraintlayout.constraintLayout
import splitties.views.dsl.constraintlayout.endOfParent
import splitties.views.dsl.constraintlayout.endToStartOf
import splitties.views.dsl.constraintlayout.lParams
import splitties.views.dsl.constraintlayout.matchConstraints
import splitties.views.dsl.constraintlayout.startOfParent
import splitties.views.dsl.constraintlayout.startToEndOf
import splitties.views.dsl.constraintlayout.topOfParent
import splitties.views.dsl.constraintlayout.topToBottomOf
import splitties.views.dsl.core.Ui
import splitties.views.dsl.core.add
import splitties.views.dsl.core.lParams
import splitties.views.dsl.core.view
import splitties.views.dsl.core.wrapContent
import splitties.views.gravityCenter

class CandidateItemUi(
    override val ctx: Context,
    private val scope: ThemeScope,
) : Ui {
    private val theme: Theme
        get() = scope.theme

    private val textSize = theme.style.candidateTextSize
    private val commentSize = theme.style.commentTextSize

    // Read at use time so a scheme switch re-binds rows with the new colors.
    private val textColor: Int get() = scope.colors.candidateTextColor
    private val commentColor: Int get() = scope.colors.commentTextColor
    private val pressColor: Int get() = scope.colors.hilitedCandidateBackColor

    private val commentPosition = theme.style.commentPosition
    private val commentVerticalBias = theme.style.commentVerticalBias
    private val candidateTextVerticalBias = theme.style.candidateTextVerticalBias

    private val text =
        view(::AutoScaleTextView) {
            id = View.generateViewId()
            this.textSize = this@CandidateItemUi.textSize
            typeface = theme.fonts.candidate
            isSingleLine = true
            gravity = gravityCenter
            scaleMode = AutoScaleTextView.Mode.Proportional
        }

    private val comment =
        view(::AutoScaleTextView) {
            id = View.generateViewId()
            this.textSize = commentSize
            typeface = theme.fonts.comment
            isSingleLine = true
            gravity = gravityCenter
            scaleMode = AutoScaleTextView.Mode.Proportional
        }

    private val content = constraintLayout {
        when (commentPosition) {
            GeneralStyle.CommentPosition.RIGHT -> {
                add(
                    text,
                    lParams(wrapContent, wrapContent) {
                        centerVertically()
                        startOfParent()
                        endToStartOf(comment)
                        horizontalChainStyle = ConstraintLayout.LayoutParams.CHAIN_PACKED
                    },
                )
                add(
                    comment,
                    lParams(wrapContent, wrapContent) {
                        startToEndOf(text, ctx.dp(1))
                        endOfParent()
                        baselineToBaselineOf(text)
                        horizontalChainStyle = ConstraintLayout.LayoutParams.CHAIN_PACKED
                    },
                )
            }

            GeneralStyle.CommentPosition.TOP -> {
                add(
                    text,
                    lParams(wrapContent, matchConstraints) {
                        centerHorizontally()
                        bottomOfParent()
                        topToBottomOf(comment)
                    },
                )
                add(
                    comment,
                    lParams(wrapContent, matchConstraints) {
                        matchConstraintPercentHeight = 0.4f
                        topOfParent()
                        centerHorizontally()
                        bottomToTopOf(text)
                    },
                )
            }

            GeneralStyle.CommentPosition.OVERLAY -> {
                add(
                    text,
                    lParams(wrapContent, wrapContent) {
                        centerInParent()
                        verticalBias = candidateTextVerticalBias
                    },
                )
                add(
                    comment,
                    lParams(wrapContent, wrapContent) {
                        centerInParent()
                        verticalBias = commentVerticalBias
                    },
                )
            }
        }
    }

    /**
     * candidate long press feedback is handled by `showCandidateActionMenu`
     */
    override val root = view(::GestureFrame) {
        add(
            content,
            lParams(wrapContent, dp(theme.style.candidateViewHeight)) {
                gravity = gravityCenter
            },
        )
    }

    /** 底色和描边，每个候选都一样，见 [KeyboardStyle] 里的 chip 各项 */
    private fun updateChip() {
        val prefs = AppPrefs.defaultInstance().keyboard
        val stroke = prefs.chipStroke.getValue().coerceIn(KeyboardStyle.STROKE_RANGE)
        val shown = stroke > 0 || prefs.chipOpacity.getValue() > 0
        val gap = if (shown) ctx.dp(KeyboardStyle.CHIP_GAP) else 0
        fun shape(color: Int) = GradientDrawable().apply {
            setColor(color)
            cornerRadius = ctx.dp(prefs.chipCorner.getValue().coerceIn(KeyboardStyle.CHIP_CORNER_RANGE).toFloat())
        }
        val chip = if (shown) {
            shape(scope.color(KeyboardStyle.CHIP_BACK)).apply {
                if (stroke > 0) setStroke(ctx.dp(stroke), scope.color(KeyboardStyle.CHIP_LINE))
            }
        } else {
            null
        }
        content.background = RippleDrawable(
            ColorStateList.valueOf(pressColor),
            chip?.let { InsetDrawable(it, gap, 0, gap, 0) },
            InsetDrawable(shape(Color.WHITE), gap, 0, gap, 0),
        )
        // 换背景会带着改内边距，放在后面设
        val side = if (shown) gap + ctx.dp(KeyboardStyle.CHIP_PADDING) else ctx.dp(theme.style.candidatePadding)
        content.setPadding(side, 0, side, 0)
    }

    fun update(item: CandidateProto) {
        val tColor = textColor
        val cColor = commentColor

        updateChip()
        text.text = item.text
        text.setTextColor(tColor)

        val commentText = item.comment
        // AI 标记（◇ ◈ ❖，可能两个连用，中间可能有空格）用候选字的颜色并略放大，在高亮底色上也看得清；位置仍按基线
        val badge = commentText.isNotBlank() && commentText.all { it in BADGES || it == DIM_MARK || it == ' ' }
        // 标记后跟 U+FE0E 表示模型参与了但没改首位：去掉这个不可见字符，标记画成半透明
        val dim = badge && DIM_MARK in commentText
        // ◇ 与组合标记自己画（BadgeSpan）
        comment.text = BadgeSpan.apply(if (dim) commentText.replace(DIM_MARK.toString(), "") else commentText)
        comment.setTextColor(
            when {
                dim -> ColorUtils.setAlphaComponent(tColor, (Color.alpha(tColor) * DIM_BADGE_ALPHA).toInt())
                badge -> tColor
                else -> cColor
            },
        )
        comment.textSize = if (badge) commentSize * BADGE_SCALE else commentSize
        comment.isVisible = commentText.isNotEmpty()
    }

    private companion object {
        const val BADGES = "◇◈❖"
        const val DIM_MARK = '\uFE0E'
        const val DIM_BADGE_ALPHA = 0.35f
        const val BADGE_SCALE = 1.25f
    }
}
