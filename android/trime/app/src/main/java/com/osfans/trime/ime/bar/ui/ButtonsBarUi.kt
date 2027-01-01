/*
 * SPDX-FileCopyrightText: 2015 - 2025 Rime community
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ime.bar.ui

import com.osfans.trime.ime.keyboard.KeyCommand
import android.content.Context
import androidx.annotation.DrawableRes
import androidx.annotation.Keep
import com.google.android.flexbox.AlignItems
import com.google.android.flexbox.FlexDirection
import com.google.android.flexbox.FlexboxLayout
import com.google.android.flexbox.JustifyContent
import com.osfans.trime.data.prefs.PreferenceDelegate
import com.osfans.trime.data.theme.Theme
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.data.theme.model.ToolBar
import splitties.dimensions.dp
import splitties.views.dsl.core.Ui
import splitties.views.dsl.core.view

class ButtonsBarUi(
    override val ctx: Context,
    private val scope: ThemeScope,
    private val onButtonClick: ((KeyCommand) -> Unit)? = null,
) : Ui {
    private val theme: Theme get() = scope.theme

    override val root = view(::FlexboxLayout) {
        alignItems = AlignItems.CENTER
        justifyContent = JustifyContent.FLEX_START
        flexDirection = FlexDirection.ROW_REVERSE
    }

    /** 收起键。候选栏显示剪贴板等建议时功能键让出位置，由 AlwaysUi 单独放在最右边 */
    val firstButton: ToolButton?

    var onArranged: (() -> Unit)? = null

    private val defaultButtonSize = theme.style.run { candidateViewHeight + commentHeight }

    private fun toolButton(
        buttonConfig: ToolBar.Button?,
        @DrawableRes icon: Int = 0,
    ): ToolButton = if (buttonConfig != null) {
        ToolButton(ctx, buttonConfig, scope).apply {
            setOnClickListener { onButtonClick?.invoke(buttonConfig.command ?: KeyCommand.OpenMenu) }
            val longPressCommand = buttonConfig.longPressCommand
            if (longPressCommand != null) {
                setOnLongClickListener {
                    onButtonClick?.invoke(longPressCommand)
                    true
                }
            }
        }
    } else {
        ToolButton(ctx, icon, scope).apply {
            setOnClickListener { onButtonClick?.invoke(KeyCommand.OpenMenu) }
        }
    }

    /** 功能键，隐藏的也在里面 */
    private val configured: List<Pair<ToolBar.Button, ToolButton>>
    val buttons: List<ToolButton> get() = configured.map { it.second }

    // 监听器是弱引用，要留着这个字段
    @Keep
    private val onKeysChange = PreferenceDelegate.OnChangeListener<String> { _, _ -> arrange() }

    init {
        val buttons = theme.toolBar.buttons
        firstButton = buttons.firstOrNull()?.let { toolButton(it) }
        configured = buttons.map { it to toolButton(it) }
        arrange()
        ToolbarKeys.pref.registerOnChangeListener(onKeysChange)
    }

    /** 按设置里的顺序摆放，隐藏的不放。布局从右往左排，所以倒着加 */
    private fun arrange() {
        root.removeAllViews()
        ToolbarKeys.load().filter { it.visible }.asReversed().forEach { item ->
            val (config, button) = configured.find { it.first.command == item.key.command } ?: return@forEach
            val size = getButtonSize(config)
            val lParams = FlexboxLayout.LayoutParams(size.first, size.second).apply {
                marginEnd = if (root.childCount == 0) 0 else ctx.dp(theme.toolBar.buttonSpacing)
            }
            root.addView(button, lParams)
        }
        onArranged?.invoke()
    }

    internal fun getButtonSize(config: ToolBar.Button?, customDefaultSize: Int = defaultButtonSize): Pair<Int, Int> {
        val sizeList = config?.size?.takeIf { it.size == 2 } ?: List(2) { customDefaultSize }
        val (width, height) = sizeList

        val finalWidth = if (width >= 0) ctx.dp(width) else width
        val finalHeight = if (height >= 0) ctx.dp(height) else height

        return finalWidth to finalHeight
    }

    fun updateStyle(option: String, enabled: Boolean) {
        buttons.forEach { it.updateStyle(option, enabled) }
    }

    /** Restyles the toolbar buttons after a scheme switch. */
    fun refreshColors() {
        firstButton?.refreshColors()
        buttons.forEach { it.refreshColors() }
    }
}
