// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-3.0-or-later

package com.osfans.trime.ui.main.studio

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.RectF
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.osfans.trime.R
import com.osfans.trime.data.theme.KeyboardStyle
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.ui.main.settings.KeyboardPreviewView
import com.osfans.trime.util.appContext
import com.osfans.trime.util.startActivity

/** 方寸绘境 Lite（键盘主题编辑器）上线的介绍，每台设备只弹一次。新装的走完引导就算看过，默认外观已经是流溢 */
object StudioIntro {
    private const val KEY = "suzu_studio_lite_launch_seen"
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)

    fun markSeen() = prefs.edit { putBoolean(KEY, true) }

    fun showIfNeeded(ctx: Context) {
        if (prefs.getBoolean(KEY, false)) return
        markSeen()
        sheet(ctx).show()
    }

    internal fun sheet(ctx: Context): BottomSheetDialog {
        KeyboardPreviewView.syncLayout()
        return ctx.settingsSheet(
            icon = "palette_outline",
            title = ctx.getString(R.string.studio_intro_title),
            message = ctx.getString(R.string.studio_intro_message),
            hero = Showcase(ctx),
            confirm = SheetButton(ctx.getString(R.string.studio_intro_try)) { ctx.startActivity<KeyboardStudioActivity>() },
            cancel = ctx.getString(R.string.studio_intro_dismiss),
        )
    }

    /** 带候选栏的整块键盘，画流溢 */
    @SuppressLint("ViewConstructor")
    private class Showcase(context: Context) : KeyboardPreviewView(context) {
        private val preset = StudioPreset.ALL.first { it.starry }
        private val shown = preset.applyTo(KeyboardStyle())
        private val picture by lazy { preset.picture(context, ratio)?.bitmap }

        override val look get() = shown
        override val barDp get() = BAR_DP
        override val footDp get() = FOOT_DP
        override val insetDp get() = CARD_INSET_DP
        override val screenWidth get() = resources.displayMetrics.run { minOf(widthPixels, heightPixels) }

        init {
            contentDescription = context.getString(preset.name)
        }

        override fun drawImage(canvas: Canvas, look: KeyboardStyle, target: RectF) {
            picture?.let { drawFilled(canvas, it, target) }
        }

        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            drawEdge(canvas)
        }
    }
}
