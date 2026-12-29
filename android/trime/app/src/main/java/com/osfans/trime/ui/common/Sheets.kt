/*
 * SPDX-FileCopyrightText: 2026 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.common

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.drawable.GradientDrawable
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.core.view.ViewCompat
import androidx.core.widget.NestedScrollView
import androidx.core.widget.TextViewCompat
import com.google.android.material.R as MR
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.bottomsheet.BottomSheetDragHandleView
import com.google.android.material.button.MaterialButton
import com.google.android.material.radiobutton.MaterialRadioButton
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout

/*
 * 底部弹窗与对话框的公共样式：顶部是图标方块和大标题，选项是圆角卡片，选中的用主色容器色。
 */

private fun Context.dp(v: Int) = (v * resources.displayMetrics.density).toInt()

private fun Context.text(
    s: CharSequence,
    appearanceAttr: Int,
    colorAttr: Int = MR.attr.colorOnSurface,
) = TextView(this).apply {
    text = s
    val tv = TypedValue()
    if (theme.resolveAttribute(appearanceAttr, tv, true)) TextViewCompat.setTextAppearance(this, tv.resourceId)
    setTextColor(themeColor(colorAttr))
}

private fun Context.rounded(
    color: Int,
    radiusDp: Int,
) = GradientDrawable().apply {
    setColor(color)
    cornerRadius = dp(radiusDp).toFloat()
}

/** 标题区：图标方块 + 大标题 + 可选说明 */
private fun Context.sheetHeader(
    icon: String,
    title: CharSequence,
    message: CharSequence?,
): List<View> {
    val tile = FrameLayout(this).apply {
        background = rounded(themeColor(MR.attr.colorPrimaryContainer), 16)
        addView(
            ImageView(this@sheetHeader).apply {
                setImageDrawable(mdi(icon, themeColor(MR.attr.colorOnPrimaryContainer)))
            },
            FrameLayout.LayoutParams(dp(24), dp(24), Gravity.CENTER),
        )
        layoutParams = LinearLayout.LayoutParams(dp(56), dp(56))
    }
    val t = text(title, MR.attr.textAppearanceHeadlineSmall).apply {
        setTypeface(typeface, android.graphics.Typeface.BOLD)
        ViewCompat.setAccessibilityHeading(this, true)
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = dp(16)
        }
    }
    val views = mutableListOf<View>(tile, t)
    if (!message.isNullOrBlank()) {
        views += text(message, MR.attr.textAppearanceBodyLarge, MR.attr.colorOnSurfaceVariant).apply {
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(12)
            }
        }
    }
    return views
}

private fun Context.buttonRow(vararg buttons: MaterialButton) =
    object : LinearLayout(this) {
        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
            val availableWidth = MeasureSpec.getSize(widthMeasureSpec) - paddingLeft - paddingRight
            val naturalWidth = buttons.sumOf { button ->
                button.measure(MeasureSpec.UNSPECIFIED, MeasureSpec.UNSPECIFIED)
                button.measuredWidth + (button.layoutParams as LayoutParams).marginStart
            }
            orientation = if (MeasureSpec.getMode(widthMeasureSpec) != MeasureSpec.UNSPECIFIED && naturalWidth > availableWidth) {
                VERTICAL
            } else {
                HORIZONTAL
            }
            super.onMeasure(widthMeasureSpec, heightMeasureSpec)
        }
    }.apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.END or Gravity.CENTER_VERTICAL
        buttons.forEach { b ->
            addView(b, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { marginStart = dp(8) })
        }
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = dp(20)
        }
    }

private fun Context.textButton(label: CharSequence) =
    MaterialButton(this, null, androidx.appcompat.R.attr.borderlessButtonStyle).apply { text = label }

private fun Context.filledButton(label: CharSequence) =
    MaterialButton(this).apply { text = label }

private fun Context.newSheet(content: LinearLayout): BottomSheetDialog {
    val dialog = BottomSheetDialog(this)
    val root = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        isFocusableInTouchMode = true
        addView(BottomSheetDragHandleView(this@newSheet))
        content.setPadding(dp(24), 0, dp(24), dp(24))
        addView(NestedScrollView(this@newSheet).apply {
            clipToPadding = false
            addView(content)
        }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
    }
    dialog.setContentView(root)
    dialog.window?.setSoftInputMode(
        WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE or WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN,
    )
    dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
    dialog.behavior.skipCollapsed = true
    return dialog
}

class SheetButton(val label: CharSequence, val onClick: () -> Unit = {})

