/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import android.view.View
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.R
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.appContext

/**
 * 升级后给老用户看一次的新功能介绍，与桌面端相同。新用户走完或跳过引导时记为看过。
 * 介绍下一个功能时：换 [CURRENT] 的编号，再改 [showIfNeeded] 里的图和文字，所有老用户会再看到一次。
 */
object FeatureIntro {
    /** 这一版要介绍的功能 */
    private const val CURRENT = "henosis"

    /** 存看过的那次介绍的编号 */
    private const val KEY = "suzu_feature_intro_seen"
    private const val HERO_ASPECT = 0.52f
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)

    fun seen() = prefs.getString(KEY, null) == CURRENT

    fun markSeen() = prefs.edit { putString(KEY, CURRENT) }

    /** 没看过就弹出，弹出即记为看过。onOpen 跳到“模型与推理”页 */
    fun showIfNeeded(ctx: Context, onOpen: () -> Unit) {
        if (seen()) return
        markSeen()
        ctx.settingsSheet(
            icon = "creation",
            title = ctx.getString(R.string.suzu_feature_intro_title),
            message = ctx.getString(R.string.suzu_feature_intro_message),
            hero = Hero(ctx),
            confirm = SheetButton(ctx.getString(R.string.suzu_pleroma_intro_open)) {
                PleromaPrefs.previewHenosis()
                onOpen()
            },
            cancel = ctx.getString(R.string.suzu_udict_dismiss),
        ).show()
    }

    /** 汇流卡片的天象画面 */
    private class Hero(context: Context) : View(context) {
        init {
            val radius = resources.getDimension(R.dimen.settings_card_radius)
            background = InferenceSceneDrawable(InferenceTier.HENOSIS, radius, resources.displayMetrics.density)
            importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
        }

        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
            val width = MeasureSpec.getSize(widthMeasureSpec)
            setMeasuredDimension(width, (width * HERO_ASPECT).toInt())
        }
    }
}
