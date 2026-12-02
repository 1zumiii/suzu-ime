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
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.PopupWindow
import android.widget.TextView
import androidx.annotation.DrawableRes
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import com.google.android.material.color.MaterialColors
import com.google.android.material.shape.MaterialShapeDrawable
import com.google.android.material.shape.ShapeAppearanceModel
import com.google.android.material.R as MaterialR
import com.osfans.trime.R
import splitties.dimensions.dp

/** 构造跟随键盘当前深浅色的 Material 3 主题 Context，供键盘内的菜单与对话框共用。 */
fun createKeyboardThemeContext(base: Context, dark: Boolean): Context {
    val night = if (dark) Configuration.UI_MODE_NIGHT_YES else Configuration.UI_MODE_NIGHT_NO
    val override = Configuration().apply { uiMode = night }
    return ContextThemeWrapper(base, R.style.Theme_TrimeAppTheme).apply {
        applyOverrideConfiguration(override)
    }
}

/** 键盘内共用的圆角 Material 3 弹出菜单（候选操作、剪贴板条目、开关选项共用）。 */
class KeyboardPopupMenu(
    private val context: Context,
) {
    data class Entry(
        val label: CharSequence,
        @DrawableRes val icon: Int = 0,
        val onClick: () -> Unit,
    )

    internal var popup: PopupWindow? = null
        private set

    fun show(
        anchor: View,
        dark: Boolean,
        entries: List<Entry>,
        title: CharSequence? = null,
    ) {
        dismiss()
        val menuContext = createKeyboardThemeContext(context, dark)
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
        if (title != null) {
            rows.addView(menuText(menuContext, title).apply {
                minHeight = dp(48)
                setPadding(dp(16), 0, dp(16), 0)
                ViewCompat.setAccessibilityHeading(this, true)
            })
        }
        for (entry in entries) {
            rows.addView(menuActionRow(menuContext, entry, next))
        }
        next.setOnDismissListener {
            if (popup === next) popup = null
        }
        // 显式给出内容高度，PopupWindow 才能判断下方放不下时改为向上弹出（键盘底部的剪贴板条目）
        rows.measure(View.MeasureSpec.UNSPECIFIED, View.MeasureSpec.UNSPECIFIED)
        next.height = rows.measuredHeight
        popup = next
        next.showAsDropDown(anchor, 0, 0, Gravity.START)
    }

    fun dismiss() {
        popup?.dismiss()
        popup = null
    }

    private fun menuBackground(ctx: Context): MaterialShapeDrawable {
        val shape = TypedValue()
        ctx.theme.resolveAttribute(MaterialR.attr.shapeAppearanceCornerMedium, shape, true)
        val model = ShapeAppearanceModel.builder(ctx, shape.resourceId, 0).build()
        return MaterialShapeDrawable(model).apply {
            fillColor = ColorStateList.valueOf(
                MaterialColors.getColor(ctx, MaterialR.attr.colorSurfaceContainer, "KeyboardPopupMenu"),
            )
        }
    }

    private fun menuText(ctx: Context, label: CharSequence) = TextView(ctx).apply {
        text = label
        setTextAppearance(MaterialR.style.TextAppearance_Material3_BodyLarge)
        setTextColor(MaterialColors.getColor(this, MaterialR.attr.colorOnSurface))
        maxWidth = dp(280)
        gravity = Gravity.CENTER_VERTICAL or Gravity.START
        maxLines = 1
        ellipsize = TextUtils.TruncateAt.END
    }

    private fun menuActionRow(ctx: Context, entry: Entry, window: PopupWindow): View {
        val ripple = TypedValue()
        ctx.theme.resolveAttribute(android.R.attr.selectableItemBackground, ripple, true)
        val rowView: View = if (entry.icon == 0) {
            menuText(ctx, entry.label).apply {
                minHeight = dp(48)
                setPadding(dp(16), 0, dp(16), 0)
            }
        } else {
            LinearLayout(ctx).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                minimumHeight = dp(48)
                setPadding(dp(16), 0, dp(16), 0)
                val iconColor = MaterialColors.getColor(ctx, MaterialR.attr.colorOnSurfaceVariant, "KeyboardPopupMenu")
                val iconView = ImageView(ctx).apply {
                    setImageDrawable(ContextCompat.getDrawable(ctx, entry.icon))
                    imageTintList = ColorStateList.valueOf(iconColor)
                }
                val iconSize = dp(22)
                addView(
                    iconView,
                    LinearLayout.LayoutParams(iconSize, iconSize).apply {
                        marginEnd = dp(12)
                    },
                )
                addView(menuText(ctx, entry.label), LinearLayout.LayoutParams(WRAP_CONTENT, WRAP_CONTENT))
            }
        }
        return rowView.apply {
            setBackgroundResource(ripple.resourceId)
            isFocusable = true
            isClickable = true
            setOnClickListener {
                window.dismiss()
                entry.onClick()
            }
        }
    }
}