fun Context.settingsSheet(
    icon: String,
    title: CharSequence,
    message: CharSequence? = null,
    body: View? = null,
    confirm: SheetButton? = null,
    cancel: CharSequence? = null,
    extra: SheetButton? = null,
    destructive: Boolean = false,
    cancelable: Boolean = true,
    configureConfirm: (MaterialButton) -> Unit = {},
    /** 占满宽度的大图，代替图标方块 */
    hero: View? = null,
): BottomSheetDialog {
    val content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
    if (hero != null) {
        content.addView(hero, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
    }
    sheetHeader(icon, title, message).drop(if (hero != null) 1 else 0).forEach(content::addView)
    if (body != null) {
        content.addView(body, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = dp(16)
        })
    }
    val dialog = newSheet(content)
    dialog.setCancelable(cancelable)
    dialog.behavior.isDraggable = cancelable
    val buttons = buildList {
        extra?.let { action ->
            add(textButton(action.label).apply {
                setOnClickListener {
                    dialog.dismiss()
                    action.onClick()
                }
            })
        }
        cancel?.let { label -> add(textButton(label).apply { setOnClickListener { dialog.dismiss() } }) }
        confirm?.let { action ->
            add(filledButton(action.label).apply {
                if (destructive) {
                    backgroundTintList = ColorStateList.valueOf(themeColor(androidx.appcompat.R.attr.colorError))
                    setTextColor(themeColor(MR.attr.colorOnError))
                }
                setOnClickListener {
                    dialog.dismiss()
                    action.onClick()
                }
                configureConfirm(this)
            })
        }
    }
    if (buttons.isNotEmpty()) content.addView(buttonRow(*buttons.toTypedArray()))
    return dialog
}

fun Context.pickSheet(
    icon: String,
    title: CharSequence,
    options: List<CharSequence>,
    selected: Int,
    onPick: (Int) -> Unit,
) {
    lateinit var dialog: BottomSheetDialog
    val list = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        options.forEachIndexed { index, label ->
            addView(MaterialRadioButton(context).apply {
                text = label
                isChecked = index == selected
                minimumHeight = dp(48)
                setOnClickListener {
                    dialog.dismiss()
                    onPick(index)
                }
            }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        }
    }
    dialog = settingsSheet(icon, title, body = list, cancel = getString(android.R.string.cancel))
    dialog.show()
}

class SheetOption(
    val title: CharSequence,
    val subtitle: CharSequence? = null,
    /** 标题右侧的小标签，如“实验性” */
    val badge: CharSequence? = null,
)

/** 小标签（如“实验性”）：圆角浅底小字，弹窗选项和分组标题共用 */
fun Context.badge(label: CharSequence) =
    text(label, MR.attr.textAppearanceLabelMedium, MR.attr.colorOnSurfaceVariant).apply {
        background = rounded(themeColor(MR.attr.colorSurfaceContainerHighest), 12)
        setPadding(dp(10), dp(3), dp(10), dp(3))
    }

/** 分隔线，和操作列表的行间线一致 */
private fun Context.divider() =
    View(this).apply { setBackgroundColor(themeColor(MR.attr.colorOutlineVariant)) }

/**
 * 单选列表底部弹窗：每行一个单选项（标题、可选标签、说明），行间有分隔线，点一行立即选中并关闭。
 * 和 [actionSheet] 同一套排版，用于切换方式、模式这类即选即用的设置。
 */
fun Context.radioSheet(
    icon: String,
    title: CharSequence,
    options: List<SheetOption>,
    selected: Int,
    onPick: (Int) -> Unit,
) {
    val content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
    sheetHeader(icon, title, null).forEach(content::addView)
    lateinit var dialog: BottomSheetDialog
    val list = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = dp(16)
        }
    }
    options.forEachIndexed { i, opt ->
        if (i > 0) {
            list.addView(
                divider(),
                LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, maxOf(1, dp(1) / 2)).apply {
                    marginStart = dp(8)
                    marginEnd = dp(8)
                },
            )
        }
        val heading = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(text(opt.title, MR.attr.textAppearanceTitleMedium))
            opt.badge?.let {
                addView(
                    badge(it),
                    LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { marginStart = dp(8) },
                )
            }
        }
        val texts = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(heading)
            opt.subtitle?.let {
                addView(
                    text(it, MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant),
                    LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(4) },
                )
            }
        }
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = dp(72)
            setPadding(dp(4), dp(12), dp(8), dp(12))
            addView(MaterialRadioButton(context).apply {
                isChecked = i == selected
                isClickable = false
                isFocusable = false
            })
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { marginStart = dp(8) })
            val tv = TypedValue()
            theme.resolveAttribute(android.R.attr.selectableItemBackground, tv, true)
            setBackgroundResource(tv.resourceId)
            setOnClickListener {
                dialog.dismiss()
                onPick(i)
            }
        }
        list.addView(row)
    }
    content.addView(list)
    val cancel = textButton(getString(android.R.string.cancel))
    content.addView(buttonRow(cancel))
    dialog = newSheet(content)
    cancel.setOnClickListener { dialog.dismiss() }
    dialog.show()
}

