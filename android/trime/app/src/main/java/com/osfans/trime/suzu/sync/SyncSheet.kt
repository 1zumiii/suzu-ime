/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.sync

import android.content.Context
import android.content.res.Configuration
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.text.InputType
import android.text.method.PasswordTransformationMethod
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.isVisible
import com.osfans.trime.R
import com.osfans.trime.ui.common.mdi
import com.osfans.trime.ui.common.themeColor
import com.google.android.material.R as MR

/** 同步页上几个底部弹窗共用的配色、圆角和输入框 */
internal abstract class SyncSheet(
    protected val ctx: Context,
) {
    protected val isNight: Boolean
        get() = (ctx.resources.configuration.uiMode and Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES

    /** 相对 BottomSheet 底板（colorSurfaceContainerHigh）有明确明暗区分的卡片底色 */
    protected val fieldFill: Int
        get() = ctx.themeColor(if (isNight) MR.attr.colorSurfaceContainerHighest else MR.attr.colorSurfaceContainerLowest)

    protected val subtleStroke: Int
        get() = if (isNight) 0x16FFFFFF else 0x14000000

    protected fun withAlpha(
        color: Int,
        alpha: Int,
    ) = (color and 0x00FFFFFF) or (alpha shl 24)

    protected fun dp(v: Int) = (v * ctx.resources.displayMetrics.density).toInt()

    protected fun rounded(
        fill: Int,
        radiusDp: Int,
        strokeColor: Int = Color.TRANSPARENT,
        strokeDp: Float = 0f,
    ) = GradientDrawable().apply {
        setColor(fill)
        cornerRadius = dp(radiusDp).toFloat()
        if (strokeDp > 0f && strokeColor != Color.TRANSPARENT) {
            setStroke((strokeDp * ctx.resources.displayMetrics.density).toInt().coerceAtLeast(1), strokeColor)
        }
    }

    /** 柔和无硬边框的填充输入框，聚焦高亮主色描边、出错高亮错误色 */
    protected inner class SoftField(
        labelRes: Int,
        inputType: Int = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS,
        isPassword: Boolean = false,
        monospace: Boolean = false,
    ) {
        val labelView =
            TextView(ctx).apply {
                setText(labelRes)
                setTextAppearance(MR.style.TextAppearance_Material3_LabelSmall)
                setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
            }

        val edit =
            EditText(ctx).apply {
                this.inputType = inputType
                isSingleLine = true
                background = null
                setPadding(0, dp(2), 0, 0)
                setTextAppearance(MR.style.TextAppearance_Material3_BodyMedium)
                setTextColor(ctx.themeColor(MR.attr.colorOnSurface))
                setHintTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                if (monospace) typeface = Typeface.MONOSPACE
                imeOptions = EditorInfo.IME_ACTION_NEXT or EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO
                if (isPassword) transformationMethod = PasswordTransformationMethod.getInstance()
            }

        private var passwordVisible = false
        private val toggleEye: ImageView? =
            if (!isPassword) {
                null
            } else {
                ImageView(ctx).apply {
                    scaleType = ImageView.ScaleType.CENTER
                    setImageDrawable(ctx.mdi("eye_outline", ctx.themeColor(MR.attr.colorOnSurfaceVariant), 20))
                    val tv = TypedValue()
                    ctx.theme.resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, tv, true)
                    setBackgroundResource(tv.resourceId)
                    setOnClickListener {
                        passwordVisible = !passwordVisible
                        val sel = edit.selectionEnd.coerceAtLeast(0)
                        edit.transformationMethod = if (passwordVisible) null else PasswordTransformationMethod.getInstance()
                        edit.setSelection(sel.coerceAtMost(edit.text?.length ?: 0))
                        setImageDrawable(
                            ctx.mdi(
                                if (passwordVisible) "eye_off_outline" else "eye_outline",
                                ctx.themeColor(MR.attr.colorOnSurfaceVariant),
                                20,
                            ),
                        )
                    }
                }
            }

        private val box =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(14), dp(10), dp(if (isPassword) 6 else 14), dp(10))
                val textCol =
                    LinearLayout(ctx).apply {
                        orientation = LinearLayout.VERTICAL
                        addView(labelView)
                        addView(edit, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                    }
                addView(textCol, LinearLayout.LayoutParams(0, WRAP_CONTENT, 1f))
                toggleEye?.let { addView(it, LinearLayout.LayoutParams(dp(36), dp(36))) }
                setOnClickListener { edit.requestFocus() }
            }

        private val helperView =
            TextView(ctx).apply {
                setTextAppearance(MR.style.TextAppearance_Material3_BodySmall)
                setPadding(dp(4), dp(4), dp(4), 0)
                isVisible = false
            }

        val view =
            LinearLayout(ctx).apply {
                orientation = LinearLayout.VERTICAL
                addView(box, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
                addView(helperView, LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT))
            }

        var error: CharSequence? = null
            set(value) {
                field = value
                refreshStyle()
            }

        var helper: CharSequence? = null
            set(value) {
                field = value
                refreshStyle()
            }

        var isEnabled: Boolean = true
            set(value) {
                field = value
                edit.isEnabled = value
                toggleEye?.isEnabled = value
                box.alpha = if (value) 1f else 0.55f
            }

        private var focused = false

        init {
            edit.setOnFocusChangeListener { _, hasFocus ->
                focused = hasFocus
                refreshStyle()
                focusListener?.invoke(hasFocus)
            }
            refreshStyle()
        }

        private var focusListener: ((Boolean) -> Unit)? = null

        fun setOnFocusChange(block: (Boolean) -> Unit) {
            focusListener = block
        }

        fun setLabel(text: CharSequence) {
            labelView.text = text
        }

        fun setPlaceholder(text: CharSequence?) {
            edit.hint = text
        }

        private fun refreshStyle() {
            val fill = fieldFill
            val (stroke, width) =
                when {
                    !error.isNullOrEmpty() -> ctx.themeColor(androidx.appcompat.R.attr.colorError) to 1.5f
                    focused -> ctx.themeColor(androidx.appcompat.R.attr.colorPrimary) to 1.5f
                    else -> subtleStroke to 0.75f
                }
            box.background = rounded(fill, 14, stroke, width)
            when {
                !error.isNullOrEmpty() -> {
                    helperView.text = error
                    helperView.setTextColor(ctx.themeColor(androidx.appcompat.R.attr.colorError))
                    helperView.isVisible = true
                }
                !helper.isNullOrEmpty() -> {
                    helperView.text = helper
                    helperView.setTextColor(ctx.themeColor(MR.attr.colorOnSurfaceVariant))
                    helperView.isVisible = true
                }
                else -> helperView.isVisible = false
            }
        }
    }
}
