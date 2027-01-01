/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.ui.main.settings

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Outline
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.RectF
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup.LayoutParams.MATCH_PARENT
import android.view.ViewGroup.LayoutParams.WRAP_CONTENT
import android.view.ViewOutlineProvider
import android.widget.FrameLayout
import android.widget.LinearLayout
import com.osfans.trime.R
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.theme.BuiltinTheme
import com.osfans.trime.data.theme.KeyboardImage
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.data.theme.ThemeScope
import com.osfans.trime.data.theme.model.ToolBar
import com.osfans.trime.ime.bar.ui.ButtonsBarUi
import com.osfans.trime.ime.bar.ui.ToolButton
import com.osfans.trime.suzu.AiStatusButton
import splitties.dimensions.dp
import splitties.views.dsl.core.withTheme

/**
 * 候选栏功能键页顶部的示意图：用键盘上真正的按键拼一条工具栏，按当前的配色和背景，从屏幕宽度等比缩小。
 * 功能键的显示和顺序改了由 [ButtonsBarUi] 自己更新，这里不响应点按。
 */
@SuppressLint("ViewConstructor")
class ToolbarPreviewView(context: Context) : FrameLayout(context) {
    private val prefs = AppPrefs.defaultInstance().keyboard
    private val theme = BuiltinTheme.theme
    private var look = KeyboardStyle.from(prefs)
    private val scope = ThemeScope(theme).apply { updateScheme(look.scheme(look.shownDark(prefs))) }
    private val keyboardContext = context.withTheme(android.R.style.Theme_DeviceDefault_Settings)
    private val buttons = ButtonsBarUi(keyboardContext, scope)
    private val menu = theme.toolBar.primaryButton?.let { ToolButton(keyboardContext, it, scope) }

    // 和 AlwaysUi 的排法一样：菜单键、AI 标志、功能键、收起键
    private val toolbar = LinearLayout(keyboardContext).apply {
        fun size(config: ToolBar.Button?) = buttons.getButtonSize(config).let { (w, h) -> LinearLayout.LayoutParams(w, h) }
        gravity = Gravity.CENTER_VERTICAL
        menu?.let { addView(it, size(theme.toolBar.primaryButton)) }
        addView(AiStatusButton(keyboardContext) {}, LinearLayout.LayoutParams(WRAP_CONTENT, MATCH_PARENT))
        addView(buttons.root, LinearLayout.LayoutParams(0, MATCH_PARENT, 1f))
        buttons.firstButton?.let { addView(it, size(theme.toolBar.buttons.first())) }
    }

    private val barDp = theme.style.run { candidateViewHeight + commentHeight }
    private val screenWidth = resources.displayMetrics.widthPixels

    // 四周留一点边，两端的键不被圆角切到
    private val inset = dp(6)
    private val paint = Paint(Paint.FILTER_BITMAP_FLAG)

    init {
        addView(toolbar)
        setWillNotDraw(false)
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO_HIDE_DESCENDANTS
        val radius = resources.getDimension(R.dimen.settings_card_radius)
        outlineProvider = object : ViewOutlineProvider() {
            override fun getOutline(view: View, outline: Outline) = outline.setRoundRect(0, 0, view.width, view.height, radius)
        }
        clipToOutline = true
    }

    /** 配色或背景可能在别的页面改过 */
    fun refresh() {
        look = KeyboardStyle.from(prefs)
        scope.updateScheme(look.scheme(look.shownDark(prefs)))
        menu?.refreshColors()
        buttons.refreshColors()
        invalidate()
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        val k = (w - 2 * inset) / screenWidth.toFloat()
        toolbar.measure(
            MeasureSpec.makeMeasureSpec(screenWidth, MeasureSpec.EXACTLY),
            MeasureSpec.makeMeasureSpec(dp(barDp), MeasureSpec.EXACTLY),
        )
        toolbar.apply {
            pivotX = 0f
            pivotY = 0f
            scaleX = k
            scaleY = k
        }
        setMeasuredDimension(w, (dp(barDp) * k).toInt() + 2 * inset)
    }

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        toolbar.layout(inset, inset, inset + screenWidth, inset + dp(barDp))
    }

    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(scope.colors.keyboardBackColor)
        if (look.background == AppPrefs.Keyboard.BackgroundMode.IMAGE && !look.masked) {
            KeyboardImage.bitmap(look)?.let { image ->
                // 图片铺满整块键盘，工具栏上看到的是最上面那一条
                val whole = RectF(0f, 0f, width.toFloat(), width * dp(prefs.keyboardHeight.getValue() + barDp) / screenWidth.toFloat())
                val k = maxOf(whole.width() / image.width, whole.height() / image.height)
                val w = (whole.width() / k).toInt()
                val h = (whole.height() / k).toInt()
                val x = (image.width - w) / 2
                val y = (image.height - h) / 2
                canvas.drawBitmap(image, Rect(x, y, x + w, y + h), whole, paint)
                canvas.drawColor(look.dimColor)
            }
        }
        canvas.drawColor(runCatching { scope.colors.candidateBackground }.getOrElse { scope.colors.backColor })
    }

    override fun onInterceptTouchEvent(event: MotionEvent) = true
}