/**
 * 单选底部弹窗：[initial] 是打开时选中的项，[current] 是正在使用的项（选它时确认按钮不可点）。
 * [confirmLabel] 按选中项给出确认按钮的文字。
 */
fun Context.choiceSheet(
    icon: String,
    title: CharSequence,
    message: CharSequence?,
    options: List<SheetOption>,
    current: Int?,
    initial: Int,
    confirmLabel: (Int) -> CharSequence,
    onConfirm: (Int) -> Unit,
) {
    var selected = initial
    val content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
    sheetHeader(icon, title, message).forEach(content::addView)
    val confirm = filledButton("")
    val cancel = textButton(getString(android.R.string.cancel))
    val rows = mutableListOf<Pair<LinearLayout, MaterialRadioButton>>()
    fun render() {
        rows.forEachIndexed { i, (row, radio) ->
            val on = i == selected
            row.background = rounded(
                themeColor(if (on) MR.attr.colorPrimaryContainer else MR.attr.colorSurfaceContainerLowest),
                16,
            )
            radio.isChecked = on
        }
        confirm.text = confirmLabel(selected)
        confirm.isEnabled = selected != current
    }
    options.forEachIndexed { i, opt ->
        val radio = MaterialRadioButton(this).apply {
            isClickable = false
            isFocusable = false
        }
        val texts = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(text(opt.title, MR.attr.textAppearanceTitleMedium))
            opt.subtitle?.let { addView(text(it, MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant)) }
        }
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(8), dp(12), dp(16), dp(12))
            addView(radio)
            addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            isClickable = true
            setOnClickListener {
                selected = i
                render()
            }
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(if (i == 0) 20 else 8)
            }
        }
        rows += row to radio
        content.addView(row)
    }
    content.addView(buttonRow(cancel, confirm))
    val dialog = newSheet(content)
    cancel.setOnClickListener { dialog.dismiss() }
    confirm.setOnClickListener {
        dialog.dismiss()
        onConfirm(selected)
    }
    render()
    dialog.show()
}

class SheetAction(
    val title: CharSequence,
    val subtitle: CharSequence? = null,
    /** 左侧图标（MDI 名），没有就不留位置 */
    val leadingIcon: String? = null,
    /** 右侧图标（MDI 名） */
    val trailingIcon: String? = null,
    /** 只点右侧图标才触发（如删除），否则整行可点 */
    val trailingOnly: Boolean = false,
    val onClick: () -> Unit,
)

/** 操作列表底部弹窗：每行一个操作，行间有分隔线，底部一个关闭按钮 */
fun Context.actionSheet(
    icon: String,
    title: CharSequence,
    actions: List<SheetAction>,
    closeLabel: CharSequence,
    emptyText: CharSequence? = null,
) {
    val content = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
    sheetHeader(icon, title, null).forEach(content::addView)
    lateinit var dialog: BottomSheetDialog
    val list = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
            topMargin = dp(16)
        }
    }
    if (actions.isEmpty() && emptyText != null) {
        list.addView(text(emptyText, MR.attr.textAppearanceBodyLarge, MR.attr.colorOnSurfaceVariant).apply { setPadding(dp(8), dp(12), dp(8), dp(12)) })
    }
    actions.forEachIndexed { i, a ->
        if (i > 0) {
            list.addView(
                View(this).apply { setBackgroundColor(themeColor(MR.attr.colorOutlineVariant)) },
                LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, maxOf(1, dp(1) / 2)).apply {
                    marginStart = dp(8)
                    marginEnd = dp(8)
                },
            )
        }
        val row = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = dp(64)
            setPadding(dp(8), dp(8), dp(4), dp(8))
        }
        a.leadingIcon?.let {
            row.addView(
                ImageView(this).apply { setImageDrawable(mdi(it)) },
                LinearLayout.LayoutParams(dp(24), dp(24)).apply { marginEnd = dp(16) },
            )
        }
        row.addView(
            LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                addView(text(a.title, MR.attr.textAppearanceTitleMedium))
                a.subtitle?.let { addView(text(it, MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant)) }
            },
            LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f),
        )
        val run = {
            dialog.dismiss()
            a.onClick()
        }
        a.trailingIcon?.let {
            row.addView(
                ImageView(this).apply {
                    setImageDrawable(mdi(it, themeColor(MR.attr.colorOnSurfaceVariant)))
                    scaleType = ImageView.ScaleType.CENTER
                    if (a.trailingOnly) {
                        val tv = TypedValue()
                        context.theme.resolveAttribute(android.R.attr.selectableItemBackgroundBorderless, tv, true)
                        setBackgroundResource(tv.resourceId)
                        contentDescription = a.title
                        setOnClickListener { run() }
                    }
                },
                LinearLayout.LayoutParams(dp(48), dp(48)),
            )
        }
        if (!a.trailingOnly) {
            val tv = TypedValue()
            theme.resolveAttribute(android.R.attr.selectableItemBackground, tv, true)
            row.setBackgroundResource(tv.resourceId)
            row.setOnClickListener { run() }
        }
        list.addView(row)
    }
    content.addView(list)
    val close = textButton(closeLabel)
    content.addView(buttonRow(close))
    dialog = newSheet(content)
    close.setOnClickListener { dialog.dismiss() }
    dialog.show()
}

