// SPDX-FileCopyrightText: 2026 1zumiii
//
// SPDX-License-Identifier: GPL-2.0-or-later

package com.osfans.trime.suzu.kbd.android.view.panel

import android.app.Dialog
import android.content.Intent
import kotlinx.coroutines.CoroutineScope

interface PanelHost {
    val scope: CoroutineScope
    fun showDialog(dialog: Dialog)
    fun startActivity(intent: Intent)
    fun updateConfig()
}
