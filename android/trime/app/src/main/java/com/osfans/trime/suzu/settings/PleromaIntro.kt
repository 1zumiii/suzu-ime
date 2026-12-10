/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import android.content.Context
import androidx.core.content.edit
import androidx.preference.PreferenceManager
import com.osfans.trime.R
import com.osfans.trime.ui.common.SheetButton
import com.osfans.trime.ui.common.settingsSheet
import com.osfans.trime.util.appContext

/**
 * 联合推理上线的介绍，每台设备只出现一次。
 * 新用户在引导的“推理模式”一步已经看到，走完或跳过引导时记为看过；
 * 升级上来、不再走引导的老用户，打开设置时弹一次底部弹窗。
 */
object PleromaIntro {
    private const val KEY = "suzu_pleroma_intro_seen"
    private val prefs get() = PreferenceManager.getDefaultSharedPreferences(appContext)

    fun seen() = prefs.getBoolean(KEY, false)

    fun markSeen() = prefs.edit { putBoolean(KEY, true) }

    /** 没看过就弹出，弹出即记为看过。onOpen 跳到“模型与推理”页 */
    fun showIfNeeded(ctx: Context, onOpen: () -> Unit) {
        if (seen()) return
        markSeen()
        ctx.settingsSheet(
            icon = "creation",
            title = ctx.getString(R.string.suzu_pleroma_intro_title),
            message = ctx.getString(R.string.suzu_pleroma_intro_message),
            confirm = SheetButton(ctx.getString(R.string.suzu_pleroma_intro_open), onOpen),
            cancel = ctx.getString(R.string.suzu_udict_dismiss),
        ).show()
    }
}