/** 底部弹窗的 Material 3 文本输入框。 */
class LabeledField(
    context: Context,
    label: CharSequence,
    value: String,
    placeholder: CharSequence? = null,
    helper: CharSequence? = null,
) {
    val view = TextInputLayout(context, null, MR.attr.textInputOutlinedStyle).apply {
        boxBackgroundMode = TextInputLayout.BOX_BACKGROUND_OUTLINE
        hint = label
        placeholderText = placeholder
        if (helper != null) helperText = helper
    }
    val input = TextInputEditText(view.context).apply {
        inputType = InputType.TYPE_CLASS_TEXT
        setText(value)
    }

    init {
        view.addView(input)
    }
}

/** 文本变化时回调，用来随输入启用或禁用保存按钮 */
fun TextInputEditText.onTextChanged(block: () -> Unit) {
    addTextChangedListener(
        object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}

            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}

            override fun afterTextChanged(s: Editable?) = block()
        },
    )
}

/** 对话框内一行带图标的操作（如“删除这条映射”） */
fun Context.dialogActionRow(
    icon: String,
    label: CharSequence,
    onClick: () -> Unit,
): View =
    LinearLayout(this).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        minimumHeight = dp(56)
        setPadding(dp(4), 0, 0, 0)
        val tv = TypedValue()
        theme.resolveAttribute(android.R.attr.selectableItemBackground, tv, true)
        setBackgroundResource(tv.resourceId)
        addView(ImageView(context).apply { setImageDrawable(mdi(icon)) }, LinearLayout.LayoutParams(dp(24), dp(24)).apply { marginEnd = dp(16) })
        addView(text(label, MR.attr.textAppearanceTitleMedium), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        addView(ImageView(context).apply { setImageResource(com.osfans.trime.R.drawable.ic_chevron_right_24); imageTintList = ColorStateList.valueOf(themeColor(MR.attr.colorOnSurfaceVariant)) })
        setOnClickListener { onClick() }
    }

/** 在 [container] 里铺一列单选卡片（引导页选模型用），选中的用主色容器色；每次调用都重建 */
fun Context.fillRadioCards(
    container: LinearLayout,
    options: List<SheetOption>,
    selected: Int,
    enabled: Boolean,
    onSelect: (Int) -> Unit,
) {
    container.removeAllViews()
    options.forEachIndexed { i, opt ->
        val on = i == selected
        val radio = MaterialRadioButton(this).apply {
            isChecked = on
            isClickable = false
            isFocusable = false
            isEnabled = enabled
        }
        val texts = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(text(opt.title, MR.attr.textAppearanceTitleMedium))
            opt.subtitle?.let { addView(text(it, MR.attr.textAppearanceBodyMedium, MR.attr.colorOnSurfaceVariant)) }
        }
        container.addView(
            LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(8), dp(12), dp(16), dp(12))
                background = rounded(
                    if (on) themeColor(MR.attr.colorPrimaryContainer) else themeColor(com.osfans.trime.R.attr.suzuCardColor),
                    16,
                )
                alpha = if (enabled) 1f else 0.6f
                addView(radio)
                addView(texts, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
                if (enabled) {
                    isClickable = true
                    setOnClickListener { onSelect(i) }
                }
            },
            LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(if (i == 0) 12 else 8)
            },
        )
    }
}
