/*
 * SPDX-FileCopyrightText: 2026 1zumiii
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

package com.osfans.trime.suzu.settings

import androidx.appcompat.app.AppCompatDelegate
import com.osfans.trime.data.prefs.AppPrefs
import com.osfans.trime.data.prefs.AppPrefs.Advanced.UiMode

/**
 * Pleroma 主题是“用户界面模式”里的一个选项。切到联合推理时自动选上一次，切回单模型推理时
 * 若还在用它就还原成原来的模式；其余时候用户在界面模式里怎么改都行。
 */
object PleromaTheme {
    private val advanced get() = AppPrefs.defaultInstance().advanced
    private val uiMode get() = advanced.uiMode

    fun active() = uiMode.getValue() == UiMode.PLEROMA

    fun nightMode(m: UiMode) = when (m) {
        UiMode.AUTO -> AppCompatDelegate.MODE_NIGHT_FOLLOW_SYSTEM
        UiMode.LIGHT -> AppCompatDelegate.MODE_NIGHT_NO
        UiMode.DARK, UiMode.PLEROMA -> AppCompatDelegate.MODE_NIGHT_YES
    }

    /** 推理方式切换成功后调用一次 */
    fun onInferenceModeChanged(fused: Boolean) {
        val cur = uiMode.getValue()
        if (fused && cur != UiMode.PLEROMA) {
            advanced.pleromaPrevUiMode.setValue(cur)
            uiMode.setValue(UiMode.PLEROMA)
        } else if (!fused && cur == UiMode.PLEROMA) {
            val prev = advanced.pleromaPrevUiMode.getValue()
            uiMode.setValue(if (prev == UiMode.PLEROMA) UiMode.AUTO else prev)
        }
    }
}
