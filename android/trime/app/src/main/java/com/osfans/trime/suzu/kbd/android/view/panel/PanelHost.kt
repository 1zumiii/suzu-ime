// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.app.Dialog
import android.content.Intent
import android.view.inputmethod.EditorInfo
import kotlinx.coroutines.CoroutineScope

interface PanelHost {
    val scope: CoroutineScope
    fun showDialog(dialog: Dialog)
    fun startActivity(intent: Intent)

    /** 当前输入框，由输入法服务本身提供 */
    fun getCurrentInputEditorInfo(): EditorInfo?
}
