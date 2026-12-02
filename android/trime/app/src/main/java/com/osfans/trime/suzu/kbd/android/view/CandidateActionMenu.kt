// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.suzu.kbd.android.view

import android.content.Context
import android.content.res.ColorStateList
import android.content.res.Configuration
import android.text.TextUtils
import android.util.TypedValue
import android.view.ContextThemeWrapper
import android.view.Gravity
import android.view.View
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import android.widget.Toast
import androidx.core.text.bold
import androidx.core.text.buildSpannedString
import androidx.core.view.ViewCompat
import com.google.android.material.color.MaterialColors
import com.google.android.material.shape.MaterialShapeDrawable
import com.google.android.material.shape.ShapeAppearanceModel
import com.google.android.material.R as MaterialR
import com.osfans.trime.R
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.ime.keyboard.InputFeedbackManager
import com.osfans.trime.suzu.kbd.readWeirdWords
import com.osfans.trime.suzu.kbd.setWeirdWord
import splitties.dimensions.dp

internal class CandidateActionMenu(
    private val context: Context,
    private val deleteCandidate: (Int) -> Unit,
) {
    private var popup: PopupWindow? = null

    fun show(index: Int, text: String, comment: String, anchor: View, dark: Boolean) {
        dismiss()
        InputFeedbackManager.keyPressVibrate(anchor, longPress = true)
        val menuContext = createMenuContext(dark)
        val rows = LinearLayout(menuContext).apply {
            orientation = LinearLayout.VERTICAL
            minimumWidth = dp(176)
            setPadding(0, dp(8), 0, dp(8))
        }
        val next = PopupWindow(rows, WRAP_CONTENT, WRAP_CONTENT, true).apply {
            setBackgroundDrawable(menuBackground(menuContext))
            elevation = menuContext.dp(6).toFloat()
            isOutsideTouchable = true
            inputMethodMode = PopupWindow.INPUT_METHOD_NOT_NEEDED
        }
        val title = buildSpannedString { bold { append(text) } }
        rows.addView(menuRow(menuContext, title).apply {
            ViewCompat.setAccessibilityHeading(this, true)
        })
        rows.addView(menuAction(menuContext, R.string.forget_this_word, next) { deleteCandidate(index) })

        val file = DataManager.userDataDir.resolve("weird_words.tsv")
        val marked = text in readWeirdWords(file)
        if (marked || '◇' in comment || '◈' in comment) {
            val label = if (marked) R.string.suzu_unmark_word else R.string.suzu_mark_word
            rows.addView(menuAction(menuContext, label, next) {
                if (setWeirdWord(file, text, !marked, System.currentTimeMillis() / 1000)) {
                    val message = if (marked) R.string.suzu_word_unmarked else R.string.suzu_word_marked
                    Toast.makeText(context, context.getString(message, text), Toast.LENGTH_SHORT).show()
                }
            })
        }
        next.setOnDismissListener {
            if (popup === next) popup = null
        }
        popup = next
        next.showAsDropDown(anchor, 0, 0, Gravity.START)
    }

    private fun createMenuContext(dark: Boolean): Context {
        val night = if (dark) Configuration.UI_MODE_NIGHT_YES else Configuration.UI_MODE_NIGHT_NO
        val override = Configuration().apply { uiMode = night }
        return ContextThemeWrapper(context, R.style.Theme_TrimeAppTheme).apply {
            applyOverrideConfiguration(override)
        }
    }

    private fun menuBackground(context: Context): MaterialShapeDrawable {
        val shape = TypedValue()
        context.theme.resolveAttribute(MaterialR.attr.shapeAppearanceCornerMedium, shape, true)
        val model = ShapeAppearanceModel.builder(context, shape.resourceId, 0).build()
        return MaterialShapeDrawable(model).apply {
            fillColor = ColorStateList.valueOf(MaterialColors.getColor(context, MaterialR.attr.colorSurfaceContainer, "Candidate menu"))
        }
    }

    private fun menuRow(context: Context, label: CharSequence) = TextView(context).apply {
        text = label
        setTextAppearance(MaterialR.style.TextAppearance_Material3_BodyLarge)
        setTextColor(MaterialColors.getColor(this, MaterialR.attr.colorOnSurface))
        minHeight = dp(48)
        maxWidth = dp(280)
        gravity = Gravity.CENTER_VERTICAL or Gravity.START
        setPadding(dp(16), 0, dp(16), 0)
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }

    private fun menuAction(context: Context, label: Int, window: PopupWindow, action: () -> Unit) =
        menuRow(context, context.getText(label)).apply {
            val ripple = TypedValue()
            context.theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
            setBackgroundResource(ripple.resourceId)
            isFocusable = true
            setOnClickListener {
                window.dismiss()
                action()
            }
        }

    fun dismiss() {
        popup?.dismiss()
        popup = null
    }
}
